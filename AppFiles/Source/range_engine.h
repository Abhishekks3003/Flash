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
    DWORD started=0,block=0;
    std::atomic<int> stage{0};
    bool failed=false;
    std::atomic<bool> retried{false};
};
void readRange(Range& r,HINTERNET session,const wstring& url,const wstring& tag,
               long long total,const std::atomic<bool>& stop,const PaceCallback& pace){
    // The coordinator may shorten the goal while WinINet has a read in
    // flight. Only the coordinator commits, and it clips at the new boundary.
    for(int attempt=0;attempt<3 && !stop;++attempt){
        DWORD pos=r.received,end=r.goal;
        if(pos>=end)return;
        wstring bounds=decimal(r.start+pos)+L"-"+decimal(r.start+end-1);
        wstring headers=L"Accept-Encoding: identity\r\nRange: bytes="+bounds+L"\r\nIf-Range: "+tag+L"\r\n";
        Internet request{InternetOpenUrlW(session,url.c_str(),headers.c_str(),headers.size(),
            INTERNET_FLAG_KEEP_CONNECTION|INTERNET_FLAG_RELOAD|INTERNET_FLAG_NO_CACHE_WRITE|INTERNET_FLAG_NO_UI|INTERNET_FLAG_NO_COOKIES,0)};
        DWORD code=0,size=sizeof(code);
        if(request.h && HttpQueryInfoW(request.h,HTTP_QUERY_STATUS_CODE|HTTP_QUERY_FLAG_NUMBER,&code,&size,nullptr)){
            if(code==206 && header(request.h,L"ETag")==tag &&
               header(request.h,L"Content-Range")==L"bytes "+bounds+L"/"+decimal(total)){
                r.stage=1;
                while(!stop && pos<r.goal){
                    DWORD got=0;
                    if(!InternetReadFile(request.h,r.data.data()+pos,std::min<DWORD>(65536,end-pos),&got) || !got)break;
                    pos+=got;r.received=pos;
                    if(pace)pace(got);
                }
                if(pos>=r.goal || stop)return;
            }else if(code<500 && code!=408)break;
        }
        r.stage=0;
        if(attempt<2){r.retried=true;Sleep(150u<<attempt);}
    }
    r.failed=!stop && r.received<r.goal;
}
enum class WaveResult { complete, paused, fallback };
WaveResult parallelDownload(const wstring& url,const wstring& tag,HANDLE output,long long& offset,
                            long long total,ProgressCallback progress,ConnectionCallback connection,const PaceCallback& pace){
    const long long initial=offset,remaining=total-initial;
    const int lanes=laneCount(remaining);
    engine::Window window(lanes);
    constexpr DWORD low=128*1024,high=2*1024*1024;
    Range slot[maxLanes];
    std::map<long long,std::vector<char>> ready;
    long long next=offset,buffered=0;
    std::unique_ptr<engine::Pool> workers;
    try{workers.reset(new engine::Pool(lanes));}catch(const std::exception&){return WaveResult::fallback;}
    auto& pool=*workers;
    auto launch=[&](int i,long long start,DWORD bytes){
        auto& r=slot[i];r.start=start;r.goal=bytes;r.received=0;r.stage=0;r.failed=false;
        r.data.resize(bytes);r.started=GetTickCount();
        pool.submit(i,[&,i](HINTERNET session){readRange(slot[i],session,url,tag,total,pool.stop,pace);});
    };
    auto schedule=[&](int i){
        int active=0;
        for(int k=0;k<lanes;++k)active+=pool.busy(k);
        if(active>=window.limit)return;
        if(next<total){
            // Bound out-of-order memory when the earliest range is slow.
            if(buffered>=8*1024*1024)return;
            auto bytes=DWORD(std::min<long long>(total-next,slot[i].block));
            launch(i,next,bytes);next+=bytes;
            return;
        }
        // Split the largest outstanding tail rather than leaving a lane idle.
        int donor=-1;DWORD largest=2*low;
        for(int k=0;k<lanes;++k)if(pool.busy(k)){
            DWORD goal=slot[k].goal,got=slot[k].received;
            if(goal>got && goal-got>largest){largest=goal-got;donor=k;}
        }
        if(donor<0)return;
        Range& r=slot[donor];
        DWORD old=r.goal,cut=old-largest/2;
        if(r.received>=cut)return;
        r.goal=cut;
        launch(i,r.start+cut,old-cut);
    };
    auto collect=[&](int i){
        auto& r=slot[i];
        DWORD n=std::min(r.received.load(),r.goal.load());
        if(n){
            r.data.resize(n);buffered+=n;r.done+=n;
            ready.emplace(r.start,std::move(r.data));
            DWORD elapsed=std::max<DWORD>(1,GetTickCount()-r.started);
            // Aim for roughly one second of work, smoothing read jitter.
            DWORD target=DWORD(std::min<long long>(high,std::max<long long>(low,1000LL*n/elapsed)));
            r.block=(r.block+target)/2;
        }
        r.goal=0;r.received=0;
        while(!ready.empty() && ready.begin()->first==offset){
            auto& data=ready.begin()->second;
            DWORD written=0;
            check(WriteFile(output,data.data(),DWORD(data.size()),&written,nullptr) && written==data.size(),"Disk write failed.");
            offset+=written;buffered-=written;ready.erase(ready.begin());
        }
    };
    for(int i=0;i<lanes;++i){
        slot[i].block=DWORD(std::max<long long>(low,std::min<long long>(high,remaining/(window.limit*3))));
        schedule(i);
    }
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
                current+=n;
                if(connection && (goal || r.done))connection(i+1,r.done+n,!goal?L"Closed":r.stage?L"Receiving":L"Connecting",
                                         r.done+goal,{offset,goal?r.start:-1,n});
            }
            if(progress && !progress(current,total)){paused=true;break;}
            int previous=window.limit;
            window.sample(current-initial,retry,now);
            if(previous<window.limit && next<total)
                for(int k=0;k<lanes;++k)if(!pool.busy(k))schedule(k);
            sampled=now;
        }
        int i=pool.wait(75);
        if(i<0){
            bool pending=false;
            for(int k=0;k<lanes;++k)pending|=pool.busy(k);
            if(!pending)break;
            continue;
        }
        collect(i);
        if(slot[i].failed)break;
        for(int k=0;k<lanes;++k)if(!pool.busy(k))schedule(k);
        if(now-flushed>=5000){check(FlushFileBuffers(output),"Cannot save partial download.");flushed=now;}
    }
    pool.shutdown();
    // Preserve only contiguous bytes across a pause, cancellation or fallback.
    for(int i=0;i<lanes;++i)if(slot[i].goal)collect(i);
    if(connection)for(int i=0;i<lanes;++i)
        connection(i+1,slot[i].done,paused?L"Paused":offset==total?L"Closed":L"Stopped",slot[i].done,{offset,-1,0});
    if(paused){check(FlushFileBuffers(output),"Cannot save partial download.");return WaveResult::paused;}
    return offset==total?WaveResult::complete:WaveResult::fallback;
}
}
