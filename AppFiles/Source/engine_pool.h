#pragma once
#include <windows.h>
#include <wininet.h>
#include <process.h>
#include <atomic>
#include <functional>
#include <memory>
#include <stdexcept>
#include <vector>
#include <exception>
#include <algorithm>

// One shared WinINet pool per transfer. Only the coordinator owns
// the ready queue, commits bytes or calls the UI. Events publish task data.
namespace engine {
constexpr int maxParallel=32;
inline std::atomic<int>& preference(){static std::atomic<int> cap{0};return cap;}
inline std::atomic<int>& activeJobs(){static std::atomic<int> count{1};return count;}
inline int ceiling(){
    int requested=preference().load();
    return requested>0 && requested<=maxParallel ? requested : maxParallel;
}
inline int fairLimit(int maximum){
    int jobs=activeJobs().load();
    int share=64/(jobs>0?jobs:1);
    return share<maximum ? (share>0?share:1) : maximum;
}
// Constants are missing from the bundled older MinGW headers. WinINet
// negotiates ALPN and handles peer stream limits, with HTTP/1.1 fallback.
inline bool negotiatedH2(HINTERNET request){
    DWORD protocol=0,size=sizeof(protocol);
    return InternetQueryOptionW(request,149,&protocol,&size) && (protocol&2);
}
inline void configure(HINTERNET h){
    DWORD h2=2,timeout=12000;
    InternetSetOptionW(h,148,&h2,sizeof(h2));
    for(DWORD opt:{INTERNET_OPTION_CONNECT_TIMEOUT,INTERNET_OPTION_RECEIVE_TIMEOUT,INTERNET_OPTION_SEND_TIMEOUT})
        InternetSetOptionW(h,opt,&timeout,sizeof(timeout));
}
struct Window {
    int limit,maximum,hold=0,slow=0;
    DWORD tick=GetTickCount(),lastError=0;
    double baseline=0;
    long long mark=0;
    int beforeProbe=0,step=0;
    bool backoff=false;
    explicit Window(int n):limit(n>4?4:n),maximum(n){}
    // Sample cumulative bytes across all lanes, including unfinished reads.
    // A lower limit only stops new assignments, never interrupts a write.
    void sample(long long total,bool retry,DWORD now){
        DWORD span=now-tick;
        int cap=fairLimit(maximum);
        if(limit>cap){
            limit=cap;beforeProbe=step=slow=0;baseline=0;
            mark=total;tick=now;span=0;
        }
        if(backoff && now-lastError>=2000)backoff=false;
        if(retry){
            if(!backoff)limit=(limit+1)/2;
            lastError=tick=now;mark=total;backoff=true;
            baseline=0;beforeProbe=0;step=1;slow=0;hold=3;
            return;
        }
        if(span<600)return;
        double rate=(total-mark)*1000./span;
        mark=total;tick=now;
        if(rate<=0){
            if(baseline && ++slow>=2){
                limit=(limit+1)/2;baseline=0;slow=0;hold=3;beforeProbe=0;step=1;
            }
            return;
        }
        if(beforeProbe && rate<baseline*1.05){
            step=(limit-beforeProbe+1)/2;
            limit=beforeProbe;hold=4;slow=0;beforeProbe=0;baseline=0;
            return;
        }
        if(beforeProbe)step=rate>=baseline*1.25 ? 0 : (limit-beforeProbe+1)/2;
        beforeProbe=0;
        if(baseline && rate<baseline*.70){
            if(++slow>=2){
                if(limit>1)--limit;
                hold=2;slow=0;baseline=rate;
            }
            return;
        }
        slow=0;
        baseline=baseline ? baseline*.4+rate*.6 : rate;
        if(hold){--hold;return;}
        if(limit<cap && !backoff){
            beforeProbe=limit;
            limit+=step ? step : limit;
            if(limit>cap)limit=cap;
            baseline=rate;
        }
    }
};
struct Session {
    HINTERNET h;
    Session():h(InternetOpenW(L"DownloadManager/2",INTERNET_OPEN_TYPE_PRECONFIG,nullptr,nullptr,0)){
        if(!h)throw std::runtime_error("Cannot start HTTP session.");
        configure(h);
    }
    Session(const Session&)=delete;
    ~Session(){InternetCloseHandle(h);}
};
class Pool {
    std::unique_ptr<Session> owned;
    HINTERNET shared;
    struct Lane {
        HINTERNET session=nullptr;
        HANDLE go=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        HANDLE done=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        HANDLE thread=nullptr;
        bool busy=false;
        std::atomic<bool> quit{false};
        std::function<void(HINTERNET)> task;
        std::exception_ptr error;
        DWORD elapsed=0,finished=0;
        double rate=0;
        static unsigned __stdcall loop(void* p){
            Lane& l=*static_cast<Lane*>(p);
            while(WaitForSingleObject(l.go,INFINITE)==WAIT_OBJECT_0 && !l.quit.load()){
                DWORD started=GetTickCount();
                try{l.task(l.session);}catch(...){l.error=std::current_exception();}
                l.elapsed=GetTickCount()-started;
                SetEvent(l.done);
            }
            return 0;
        }
        ~Lane(){
            if(thread){quit=true;SetEvent(go);WaitForSingleObject(thread,INFINITE);CloseHandle(thread);}
            if(go)CloseHandle(go);
            if(done)CloseHandle(done);
        }
    };
    std::vector<std::unique_ptr<Lane>> slots;
public:
    // Coordinator only. Use recent completed work as evidence that the
    // server is still delivering data quickly to other workers.
    double recentRate(int i,DWORD now)const{
        return slots[i] && now-slots[i]->finished<10000 ? slots[i]->rate : 0;
    }
    struct Health {
        DWORD checked=0,slowFor=0;
        long long mark=0;
        double rate=0;
        bool replaced=false;
        void reset(){
            *this=Health{};
            checked=GetTickCount();
        }
    };
    bool needsRecovery(Health& h,int lane,long long bytes,DWORD now,bool throttled)const{
        DWORD elapsed=now-h.checked;
        if(h.replaced || elapsed<500)return false;
        double peer=0;
        for(int k=0;k<int(slots.size());++k)
            if(k!=lane && slots[k] && now-slots[k]->finished<5000)
                peer=std::max(peer,slots[k]->rate);
        h.rate=1000.0*(bytes-h.mark)/elapsed;
        h.mark=bytes;h.checked=now;
        if(throttled || elapsed>2000 || peer<65536 || h.rate<0 || h.rate*4>=peer)h.slowFor=0;
        else h.slowFor+=elapsed;
        return h.slowFor>=3000;
    }
    std::atomic<bool> stop{false};
    explicit Pool(int count,HINTERNET session=nullptr):shared(session),slots(count){
        if(!session){owned.reset(new Session);shared=owned->h;}
    }
    bool busy(int i)const{return slots[i] && slots[i]->busy;}
    void record(int i,long long bytes){
        if(bytes<=0)return;
        Lane& lane=*slots[i];
        DWORD now=GetTickCount();
        double previous=recentRate(i,now);
        double measured=1000.0*bytes/std::max<DWORD>(16,lane.elapsed);
        lane.rate=previous ? previous*.65+measured*.35 : measured;
        lane.finished=now;
    }
    // Prefer proven workers when the concurrency window shrinks. A free
    // worker can always take work while all faster workers are occupied.
    int nextWorker(int limit)const{
        int best=-1,active=0;
        DWORD now=GetTickCount();
        for(int i=0;i<int(slots.size());++i){
            if(busy(i)){
                if(++active>=limit)return -1;
            }else if(best<0 || recentRate(i,now)>recentRate(best,now))best=i;
        }
        return best;
    }
    DWORD nextBlock(int i,DWORD previous,DWORD minimum,DWORD maximum)const{
        DWORD now=GetTickCount();
        double speed=recentRate(i,now);
        if(!speed)return previous;
        double fastest=speed;
        for(int k=0;k<int(slots.size());++k)fastest=std::max(fastest,recentRate(k,now));
        // Aim for one second of work. Scale all sizes together when the
        // fastest lane hits the memory cap, so slower lanes keep shorter ranges.
        double target=speed*std::min(1.0,maximum/fastest);
        DWORD lower=std::max(minimum,previous/2),upper=std::min(maximum,previous*2);
        return DWORD(std::max<double>(lower,std::min<double>(upper,target)));
    }
    void submit(int i,std::function<void(HINTERNET)> fn){
        if(!slots[i]){
            std::unique_ptr<Lane> l(new Lane);
            l->session=shared;
            if(!l->go || !l->done || !(l->thread=(HANDLE)_beginthreadex(nullptr,0,Lane::loop,l.get(),0,nullptr)))
                throw std::runtime_error("Cannot start transfer worker.");
            slots[i]=std::move(l);
        }
        Lane& l=*slots[i];
        if(l.busy)throw std::logic_error("Transfer slot already busy.");
        l.task=std::move(fn);l.error=nullptr;l.busy=true;SetEvent(l.go);
    }
    int wait(DWORD ms){
        HANDLE handles[MAXIMUM_WAIT_OBJECTS];int ids[MAXIMUM_WAIT_OBJECTS],n=0;
        for(int i=0;i<int(slots.size());++i)if(busy(i)){ids[n]=i;handles[n++]=slots[i]->done;}
        if(!n)return -1;
        DWORD k=WaitForMultipleObjects(n,handles,FALSE,ms);
        if(k==WAIT_TIMEOUT)return -1;
        if(k>=DWORD(n))throw std::runtime_error("Transfer worker wait failed.");
        int i=ids[k];slots[i]->busy=false;
        if(slots[i]->error)std::rethrow_exception(slots[i]->error);
        return i;
    }
    void shutdown(){stop=true;slots.clear();}
    ~Pool(){shutdown();}
};
}
