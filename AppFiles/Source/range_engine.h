#pragma once
#include "engine_pool.h"
#include <map>
#include <memory>
namespace {
constexpr int maxLanes=engine::maxParallel;
int laneCount(long long remaining){
    return std::min(engine::ceiling(),remaining>=64LL*1024*1024?32:
                    remaining>=32LL*1024*1024?16:remaining>=16LL*1024*1024?8:4);
}
struct Range {
    std::vector<char> data;
    long long start=0,done=0;
    std::atomic<DWORD> received{0},goal{0};
    DWORD block=0;
    std::atomic<int> stage{0};
    bool failed=false;
    unsigned cooldown=0;
    bool split=false;
    engine::Pool::Health health;
    std::atomic<bool> retried{false},reopen{false},paced{false},pacing{false};
};
void readRange(Range& r,HINTERNET session,const wstring& url,const wstring& tag,
               long long total,const std::atomic<bool>& stop,const PaceCallback& pace,HINTERNET first){
    // The coordinator may shorten the goal while WinINet has a read in
    // flight. Only the coordinator commits, and it clips at the new boundary.
    Internet primary{first};
    std::unique_ptr<engine::Session> replacement;
    for(int attempt=0;attempt<3 && !stop;++attempt){
        if(r.reopen.exchange(false)){
            // Only the owning thread closes the old request. Preserve its
            // validated prefix and give the new session its own request.
            replacement.reset(new engine::Session);
            session=replacement->h;
        }
        DWORD pos=r.received,end=r.goal;
        if(pos>=end)return;
        wstring bounds=decimal(r.start+pos)+L"-"+decimal(r.start+end-1);
        wstring headers=L"Accept-Encoding: identity\r\nRange: bytes="+bounds+L"\r\nIf-Range: "+tag+L"\r\n";
        bool original=primary.h!=nullptr;
        Internet request{original?primary.h:InternetOpenUrlW(session,url.c_str(),headers.c_str(),headers.size(),
            INTERNET_FLAG_KEEP_CONNECTION|INTERNET_FLAG_RELOAD|INTERNET_FLAG_NO_CACHE_WRITE|INTERNET_FLAG_NO_UI|INTERNET_FLAG_NO_COOKIES,0)};
        primary.h=nullptr;
        DWORD code=0,size=sizeof(code);
        if(request.h && HttpQueryInfoW(request.h,HTTP_QUERY_STATUS_CODE|HTTP_QUERY_FLAG_NUMBER,&code,&size,nullptr)){
            if(code==429 || (code==503 && retrySeconds(request.h))){
                r.cooldown=std::max(1u,retrySeconds(request.h));r.failed=true;return;
            }
            if(original || (code==206 && validator(request.h)==tag &&
               header(request.h,L"Content-Range")==L"bytes "+bounds+L"/"+decimal(total))){
                DWORD timeout=replacement?12000:3000;
                InternetSetOptionW(request.h,INTERNET_OPTION_RECEIVE_TIMEOUT,&timeout,sizeof(timeout));
                r.stage=1;
                while(!stop && pos<r.goal && !r.reopen.load()){
                    DWORD got=0;
                    if(!InternetReadFile(request.h,r.data.data()+pos,std::min<DWORD>(65536,end-pos),&got) || !got)break;
                    pos+=got;r.received=pos;
                    if(pace){
                        DWORD before=GetTickCount();
                        r.pacing=true;
                        try{if(!stop)pace(got);}catch(...){r.pacing=false;throw;}
                        if(GetTickCount()-before>=30)r.paced=true;
                        r.pacing=false;
                    }
                }
                if(pos>=r.goal || stop)return;
                if(r.reopen.load()){r.stage=0;--attempt;continue;}
            }else if(code<500 && code!=408)break;
        }
        r.stage=0;
        if(attempt<2){r.retried=true;Sleep(150u<<attempt);}
    }
    r.failed=!stop && r.received<r.goal;
}
// A synchronous WinINet read can outlive a pause. Workers own only
// network resources and private buffers, never the file or progress UI.
// Destruction joins all lanes before closing the session and freeing bytes.
struct Wave {
    Internet retiringSession{nullptr},primary{nullptr};
    wstring url,tag;
    long long total;
    PaceCallback pace;
    Range slot[maxLanes];
    engine::Pool pool;
    Wave(int n,HINTERNET http,const wstring& u,const wstring& t,long long length,const PaceCallback& limit)
        :url(u),tag(t),total(length),pace(limit),pool(n,http){}
};
std::atomic<int> retiringWaves{0};
DWORD WINAPI retireWave(void* p){
    delete static_cast<Wave*>(p);
    --retiringWaves;
    return 0;
}
enum class WaveResult { complete, paused, fallback };
WaveResult parallelDownload(const wstring& url,const wstring& tag,HANDLE output,long long& offset,
                            long long total,ProgressCallback progress,ConnectionCallback connection,const PaceCallback& pace,
                            Internet& session,Internet& original,double baseline,RangeCheckpoint& checkpoint,PendingBlocks& ready){
    const long long initial=offset,remaining=total-initial;
    const int lanes=laneCount(remaining);
    engine::Window window(lanes);
    bool h2=engine::negotiatedH2(original.h);
    if(baseline>0){
        window.limit=std::min(lanes,h2?4:3);
        window.beforeProbe=1;window.baseline=baseline;
    }
    constexpr DWORD low=128*1024;
    const DWORD high=std::min<DWORD>(8<<20,(64<<20)/lanes);
    std::unique_ptr<Wave> owner(new Wave(lanes,session.h,url,tag,total,pace));
    Wave* wave=owner.get();
    auto& slot=wave->slot;
    auto& pool=wave->pool;
    long long next=offset,buffered=0;
    for(auto& b:ready)buffered+=b.second.size();
    const long long restored=buffered;
    bool first=true;
    auto launch=[&](int i,long long start,DWORD bytes){
        auto& r=slot[i];r.start=start;r.goal=bytes;r.received=0;r.stage=0;r.failed=false;
        r.health.reset();r.split=false;r.reopen=false;r.paced=false;
        r.data.resize(bytes);
        bool take=first;first=false;
        if(take){wave->primary.h=original.h;original.h=nullptr;}
        pool.submit(i,[wave,i,take](HINTERNET http){
            HINTERNET stream=nullptr;
            if(take){stream=wave->primary.h;wave->primary.h=nullptr;}
            readRange(wave->slot[i],http,wave->url,wave->tag,wave->total,wave->pool.stop,wave->pace,stream);
        });
    };
    auto schedule=[&](int i){
        DWORD now=GetTickCount();
        double helper=pool.recentRate(i,now);
        int donor=-1;
        // Prioritize the oldest slow range, even when the reorder buffer
        // is full. A proven faster worker takes the suffix of that range.
        if(helper>0)for(int k=0;k<lanes;++k)if(pool.busy(k)){
            auto& r=slot[k];
            DWORD goal=r.goal,got=r.received;
            if(r.split || r.health.replaced || r.paced || r.pacing || r.health.slowFor<1000 ||
               helper<65536 || helper<=2*r.health.rate || goal<=got || goal-got<3*low)continue;
            if(donor<0 || r.start<slot[donor].start)donor=k;
        }
        if(donor>=0){
            auto& r=slot[donor];
            DWORD end=r.goal,got=r.received;
            if(end>got && end-got>=3*low){
                DWORD keep=std::max(low,DWORD((end-got)*r.health.rate/(helper+r.health.rate)));
                DWORD cut=got+keep;
                if(r.received<cut){
                    r.goal=cut;r.split=true;
                    launch(i,r.start+cut,end-cut);
                    return;
                }
            }
        }
        // Skip bytes restored from the checkpoint. Never issue a request
        // that crosses into an already completed block.
        next=std::max(next,offset);
        auto cached=ready.lower_bound(next);
        while(cached!=ready.end() && cached->first==next){
            next+=cached->second.size();++cached;
        }
        if(next>=total || (next>offset && buffered>=16*1024*1024))return;
        auto& block=slot[i].block;
        if(pool.recentRate(i,now))block=pool.nextBlock(i,block,512*1024,high);
        long long bound=cached==ready.end()?total:cached->first;
        DWORD bytes=DWORD(std::min<long long>(bound-next,block));
        launch(i,next,bytes);next+=bytes;
    };
    auto refill=[&]{
        for(;;){
            int i=pool.nextWorker(window.limit);
            if(i<0)break;
            schedule(i);
            if(!pool.busy(i))break;
        }
    };
    auto collect=[&](int i,bool snapshot){
        auto& r=slot[i];
        DWORD n=std::min(r.received.load(),r.goal.load());
        if(n){
            buffered+=n;r.done+=n;
            if(snapshot){
                // received is published after each read. A pending read
                // only writes beyond this immutable prefix.
                ready.emplace(r.start,std::vector<char>(r.data.data(),r.data.data()+n));
            }else{
                r.data.resize(n);ready.emplace(r.start,std::move(r.data));
            }
        }
        if(!snapshot){r.goal=0;r.received=0;}
        while(!ready.empty() && ready.begin()->first==offset){
            auto& data=ready.begin()->second;
            DWORD written=0;
            check(WriteFile(output,data.data(),DWORD(data.size()),&written,nullptr) && written==data.size(),"Disk write failed.");
            offset+=written;buffered-=written;ready.erase(ready.begin());
        }
    };
    for(int i=0;i<lanes;++i){
        double target=baseline>0?baseline*.75:2*1024*1024.;
        slot[i].block=DWORD(std::max<double>(512*1024,std::min<double>(std::min<double>(high,target),remaining/(window.limit*2))));
    }
    refill();
    DWORD flushed=GetTickCount(),sampled=flushed-100;
    bool paused=false;
    while(offset<total){
        DWORD now=GetTickCount();
        if(now-sampled>=100){
            long long current=offset+buffered;
            bool retry=false;
            for(int i=0;i<lanes;++i){
                auto& r=slot[i];
                retry|=r.retried.exchange(false);
                DWORD goal=r.goal,n=std::min(goal,r.received.load());
                if(goal-n>=65536 && pool.needsRecovery(r.health,i,n,now,r.paced || r.pacing)){
                    r.health.replaced=true;r.reopen=true;
                }
                current+=n;
                if(connection && (goal || r.done))connection(i+1,r.done+n,!goal?L"Closed":r.stage?L"Receiving":L"Connecting",
                                         r.done+goal,{offset,goal?r.start:-1,n});
            }
            if(progress && !progress(current,total)){paused=true;break;}
            // Give the first probe enough time to distinguish a single
            // delayed response from a slowdown affecting every worker.
            if(window.beforeProbe!=1 || retry || now-window.tick>=1800)
                window.sample(current-initial-restored,retry,now);
            refill();
            sampled=now;
        }
        int i=pool.wait(75);
        if(i<0){
            bool pending=false;
            for(int k=0;k<lanes;++k)pending|=pool.busy(k);
            if(!pending)break;
            continue;
        }
        if(!slot[i].failed)pool.record(i,slot[i].goal.load());
        collect(i,false);
        if(slot[i].failed)break;
        refill();
        if(now-flushed>=5000){check(FlushFileBuffers(output),"Cannot save partial download.");flushed=now;}
    }
    pool.stop=true;
    if(paused){
        // A pace callback may refer to the job. After stop is published
        // no new callback can start. Wait only for ones already inside it.
        for(int i=0;i<lanes;++i)while(slot[i].pacing.load())Sleep(1);
    }else pool.shutdown();
    for(int i=0;i<lanes;++i)if(slot[i].goal)collect(i,paused);
    if(connection)for(int i=0;i<lanes;++i)
        connection(i+1,slot[i].done,paused?L"Paused":offset==total?L"Closed":L"Stopped",slot[i].done,{offset,-1,0});
    if(paused){
        checkpoint.save(output,offset,total,ready);
        if(++retiringWaves<=3){
            wave->retiringSession.h=session.h;session.h=nullptr;
            owner.release();
            if(QueueUserWorkItem(retireWave,wave,WT_EXECUTELONGFUNCTION))return WaveResult::paused;
            owner.reset(wave);
        }
        --retiringWaves;
        return WaveResult::paused;
    }
    unsigned cooldown=0;
    for(int k=0;k<lanes;++k)cooldown=std::max(cooldown,slot[k].cooldown);
    if(cooldown)checkpoint.save(output,offset,total,ready);
    if(cooldown)throw TransientTransfer("Server busy or rate limited. Try again later.",cooldown);
    return offset==total?WaveResult::complete:WaveResult::fallback;
}
}
