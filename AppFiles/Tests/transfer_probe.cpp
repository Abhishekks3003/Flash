// Console driver. Redirect only the fictional referral page to the loopback
// fixture. Real transfers and the optional HTTP/2 probe use normal WinINet.
#define UNICODE
#define DOWNLOAD_GUI
#include <windows.h>
#include <wininet.h>
#include <string>
#include <atomic>
static std::atomic<unsigned> requests{0},http2{0};
static std::wstring fixture;
static HINTERNET openProbe(HINTERNET h,LPCWSTR url,LPCWSTR headers,DWORD n,DWORD flags,DWORD_PTR ctx){
    if(!fixture.empty() && std::wstring(url)==L"https://flash.invalid/page")url=fixture.c_str();
    ++requests;
    auto request=InternetOpenUrlW(h,url,headers,n,flags,ctx);
    DWORD used=0,size=sizeof(used);
    if(request && InternetQueryOptionW(request,149,&used,&size) && (used&2))++http2;
    return request;
}
#define InternetOpenUrlW openProbe
#include "../Source/download.cpp"
#undef InternetOpenUrlW
int main(){
    int argc;
    auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    if(argc!=4)return 2;
    wstring mode=argv[1],url=argv[2],path=argv[3];
    try{
        if(mode==L"refresh"){
            if(url.find(L"http://127.0.0.1:")!=0)return 3;
            fixture=url+L"/page";
            url+=L"/item.mp4?token=old";
            try{run(url,path,{},{},{},true);return 4;}catch(const SourceUnavailable&){}
            auto fresh=refreshFileLink(L"https://flash.invalid/page",url,[]{return false;});
            if(fresh.empty() || !sameAsset(url,fresh))return 5;
            url=fresh;
        }
        if(mode==L"auto" || mode==L"single"){
            engine::preference()=mode==L"single"?1:0;
            DWORD start=GetTickCount(),first=0;
            auto result=run(url,path,[&](long long n,long long){
                if(n && !first)first=GetTickCount()-start;
                return true;
            });
            std::cout<<"elapsed_ms="<<GetTickCount()-start<<" first_ms="<<first
                     <<" requests="<<requests.load()<<" http2="<<http2.load()<<std::endl;
            return result==DownloadResult::complete?0:10;
        }
        if(mode==L"protocol"){
            engine::Session session;
            DWORD flag=2;
            BOOL ok=InternetSetOptionW(session.h,148,&flag,sizeof(flag));
            std::cout<<"WinINet option 148: "<<ok<<" error="<<(ok?0:GetLastError())<<std::endl;
        }
        if(mode==L"pause-gap"){
            auto result=run(url,path,[](long long got,long long){return got<(6<<20);});
            if(result!=DownloadResult::paused)return 7;
            WIN32_FILE_ATTRIBUTE_DATA attr{};
            if(!GetFileAttributesExW((path+L".part").c_str(),GetFileExInfoStandard,&attr))return 8;
            long long saved=savedDirectBytes(path,attr.nFileSizeLow);
            std::cout<<"Contiguous "<<attr.nFileSizeLow<<" saved "<<saved<<std::endl;
            return saved>=(6<<20) && saved>attr.nFileSizeLow?0:9;
        }
        return run(url,path)==DownloadResult::complete?0:6;
    }catch(const std::exception& e){std::cerr<<e.what()<<std::endl;return 1;}
}
