#pragma once
// Weighted max-min sharing. Reclaim bandwidth from demand-limited sources
// before capping busy transfers. Keep one hungry source free to discover
// extra capacity and give all sources an uncapped probe periodically.
int choosePriority(const Job& j,bool competing){
    if(j.total<=0 || j.estimated || !competing)return 1;
    long long left=std::max(0LL,j.total-j.received);
    if(left<=8LL*1024*1024 || left<=j.total/20)return 2;
    return left>=256LL*1024*1024?0:1;
}
void row(int);
void balanceBandwidth(){
    size_t competing=0;
    for(auto& p:jobs)if(activeTransfer(p->state))++competing;
    for(size_t i=0;i<jobs.size();++i){
        auto& j=*jobs[i];
        if(!j.automatic)continue;
        int level=choosePriority(j,competing>1);
        if(j.priority!=level){j.priority=level;row(int(i));}
    }
    static double capacity=0;
    static DWORD lastProbe=0;
    DWORD now=GetTickCount();
    struct Flow {Job* job;double weight,limit;bool fixed;};
    Flow live[maxDownloads];int count=0;
    double total=0,weight=0;
    bool constrained=false;
    for(auto& p:jobs){
        Job& j=*p;
        if(j.state!=State::downloading || j.finishing || j.speed<=0 || now-j.lastData>3000){
            j.setShare(0);continue;
        }
        double w=double(1<<j.priority);
        double limit=j.limit?double(j.limit):2e9;
        live[count++]={&j,w,limit,false};
        weight+=w;total+=j.speed;constrained|=j.share!=0;
    }
    // Equal priorities have no reason to cap each other. Leave spare
    // bandwidth available to a faster host while respecting user limits.
    bool equal=true;
    for(int i=1;i<count;++i)if(live[i].weight!=live[0].weight)equal=false;
    if(equal){
        for(int i=0;i<count;++i)live[i].job->setShare(0);
        capacity=0;lastProbe=now;return;
    }
    capacity=std::max(total,capacity*(constrained?.975:.88));
    if(now-lastProbe>=6000){
        lastProbe=now;
        for(int i=0;i<count;++i)live[i].job->setShare(0);
        return;
    }
    double budget=capacity*1.03;
    for(int pass=0;pass<count && weight>0;++pass){
        bool changed=false;
        for(int i=0;i<count && weight>0;++i){
            auto& f=live[i];if(f.fixed)continue;
            Job& j=*f.job;
            double target=budget*f.weight/weight;
            bool limitedByApp=j.share && j.speed>=.80*j.share;
            double demand=f.limit;
            if(!limitedByApp && j.speed<.78*target)
                demand=std::min(demand,std::max(16384.,j.speed*1.12));
            if(demand>=target)continue;
            budget-=demand;weight-=f.weight;f.fixed=true;changed=true;
            j.setShare(0); // Keeps the user's independent hard cap.
        }
        if(!changed)break;
    }
    if(weight<=0)return;
    int freeLane=-1;
    for(int i=0;i<count;++i){
        auto& f=live[i];if(f.fixed)continue;
        auto& j=*f.job;
        if(freeLane<0 || j.speed/f.weight<live[freeLane].job->speed/live[freeLane].weight)freeLane=i;
    }
    for(int i=0;i<count;++i){
        auto& f=live[i];if(f.fixed)continue;
        auto& j=*f.job;
        double target=budget*f.weight/weight;
        if(i==freeLane || j.speed<target*(j.share?.78:1.06)){j.setShare(0);continue;}
        if(j.share)target=.55*j.share+.45*target;
        j.setShare(LONG(std::min(2e9,std::max(16384.,target))));
    }
}
