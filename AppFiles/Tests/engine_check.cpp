#include "../Source/gui.cpp"
#include <cassert>
unsigned __stdcall pauseAfterPiece(void* arg){
    auto& j=*static_cast<Job*>(arg);
    auto file=stageDir(j)+L"\\media.native.video";
    for(int i=0;i<500 && !fileSize(file);++i)Sleep(10);
    j.stop.store(true);
    return 0;
}
// Console-only driver. No WinMain, tray or browser.
int main(){
    int n;auto args=CommandLineToArgvW(GetCommandLineW(),&n);
    if(n<2)return 2;
    try{
        wstring mode=args[1];
        if(mode==L"rules"){
            Job j;j.total=512LL<<20;j.state=State::paused;
            assert(choosePriority(j,true)==0 && choosePriority(j,false)==1);
            j.received=j.total-1024;assert(choosePriority(j,true)==2);
            assert(clockValue(L"23:59")==1439 && clockValue(L"24:00")==-1);
            Schedule night{true,1320,120};
            assert(night.inside(0) && night.inside(1320) && !night.inside(120));
            engine::Window lanes(32);
            DWORD now=lanes.tick;
            long long bytes=0;
            auto feed=[&](int n,bool retry=false){now+=900;bytes+=n;lanes.sample(bytes,retry,now);};
            assert(lanes.limit==4);
            feed(15000000);assert(lanes.limit==8);
            feed(30000000);assert(lanes.limit==16);
            feed(60000000);assert(lanes.limit==32);
            feed(61000000);assert(lanes.limit==16);
            for(int i=0;i<4;++i)feed(60000000);
            assert(lanes.limit==16);
            feed(60000000);assert(lanes.limit==24);
            feed(0,true);feed(0,true);assert(lanes.limit==12);
            for(int i=0;i<3;++i)feed(100000);
            assert(lanes.limit==12);
            feed(100000);assert(lanes.limit==13);
            feed(0);feed(0);assert(lanes.limit==7);
            engine::activeJobs()=10;feed(100000);assert(lanes.limit==6);
            engine::activeJobs()=1;
            for(int cap:connectionChoices){
                engine::preference()=cap;
                engine::Window manual(engine::ceiling());
                for(int i=1;i<=8;++i)manual.sample(100000LL*i*i,false,manual.tick+800);
                assert(manual.limit==(cap?cap:32));
            }
            engine::preference()=0;
            assert(sameAsset(L"https://cdn.example/a.mp4?oe=1",L"https://cdn.example/a.mp4?oe=2"));
            assert(!sameAsset(L"https://cdn.example/a.mp4?oe=1",L"https://cdn.example/b.mp4?oe=2"));
            j.path=L"missing.mp4";j.url=L"https://cdn.example/a.mp4";j.source.url=L"https://example.org/page";
            j.received=0;assert(canRelink(j));j.received=512;assert(!canRelink(j));
            return 0;
        }
        if(mode==L"mux" && n==5)return adaptive::fragments::combine(args[2],args[3],args[4],[]{return false;})?0:3;
        if(n!=4)return 2;
        if(mode==L"history"){
            history=args[2];
            if(!absentOnDisk(history) || !absentOnDisk(settingsPath()) || !absentOnDisk(history+L".tmp"))return 11;
            saveRemoval(Removal::file);assert(savedRemoval()==Removal::file);
            saveRemoval(Removal::ask);assert(savedRemoval()==Removal::ask);
            for(auto state:{State::waiting,State::downloading,State::paused}){
                std::unique_ptr<Job> j(new Job);
                j->state=state;j->path=args[3];j->automatic=state!=State::paused;
                j->url=L"https://example.org/fixture.bin";jobs.push_back(std::move(j));
            }
            save();jobs.clear();load();
            assert(jobs.size()==3 && jobs[0]->state==State::waiting && jobs[0]->automatic);
            assert(jobs[1]->state==State::paused && jobs[1]->automatic);
            assert(jobs[2]->state==State::paused && !jobs[2]->automatic);
            return 0;
        }
        if(mode==L"file")return run(args[2],args[3],{},{},{},true)==DownloadResult::complete?0:4;
        if(mode==L"signed"){
            Job j;j.path=args[3];j.url=wstring(args[2])+L"?oe=1";j.state=State::failed;
            try{run(j.url,j.path,{},{},{},true);return 8;}catch(const SourceUnavailable&){}
            auto fresh=wstring(args[2])+L"?oe=2";
            assert(sameAsset(j.url,fresh) && canRelink(j));
            assert(relink(j,fresh,{},false,L""));
            return run(j.url,j.path,{},{},{},true)==DownloadResult::complete?0:9;
        }
        if(mode==L"interrupt"){
            Job j;j.path=args[3];j.url=args[2];j.state=State::paused;
            auto result=run(j.url,j.path,[](long long n,long long){return n<65536;});
            assert(result==DownloadResult::paused);
            auto part=j.path+L".part";auto saved=fileSize(part);
            assert(saved && !canRelink(j) && !relink(j,L"https://example.org/new",{},false,L""));
            assert(fileSize(part)==saved);
            return run(j.url,j.path)==DownloadResult::complete?0:10;
        }
        if(mode==L"media-pause"){
            Job j;j.url=args[2];j.path=args[3];j.stream=true;
            auto file=stageDir(j)+L"\\media.native.video";
            HANDLE timer=(HANDLE)_beginthreadex(nullptr,0,pauseAfterPiece,&j,0,nullptr);
            assert(timer);
            auto join=[&]{WaitForSingleObject(timer,INFINITE);CloseHandle(timer);};
            DownloadResult result;
            bool handled=false;
            try{handled=adaptive::download(j,result);}catch(...){join();throw;}
            join();
            assert(handled && result==DownloadResult::paused && fileSize(file)>0);
            return 0;
        }
        if(mode==L"media"){
            Job j;j.url=args[2];j.path=args[3];j.stream=true;
            DownloadResult outcome;
            return adaptive::download(j,outcome) && outcome==DownloadResult::complete?0:5;
        }
    }catch(const std::exception& e){fprintf(stderr,"%s\n",e.what());return 6;}
    catch(...){return 7;}
    return 2;
}
