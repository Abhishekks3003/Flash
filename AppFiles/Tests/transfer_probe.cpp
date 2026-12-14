// Console driver. Redirect only the fictional referral page to the loopback
// fixture. Real transfers and the optional HTTP/2 probe use normal WinINet.
#define UNICODE
#define DOWNLOAD_GUI
#include <windows.h>
#include <wininet.h>
#include <string>
static std::wstring fixture;
static HINTERNET openProbe(HINTERNET h,LPCWSTR url,LPCWSTR headers,DWORD n,DWORD flags,DWORD_PTR ctx){
    if(!fixture.empty() && std::wstring(url)==L"https://flash.invalid/page")url=fixture.c_str();
    return InternetOpenUrlW(h,url,headers,n,flags,ctx);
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
        if(mode==L"protocol"){
            engine::Session session;
            DWORD flag=2;
            BOOL ok=InternetSetOptionW(session.h,148,&flag,sizeof(flag));
            std::cout<<"WinINet option 148: "<<ok<<" error="<<(ok?0:GetLastError())<<std::endl;
        }
        return run(url,path)==DownloadResult::complete?0:6;
    }catch(const std::exception& e){std::cerr<<e.what()<<std::endl;return 1;}
}
