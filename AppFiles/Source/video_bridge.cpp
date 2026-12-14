#define UNICODE
#include <windows.h>
#include <cstdio>
#include <io.h>
#include <fcntl.h>
#include <string>
#include <vector>
#include <sstream>
int digit(char c) {return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?10+c-'a':-1;}
int submit(std::string& reply) {
    DWORD n;
    if(fread(&n,4,1,stdin)!=1 || n<12 || n>24010) return false;
    std::string packet(n,' '); if(fread(&packet[0],1,n,stdin)!=n || packet.compare(0,8,"{\"hex\":\"")!=0 || packet.substr(n-2)!="\"}" || (n-10)%2)return false;
    std::string bytes;
    for(unsigned i=8;i+2<n;i+=2){
        int a=digit(packet[i]),b=digit(packet[i+1]);
        if(a<0||b<0||a*16+b==0)return false;
        bytes.push_back(char(a*16+b));
    }
    int count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),bytes.size(),nullptr,0);
    if(!count)return false;
    std::wstring url(count,0);
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,bytes.data(),bytes.size(),&url[0],count);
    // Theme probes must never launch the application or start a transfer.
    if(url==L"THEME"){
        DWORD_PTR mode=0;
        if(HWND app=FindWindowW(L"DownloadManagerLibrary",nullptr))
            SendMessageTimeoutW(app,WM_APP+19,0,0,SMTO_ABORTIFHUNG,250,&mode);
        if(mode!=1 && mode!=2){
            wchar_t dir[MAX_PATH];
            DWORD n=GetEnvironmentVariableW(L"LOCALAPPDATA",dir,MAX_PATH);
            if(!n || n>=MAX_PATH)return false;
            auto path=std::wstring(dir)+L"\\DownloadManager\\library.dat.ini";
            mode=GetPrivateProfileIntW(L"Dashboard",L"Theme",1,path.c_str())?1:2;
        }
        reply=mode==1?R"({"theme":"light"})":R"({"theme":"dark"})";
        return true;
    }
    bool file=url.compare(0,5,L"FILE\n")==0;
    bool warm=url.compare(0,5,L"WARM\n")==0;
    bool query=warm || url.compare(0,5,L"LIST\n")==0;
    DWORD picked=0;
    if(file || query)url.erase(0,5);
    else if(url.compare(0,5,L"PICK\n")==0){
        auto end=url.find(L'\n',5);
        if(end==std::wstring::npos)return false;
        unsigned w,h;wchar_t x;
        std::wistringstream size(url.substr(5,end-5));
        if(!(size>>w>>x>>h) || x!=L'x' || !h || w>32768 || h>32768)return false;
        picked=MAKELONG(w,h);
        url.erase(0,end+1);
    }
    bool media=!file && url.compare(0,6,L"MEDIA\n")==0;
    if(media)url.erase(0,6);
    if(!file && url.find(L"https://")!=0 && url.find(L"http://")!=0)return false;
    HWND app=FindWindowW(L"DownloadManagerLibrary",nullptr);
    if(warm && !app){
        reply=R"({"cold":true})";
        return true;
    }
    if(!app){
        wchar_t path[MAX_PATH];
        if(!GetModuleFileNameW(nullptr,path,MAX_PATH))return false;
        auto exe=std::wstring(path);exe.resize(exe.find_last_of(L'\\')+1);exe+=L"..\\..\\DownloadManager.exe";
        if((INT_PTR)ShellExecuteW(nullptr,L"open",exe.c_str(),L"--popup",nullptr,SW_SHOWNORMAL)<=32)return false;
        for(int i=0;i<100 && !app;++i){Sleep(100);app=FindWindowW(L"DownloadManagerLibrary",nullptr);}
    }
    COPYDATASTRUCT data{file?0x46494c31u:0x56494431u,DWORD((url.size()+1)*sizeof(wchar_t)),(void*)url.c_str()};
    if(!app)return false;
    if(media){
        DWORD_PTR supported=0;
        if(!SendMessageTimeoutW(app,WM_APP+7,0,0,SMTO_ABORTIFHUNG,2500,&supported) || supported!=0x444D4D01){
            reply=R"({"ok":false,"sizes":[],"error":"Tray: Exit Flash Download Manager, then reopen it"})";
            return false;
        }
        data.dwData=0x4D454431;
    }
    // Older managers accept a video URL but silently ignore the requested size.
    if(query || picked){
        DWORD_PTR version=0;
        if(!SendMessageTimeoutW(app,WM_APP+6,0,0,SMTO_ABORTIFHUNG,2500,&version) || version!=0x444D5101){
            reply=R"({"ok":false,"sizes":[],"error":"Tray: Exit Flash Download Manager, then reopen it"})";
            return false;
        }
    }
    if(query){
        data.dwData=media?0x4D515231:0x51525931;
        std::ostringstream out;
        out<<"{\"sizes\":[";
        int i=0,tries=0;
        for(;i<64 && tries<150;){
            DWORD_PTR result=0;
            if(!SendMessageTimeoutW(app,WM_COPYDATA,i,(LPARAM)&data,SMTO_ABORTIFHUNG,2500,&result)){
                reply=R"({"sizes":[],"error":"Desktop not responding"})";
                return false;
            }
            if(!result)break;
            if(result==1){++tries;Sleep(160);continue;}
            if(result==2 || result==3){
                reply=result==2?R"({"sizes":[],"error":"Media lookup failed"})":R"({"sizes":[],"error":"No compatible formats"})";
                return false;
            }
            if(i++)out<<',';
            out<<'"'<<LOWORD(result)<<'x'<<HIWORD(result)<<'"';
        }
        reply=tries>=150?R"({"sizes":[],"error":"Quality lookup timed out"})":out.str()+"]}";
        return true;
    }
    DWORD pid=0;GetWindowThreadProcessId(app,&pid);AllowSetForegroundWindow(pid);
    return SendMessageW(app,WM_COPYDATA,picked,(LPARAM)&data);
}
int main(){
    _setmode(_fileno(stdin),_O_BINARY);_setmode(_fileno(stdout),_O_BINARY);
    std::string reply;
    int status=submit(reply);
    if(reply.empty())reply=status==2?R"({"ok":true,"cancelled":true})":status?R"({"ok":true})":R"({"ok":false})";
    DWORD n=reply.size();fwrite(&n,4,1,stdout);fwrite(reply.data(),1,n,stdout);
}
