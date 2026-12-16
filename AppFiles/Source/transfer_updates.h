#pragma once
void signalProgress(Job& job){
    auto& u=job.updates;
    if(!u.posted && window)u.posted=PostMessageW(window,progressMsg,(WPARAM)&job,0)!=FALSE;
}
void updateConnection(Job& job,int id,long long bytes,const wchar_t* state,long long assigned,DownloadSpan span={}){
    TransferUpdates::Guard guard(job.updates);
    job.updates.connections[id]={bytes,state,assigned,span};
    signalProgress(job);
}
bool reportMetrics(Job& job,long long bytes,long long total,long long network,bool estimated,bool finishing,
                   int segmentsDone=0,int segmentsTotal=0,bool force=false) {
    DWORD now=GetTickCount();
    if(job.firstReport || now-job.lastReport>=180 || finishing || force) {
        TransferUpdates::Guard guard(job.updates);
        job.updates.progress={bytes,total,network,estimated,finishing,segmentsDone,segmentsTotal};
        job.updates.hasProgress=true;
        signalProgress(job);
        job.firstReport=false; job.lastReport=now;
    }
    return !job.stop.load();
}
bool report(Job& job,long long bytes,long long total){
    return reportMetrics(job,bytes,total,bytes,false,false);
}
