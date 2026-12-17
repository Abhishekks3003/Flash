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
        if(mode==L"portable" && n==4){
            auto tools=programDirectory()+L"AppFiles\\tools\\";
            assert(mediaTool(L"ffprobe.exe")==tools+L"ffprobe.exe");
            assert(adaptive::ffmpegPath()==tools+L"ffmpeg.exe");
            assert(mediaOptions().find(tools+L"node.exe")!=wstring::npos);
            Job job;job.url=args[2];job.path=args[3];job.stream=true;
            job.preparation=prepareVideo(job.url);
            assert(job.preparation && WaitForSingleObject(job.preparation->process,30000)==WAIT_OBJECT_0);
            DWORD code=1;
            assert(GetExitCodeProcess(job.preparation->process,&code) && code==0);
            assert(downloadMedia(job)==DownloadResult::complete);
            assert(videoDimensions(job.path)==MAKELONG(160,90));
            return 0;
        }
        if(mode==L"rules"){
            adaptive::PlaylistCookies session;
            const wstring playlist=L"https://cdn.example/video/master.m3u8";
            session.accept(playlist,L"track=ok; Secure; Path=/video; Domain=.cdn.example");
            assert(session.header(L"https://cdn.example/video/720.m3u8")==L"Cookie: track=ok\r\n");
            assert(session.header(L"https://other.example/video/720.m3u8").empty());
            assert(session.header(L"https://cdn.example:8443/video/720.m3u8").empty());
            assert(session.header(L"http://cdn.example/video/720.m3u8").empty());
            assert(session.header(L"https://cdn.example/videos/seg.ts").empty());
            assert(adaptive::PlaylistCookies{}.header(playlist).empty());
            session.accept(playlist,L"track=gone; Path=/video; Max-Age=0");
            assert(session.header(playlist).empty());
            session.accept(playlist,L"track=old; Expires=Wed, 21 Oct 2015 07:28:00 GMT");
            assert(session.header(playlist).empty());
            Job j;j.total=512LL<<20;j.state=State::paused;
            assert(choosePriority(j,true)==0 && choosePriority(j,false)==1);
            j.received=j.total-1024;assert(choosePriority(j,true)==2);
            assert(clockValue(L"23:59")==1439 && clockValue(L"24:00")==-1);
            Schedule night{true,1320,120};
            assert(night.inside(0) && night.inside(1320) && !night.inside(120));
            night.days=1<<6;
            assert(night.runsOn(1320,6) && night.runsOn(119,0) && !night.runsOn(120,0) && !night.runsOn(60,1));
            assert(batchLinkKey(L"https://A.org/File?a=b#top")==batchLinkKey(L"https://a.org/File?a=b"));
            assert(batchLinkKey(L"https://a.org/File?a=b")!=batchLinkKey(L"https://a.org/file?a=b"));
            assert(batchLinkKey(L"https://a.org/File?a=b")!=batchLinkKey(L"https://a.org/File?a=c"));
            Job member;member.batch=12;member.state=State::waiting;
            assert(!changeGroupMember(member,true,13) && !changeGroupMember(member,false,0));
            assert(changeGroupMember(member,true,12) && member.state==State::paused && member.resumeToQueue);
            assert(changeGroupMember(member,false,12) && member.state==State::waiting);
            member.state=State::downloading;member.scheduled=true;
            assert(changeGroupMember(member,true,12) && member.stop && member.state==State::pausing);
            assert(!changeGroupMember(member,false,12));
            member.state=State::paused;
            assert(changeGroupMember(member,false,12) && member.state==State::waiting);
            member.state=State::queued;
            assert(changeGroupMember(member,true,12) && changeGroupMember(member,false,12) && member.state==State::queued);
            for(auto state:{State::failed,State::cancelled,State::complete}){
                member.state=state;
                assert(!changeGroupMember(member,true,12) && !changeGroupMember(member,false,12));
                assert(!skipExisting(member));
            }
            for(int k=0;k<2;++k){
                std::unique_ptr<Job> flow(new Job);
                flow->state=State::downloading;flow->speed=k?1e6:12e6;flow->lastData=GetTickCount();
                flow->setShare(200000);jobs.push_back(std::move(flow));
            }
            jobs[0]->limit=8000000;
            balanceBandwidth();
            assert(jobs[0]->rate==8000000 && !jobs[1]->rate);
            jobs[0]->limit=0;jobs[0]->priority=0;jobs[1]->priority=2;
            // Do not throttle a fast host when the high-priority peer cannot use its share.
            balanceBandwidth();assert(!jobs[0]->rate && !jobs[1]->rate);
            jobs[0]->speed=3.5e6;jobs[1]->speed=9.5e6;
            balanceBandwidth();assert(jobs[0]->rate>0 && jobs[0]->rate<3500000 && jobs[1]->rate==0);
            jobs.clear();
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
        if(n!=4 && !(mode==L"media" && n==5 && wstring(args[4])==L"1080"))return 2;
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
            jobs[2]->batch=65000;jobs[2]->resumeToQueue=true;
            for(auto state:{State::queued,State::pausing,State::downloading}){
                std::unique_ptr<Job> j(new Job);
                j->state=state;j->path=args[3];j->batch=42;j->scheduled=state!=State::pausing;
                j->returnToQueue=state==State::pausing;
                jobs.push_back(std::move(j));
            }
            assert(save());jobs.clear();load();
            assert(jobs.size()==6 && jobs[0]->state==State::waiting && jobs[0]->automatic);
            assert(jobs[1]->state==State::paused && jobs[1]->automatic);
            assert(jobs[2]->state==State::paused && !jobs[2]->automatic);
            assert(jobs[2]->batch==65000 && jobs[2]->resumeToQueue);
            assert(jobs[3]->batch==42 && jobs[3]->state==State::waiting);
            assert(jobs[4]->state==State::waiting && jobs[5]->state==State::paused);
            auto folder=history.substr(0,history.find_last_of(L"\\/")+1);
            std::wistringstream links(L"https://example.org/fixture.bin\nhttps://Example.org/asset.bin\n"
                L"HTTPS://example.org/asset.bin#top\nhttps://other.org/asset.bin\nhttps://example.org/asset.bin.part");
            std::vector<std::unique_ptr<Job>> batch;
            int duplicates=0;
            assert(prepareBatch(links,folder,true,true,batch,duplicates).empty());
            assert(duplicates==2 && batch.size()==3);
            assert(batch[0]->batch && batch[0]->batch==batch[2]->batch && batch[0]->state==State::waiting);
            assert(batch[1]->path==folder+L"asset (1).bin" && batch[2]->path!=batch[0]->path+L".part");
            assert(batchCollision({L"test.part.state"},L"test") && !batchCollision({L"test"},L"other"));
            std::wistringstream copies(L"https://example.org/fixture.bin");
            batch.clear();duplicates=0;
            assert(prepareBatch(copies,folder,false,false,batch,duplicates).empty());
            assert(!duplicates && batch.size()==1 && batch[0]->state==State::queued);
            assert(WritePrivateProfileStringW(L"Schedule",L"Window",L"1 64 1320 120",settingsPath().c_str()));
            loadSchedule();assert(schedule.runsOn(1,0));
            assert(WritePrivateProfileStringW(L"Schedule",L"Window",L"1 64 1320",settingsPath().c_str()));
            loadSchedule();assert(!schedule.enabled);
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
            if(n==5)j.resolution=MAKELONG(1920,1080);
            DownloadResult outcome;
            return adaptive::download(j,outcome) && outcome==DownloadResult::complete?0:5;
        }
    }catch(const std::exception& e){fprintf(stderr,"%s\n",e.what());return 6;}
    catch(...){return 7;}
    return 2;
}
