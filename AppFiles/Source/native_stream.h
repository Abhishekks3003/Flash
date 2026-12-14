#pragma once
namespace adaptive {
struct Handle {
    HANDLE h=INVALID_HANDLE_VALUE;
    Handle()=default;
    Handle(const Handle&)=delete;
    ~Handle(){close();}
    void close(){if(h!=INVALID_HANDLE_VALUE){CloseHandle(h);h=INVALID_HANDLE_VALUE;}}
    void open(const Text& path,DWORD access,DWORD disposition){
        close();
        h=CreateFileW(path.c_str(),access,FILE_SHARE_READ,nullptr,disposition,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        BY_HANDLE_FILE_INFORMATION meta{};
        if(h==INVALID_HANDLE_VALUE || !GetFileInformationByHandle(h,&meta) ||
           (meta.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)) || meta.nNumberOfLinks!=1)
            throw std::runtime_error("Cannot open native media staging file.");
    }
    void truncate(Count bytes){
        LARGE_INTEGER size{},pos{};pos.QuadPart=bytes;
        if(!GetFileSizeEx(h,&size) || size.QuadPart<bytes || !SetFilePointerEx(h,pos,nullptr,FILE_BEGIN) || !SetEndOfFile(h))
            throw std::runtime_error("Missing or incomplete media checkpoint. Re-download separately.");
    }
    void write(const void* data,DWORD n){
        DWORD written=0;
        if(!WriteFile(h,data,n,&written,nullptr) || written!=n)throw std::runtime_error("Could not write media data. Check free disk space.");
    }
    void flush(){if(!FlushFileBuffers(h))throw std::runtime_error("Could not save media data.");}
};
#include "fragment_mux.h"
struct Digest {
    HCRYPTPROV provider=0;
    HCRYPTHASH hash=0;
    ~Digest(){if(hash)CryptDestroyHash(hash);if(provider)CryptReleaseContext(provider,0);}
    void update(const void* p,DWORD n){
        if(!CryptHashData(hash,(BYTE*)p,n,0))throw std::runtime_error("Cannot hash media plan.");
    }
    void tracks(const Plan& plan,BYTE* out){
        if(!CryptAcquireContextW(&provider,nullptr,nullptr,PROV_RSA_AES,CRYPT_VERIFYCONTEXT) ||
           !CryptCreateHash(provider,0x800c,0,0,&hash))throw std::runtime_error("Cannot initialize SHA-256.");
        for(auto parts:{&plan.video,&plan.audio}){
            DWORD count=parts->size();update(&count,sizeof(count));
            for(auto& p:*parts){
                update(p.url.c_str(),DWORD((p.url.size()+1)*sizeof(wchar_t)));
                update(&p.offset,sizeof(p.offset));update(&p.length,sizeof(p.length));
            }
        }
        DWORD size=32;
        if(!CryptGetHashParam(hash,HP_HASHVAL,out,&size,0) || size!=32)throw std::runtime_error("Cannot validate media plan.");
    }
};
struct Checkpoint {
    BYTE hash[32];
    Count next=0,video=0,audio=0;
};
struct Staging {
    Text base;
    Checkpoint state{};
    Handle video,audio;
    explicit Staging(const Text& dir):base(dir+L"\\media.native"){}
    void save(){
        video.flush();if(audio.h!=INVALID_HANDLE_VALUE)audio.flush();
        Handle tmp;
        tmp.open(base+L".tmp",GENERIC_WRITE,OPEN_ALWAYS);tmp.truncate(0);tmp.write(&state,sizeof(state));tmp.flush();tmp.close();
        if(!MoveFileExW((base+L".tmp").c_str(),(base+L".state").c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
            throw std::runtime_error("Cannot save segment checkpoint.");
    }
    void open(const Plan& plan){
        Digest digest;digest.tracks(plan,state.hash);
        if(GetFileAttributesW((base+L".state").c_str())!=INVALID_FILE_ATTRIBUTES){
            Handle input;input.open(base+L".state",GENERIC_READ,OPEN_EXISTING);
            Checkpoint old{};DWORD got=0;
            if(!ReadFile(input.h,&old,sizeof(old),&got,nullptr) || got!=sizeof(old) ||
               memcmp(old.hash,state.hash,32) || old.next<0 || old.next>Count(plan.video.size()+plan.audio.size()) ||
               old.video<0 || old.audio<0 || old.video>maxValue || old.audio>maxValue)
                throw std::runtime_error("The playlist or quality changed. Use Re-download for a separate copy.");
            state=old;
        }
        video.open(base+L".video",GENERIC_WRITE,OPEN_ALWAYS);video.truncate(state.video);
        if(!plan.audio.empty()){
            audio.open(base+L".audio",GENERIC_WRITE,OPEN_ALWAYS);audio.truncate(state.audio);
        }
        save();
    }
    void append(const Text& path,bool sound){
        Handle chunk;chunk.open(path,GENERIC_READ,OPEN_EXISTING);
        char buffer[65536];
        Count appended=0;
        for(;;){
            DWORD n=0;
            if(!ReadFile(chunk.h,buffer,sizeof(buffer),&n,nullptr))throw std::runtime_error("Could not read media segment.");
            if(!n)break;
            (sound?audio:video).write(buffer,n);
            appended+=n;
        }
        (sound?state.audio:state.video)+=appended;
        ++state.next;
    }
};
struct Slot {
    std::atomic<bool> retried{false};
    Text path;
    int index=-1;
    bool ready=false;
    std::atomic<Count> received{0},expected{0},network{0};
};
Count trackBytes(const Plan& plan){
    Count sum=0;
    for(auto track:{&plan.video,&plan.audio})for(auto& p:*track){
        if(!p.length || p.length>maxValue-sum)return -1;
        sum+=p.length;
    }
    return sum;
}
void downloadPieces(Job& j,const Plan& plan,Staging& files){
    auto& saved=files.state;
    const int videos=plan.video.size(),count=videos+int(plan.audio.size());
    const int lanes=std::min(engine::ceiling(),count-int(saved.next));
    const Count total=trackBytes(plan);
    j.resumable.store(1);
    if(!lanes)return;
    Slot slots[engine::maxParallel];
    engine::Window window(lanes);
    engine::Pool pool(lanes);
    Reader reader{j.referrer,[&]{return pool.stop.load() || j.stop.load();}};
    auto start=[&](int k,int index){
        Slot& s=slots[k];s.index=index;s.ready=false;s.received=0;s.expected=0;
        s.path=files.base+L".slot"+num(k);
        pool.submit(k,[&,k,index](HINTERNET http){
            const auto& piece=index<videos?plan.video[index]:plan.audio[index-videos];
            auto& slot=slots[k];
            for(int attempt=0;;++attempt){
                reader.checkStop();slot.received=0;
                Handle temp;temp.open(slot.path,GENERIC_WRITE,OPEN_ALWAYS);temp.truncate(0);
                try{
                    reader.get(http,piece,1024LL*1024*1024,[&](const char* b,DWORD n,Count size){
                        slot.expected=size;temp.write(b,n);slot.received+=n;slot.network+=n;j.pace(n);
                    });
                    break;
                }catch(const SourceUnavailable&){throw;}
                catch(const TransientTransfer&){
                    if(attempt>=4)throw;
                    slot.retried=true;
                    for(int i=0;i<(5<<attempt);++i){reader.checkStop();Sleep(100);}
                }
            }
        });
    };
    int next=int(saved.next);
    DWORD last=GetTickCount()-250,checkpoint=GetTickCount();
    try{
        auto refill=[&]{
            int active=0;
            for(int k=0;k<lanes;++k)active+=pool.busy(k);
            for(int k=0;k<lanes && active<window.limit && next<count;++k)
                if(slots[k].index<0){start(k,next++);++active;}
        };
        refill();
        while(saved.next<count){
            reader.checkStop();
            DWORD now=GetTickCount();
            if(now-last>=200){
                Count network=0,received=saved.video+saved.audio;
                bool retry=false;
                for(int k=0;k<lanes;++k){
                    auto& s=slots[k];network+=s.network.load();
                    retry|=s.retried.exchange(false);
                    if(s.index<0)continue;
                    Count n=s.received.load();received+=n;
                    updateConnection(j,k+1,n,s.ready?L"Finished":n?L"Receiving":L"Connecting",s.expected?s.expected.load():-1);
                }
                // Only measured bytes are shown. Fragment sizes are often variable.
                if(!reportMetrics(j,received,total,network,false,false,int(saved.next),count))throw Cancelled{};
                window.sample(network,retry,now);
                refill();
                last=now;
            }
            int k=pool.wait(90);
            if(k<0)continue;
            slots[k].ready=true;
            for(;;){
                int commit=-1;
                for(int i=0;i<lanes;++i)if(slots[i].ready && slots[i].index==saved.next)commit=i;
                if(commit<0)break;
                auto& s=slots[commit];
                files.append(s.path,s.index>=videos);
                s.index=-1;s.ready=false;
                updateConnection(j,commit+1,s.received,L"Finished",s.received);
            }
            refill();
            if(now-checkpoint>=3000){files.save();checkpoint=now;}
        }
    }catch(...){
        pool.shutdown();
        // Only fully appended segments are committed to the checkpoint.
        Count network=0;
        for(int k=0;k<lanes;++k)network+=slots[k].network.load();
        reportMetrics(j,saved.video+saved.audio,total,network,false,false,int(saved.next),count,true);
        files.save();
        if(j.stop.load())throw Cancelled{};
        throw;
    }
    files.save();
}
Text ffmpegPath(){
    wchar_t paths[32768]={},exe[MAX_PATH]={};
    DWORD n=GetEnvironmentVariableW(L"PATH",paths,32768);
    if(!n || n>=32768)return {};
    n=SearchPathW(paths,L"ffmpeg.exe",nullptr,MAX_PATH,exe,nullptr);
    return n && n<MAX_PATH?exe:L"";
}
void mux(Job& j,const Text& exe,Staging& files,bool audio){
    files.video.close();files.audio.close();
    Count bytes=files.state.video+files.state.audio;
    if(!reportMetrics(j,bytes,bytes,bytes,false,true))throw Cancelled{};
    Text output=files.base+L".mux.mp4";
    if(!DeleteFileW(output.c_str()) && GetLastError()!=ERROR_FILE_NOT_FOUND)
        throw std::runtime_error("Cannot reset temporary MP4.");
    bool native=audio && fragments::combine(files.base+L".video",files.base+L".audio",output,[&]{return j.stop.load();});
    if(!native){
    if(exe.empty())throw std::runtime_error("FFmpeg required for this track format. Install it and resume.");
    const Text input=L" -protocol_whitelist file -format_whitelist mov,mp4,m4a,3gp,3g2,mj2,mpegts,matroska,webm,aac,mp3 -i \"";
    Text cmd=L"\""+exe+L"\" -nostdin -loglevel error -copyts -n"+input+files.base+L".video\"";
    if(audio)cmd+=input+files.base+L".audio\"";
    cmd+=audio?L" -map 0:v:0 -map 1:a:0":L" -map 0:v:0 -map 0:a:0?";
    cmd+=L" -c copy -movflags +faststart \""+output+L"\"";
    STARTUPINFOW si{};si.cb=sizeof(si);PROCESS_INFORMATION pi{};
    if(!CreateProcessW(exe.c_str(),&cmd[0],nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi))
        throw std::runtime_error("Could not launch FFmpeg.");
    CloseHandle(pi.hThread);
    while(WaitForSingleObject(pi.hProcess,100)==WAIT_TIMEOUT){
        if(j.stop.load()){TerminateProcess(pi.hProcess,1);WaitForSingleObject(pi.hProcess,INFINITE);break;}
    }
    DWORD code=1;GetExitCodeProcess(pi.hProcess,&code);CloseHandle(pi.hProcess);
    if(j.stop.load())throw Cancelled{};
    if(code || !fileSize(output))throw std::runtime_error("Could not merge media. Check FFmpeg and disk space.");
    }
    if(j.resolution){
        DWORD actual=videoDimensions(output);
        if(!actual || (LOWORD(j.resolution)?actual!=j.resolution:std::min(LOWORD(actual),HIWORD(actual))!=HIWORD(j.resolution)))
            throw std::runtime_error("The selected video resolution could not be verified.");
    }
    if(j.stop.load())throw Cancelled{};
    if(!MoveFileW(output.c_str(),j.path.c_str()))throw std::runtime_error("Cannot save MP4 to destination.");
    clearStage(j);
}
// A browser rendition must be a complete ranged MP4, either muxed or
// accompanied by a matching audio track. Keep signed URLs in staging only.
Plan browserPlan(const Text& input){
    Plan plan;
    std::wistringstream rows(input);
    Text line;
    while(std::getline(rows,line)){
        auto split=line.find(L' ');
        require(split!=Text::npos && plan.audio.empty());
        Count bytes=integer(line.substr(0,split));
        auto url=line.substr(split+1);
        require(bytes>0 && validStreamUrl(url) && url.find(L"https://")==0);
        auto path=url.find(L'/',8);
        require(path!=Text::npos && url.compare(path,15,L"/videoplayback?")==0);
        auto host=url.substr(8,path-8);
        const Text suffix=L".googlevideo.com";
        require(host.size()>suffix.size() && host.compare(host.size()-suffix.size(),suffix.size(),suffix)==0 &&
                host.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz0123456789.-")==Text::npos);
        auto& track=plan.video.empty()?plan.video:plan.audio;
        constexpr Count chunk=4*1024*1024;
        for(Count pos=0;pos<bytes;pos+=chunk)
            track.push_back({url,pos,std::min(chunk,bytes-pos),bytes});
    }
    require(!plan.video.empty());
    return plan;
}
bool browserDownload(Job& j,DownloadResult& outcome){
    if(!j.resolution || !youtubeWatch(j.url) || j.legacyMedia)return false;
    const auto sidecar=stageDir(j)+L"\\media.browser";
    bool resume=stageOwned(j) && GetFileAttributesW(sidecar.c_str())!=INVALID_FILE_ATTRIBUTES;
    Text tracks=j.browserTracks;
    if(resume){
        FILE* file=_wfopen(sidecar.c_str(),L"rb");
        bool ok=file && readText(file,tracks);
        if(file)fclose(file);
        if(!ok)throw std::runtime_error("Cannot read browser transfer checkpoint.");
    }else if(tracks.empty() || GetFileAttributesW(stageDir(j).c_str())!=INVALID_FILE_ATTRIBUTES)return false;
    auto exe=ffmpegPath();
    if(exe.empty() && !resume)return false;
    if(GetFileAttributesW(j.path.c_str())!=INVALID_FILE_ATTRIBUTES)throw std::runtime_error("Destination already exists.");
    bool created=false;
    try{
        auto plan=browserPlan(tracks);
        if(!resume){
            mediaOutput(j);
            created=true;
            FILE* file=_wfopen(sidecar.c_str(),L"wb");
            bool ok=file && writeText(file,tracks);
            if(file && fclose(file))ok=false;
            if(!ok)throw std::runtime_error("Cannot save browser transfer checkpoint.");
        }
        Staging files(stageDir(j));
        files.open(plan);
        downloadPieces(j,plan,files);
        mux(j,exe,files,!plan.audio.empty());
        outcome=DownloadResult::complete;
        return true;
    }catch(const Cancelled&){outcome=DownloadResult::paused;return true;}
    catch(const Unsupported&){
        if(resume || savedMediaBytes(j))throw std::runtime_error("Browser stream changed. Refresh the video link.");
    }catch(const SourceUnavailable&){
        if(resume || savedMediaBytes(j))throw;
    }
    if(created && !clearStage(j))throw std::runtime_error("Could not reset browser transfer.");
    j.browserTracks.clear();
    return false;
}
// Return false only when no native transfer has started. Never resume
// a partially assembled track with another engine.
bool download(Job& j,DownloadResult& outcome){
    if(browserDownload(j,outcome))return true;
    if(!j.stream || j.legacyMedia || !manifestUrl(j.url))return false;
    Staging files(stageDir(j));
    bool resume=GetFileAttributesW((files.base+L".state").c_str())!=INVALID_FILE_ATTRIBUTES;
    if(!resume && GetFileAttributesW(stageDir(j).c_str())!=INVALID_FILE_ATTRIBUTES){
        WIN32_FIND_DATAW data{};
        HANDLE found=FindFirstFileW((stageDir(j)+L"\\media.*").c_str(),&data);
        if(found!=INVALID_HANDLE_VALUE){FindClose(found);return false;}
    }
    auto exe=ffmpegPath();
    if(j.path.find(L'"')!=Text::npos || GetFileAttributesW(j.path.c_str())!=INVALID_FILE_ATTRIBUTES)
        throw std::runtime_error("Invalid or existing destination.");
    bool started=false;
    try{
        Reader reader{j.referrer,[&]{return j.stop.load();}};
        Plan plan;
        for(int retry=0;;++retry){
            try{plan=parse(j.url,reader,j.resolution);break;}
            catch(const TransientTransfer&){
                if(retry>=4)throw;
                for(int i=0;i<(10<<retry);++i){reader.checkStop();Sleep(100);}
            }
        }
        reader.checkStop();require(!plan.video.empty());
        mediaOutput(j);started=true;
        files.open(plan);downloadPieces(j,plan,files);
        mux(j,exe,files,!plan.audio.empty());
        outcome=DownloadResult::complete;
    }catch(const Cancelled&){outcome=DownloadResult::paused;}
    catch(const Unsupported&){
        if(started || resume)throw std::runtime_error("Unsupported or changed media segment. Check the original source.");
        return false;
    }
    return true;
}
} // namespace adaptive
