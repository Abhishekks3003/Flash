#define UNICODE
#define _WIN32_IE 0x0600
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <process.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <io.h>
#include <sstream>
#include <iomanip>
#include <vector>
#include <memory>
#include <deque>
#include <cmath>
#include <map>
#include "download.h"

using std::wstring;
namespace {
constexpr UINT progressMsg=WM_APP+1, doneMsg=WM_APP+2;
enum { addId=101,pauseId,resumeId,removeId,folderId,openId,detailsId,cancelId,themeId,resetDeleteId,redownloadId,
       pauseAllId,resumeAllId,clearDoneId,priorityId,findId,shortcutsId,newestId,
       tasksMenu=160,fileMenu,downloadsMenu,viewMenu,helpMenu,
       allTab=180,activeTab,queuedTab,pausedTab,completeTab,failedTab };
enum class Removal { ask, entry, file };
enum { priorityLowId=2100,priorityNormalId,priorityHighId };
const wchar_t* const priorities[]={L"Low",L"Normal",L"High"};
enum class State { queued, downloading, pausing, paused, complete, failed };
struct Connection {long long bytes=0; wstring state;long long assigned=-1;bool dirty=true;};
struct ConnectionUpdate {int id; long long bytes; const wchar_t* state;long long assigned;};
constexpr UINT connectionMsg=WM_APP+3;
struct PreparedVideo {
    wstring title;
    std::vector<DWORD> sizes;
    bool parsed=false;
    HANDLE process=nullptr, group=nullptr;
    DWORD created=GetTickCount();
    wstring path;
    ~PreparedVideo(){
        if(group)CloseHandle(group);
        if(process){WaitForSingleObject(process,2000);CloseHandle(process);}
        if(!path.empty())DeleteFileW(path.c_str());
    }
};
struct Job {
    int viewIndex=-1; // UI thread only. A hidden transfer has no ListView row.
    std::atomic<bool> stop{false};
    int priority=1;
    DWORD lastData=0;
    std::atomic<LONG> rate{0}; // bytes/s, zero means unrestricted
    // All ranges share this job's budget. The UI never waits on the gate.
    CRITICAL_SECTION gate;
    DWORD tick=0;
    double debt=0;
    Job(){InitializeCriticalSection(&gate);}
    ~Job(){DeleteCriticalSection(&gate);}
    void pace(DWORD bytes){
        if(!rate.load())return;
        EnterCriticalSection(&gate);
        debt+=bytes;
        while(!stop.load()){
            LONG cap=rate.load();
            if(!cap){debt=0;break;}
            DWORD now=GetTickCount();
            debt=std::max(0.0,debt-(now-tick)*double(cap)/1000.0);
            tick=now;
            double wait=1000.0*debt/cap-60;
            if(wait<=0)break;
            Sleep((DWORD)std::min(50.0,std::ceil(wait)));
        }
        LeaveCriticalSection(&gate);
    }
    DWORD lastReport=0;
    bool firstReport=true;
    wstring referrer;
    bool stream=false;
    DWORD resolution=0;
    std::shared_ptr<PreparedVideo> preparation;
    std::vector<Connection> connections;
    size_t attemptBase=0;
    HWND progressWindow=nullptr;
    bool cancelling=false,legacyMedia=false;
    Removal pendingRemoval=Removal::ask;
    bool estimated=false,finishing=false;
    wstring url,path,error,description;
    State state=State::queued;
    bool running() const {return state==State::downloading || state==State::pausing;}
    void requestPause(){state=State::pausing;stop.store(true);}
    long long received=0,total=-1;
    double speed=0;
    DWORD sampled=0;
    std::deque<std::pair<DWORD,long long>> samples;
};
struct Progress { long long bytes,total,network;bool estimated,finishing; };
struct Result { State state; wstring error; };
std::vector<std::unique_ptr<Job>> jobs;
constexpr size_t maxDownloads=10;
// Recompute weighted shares on the UI thread from measured network bytes.
// A stalled server, a pending connection or a merge must not reserve bandwidth.
void balanceBandwidth(){
    static double peak=0;
    const DWORD now=GetTickCount();
    Job* live[maxDownloads]={};
    size_t n=0;
    double total=0,weights=0;
    bool limited=false;
    for(auto& ptr:jobs){
        auto& j=*ptr;
        if(j.state!=State::downloading || j.finishing || j.speed<=0 || now-j.lastData>3000){
            j.rate.store(0);continue;
        }
        live[n++]=&j;
        total+=j.speed;
        weights+=1<<j.priority;
        limited|=j.rate.load()!=0;
    }
    if(n<2){
        if(n)live[0]->rate.store(0);
        peak=0;return;
    }
    // Learn the actual link rate, leaving headroom for faster connections.
    // If a peer cannot use its allocation, return lost throughput to the
    // faster transfers. Never restrict the slowest normalized transfer.
    peak=limited?std::max(total,peak*0.99):total;
    const double share=peak*1.04/weights;
    double fastWeights=0;
    Job* slowest=live[0];
    for(size_t i=0;i<n;++i){
        Job& j=*live[i];
        int weight=1<<j.priority;
        if(j.speed/weight<slowest->speed/(1<<slowest->priority))slowest=&j;
    }
    auto overShare=[&](Job& j){
        return &j!=slowest && j.speed>share*(1<<j.priority)*(j.rate.load()?0.82:1.06);
    };
    for(size_t i=0;i<n;++i)if(overShare(*live[i]))fastWeights+=1<<live[i]->priority;
    double spare=fastWeights?(peak-total)/fastWeights:0;
    for(size_t i=0;i<n;++i){
        Job& j=*live[i];
        int weight=1<<j.priority;
        LONG previous=j.rate.load();
        double target=weight*(share+spare);
        bool throttle=overShare(j);
        if(previous && throttle)target=0.65*previous+0.35*target;
        j.rate.store(throttle?(LONG)std::max(32768.0,std::min(2000000000.0,target)):0);
    }
}
// Only the UI thread changes the queue. Running jobs stay alive until doneMsg.
size_t runningCount(){
    return std::count_if(jobs.begin(),jobs.end(),[](const std::unique_ptr<Job>& j){return j->running();});
}
bool pauseAll(){
    bool pending=false;
    for(auto& job:jobs)if(job->running()){job->requestPause();pending=true;}
    return pending;
}
HWND window,list,searchBox,detail,emptyList,summary,themeButton,totalSpeed;
HFONT font,uiText,uiStrong,uiIcon;
HBRUSH background,field;
bool closing=false;
constexpr UINT trayMsg=WM_APP+4,showManagerMsg=WM_APP+5;
UINT taskbarCreated=0;
NOTIFYICONDATAW tray{};
bool trayReady=false;
std::vector<HWND> prompts;
void installTray(HWND h){
    tray.cbSize=sizeof(tray);
    tray.hWnd=h;tray.uID=1;
    tray.uFlags=NIF_ICON|NIF_MESSAGE|NIF_TIP;
    tray.uCallbackMessage=trayMsg;
    tray.hIcon=LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1));
    lstrcpyW(tray.szTip,L"Download Manager");
    trayReady=Shell_NotifyIconW(NIM_ADD,&tray) || Shell_NotifyIconW(NIM_MODIFY,&tray);
    if(trayReady)KillTimer(h,10);
    else SetTimer(h,10,3000,nullptr);
}
void showManager(HWND h){
    if(closing)return;
    ShowWindow(h,IsIconic(h)?SW_RESTORE:SW_SHOW);
    SetForegroundWindow(h);
}
void trayMenu(HWND h){
    POINT pt{};GetCursorPos(&pt);
    HMENU menu=CreatePopupMenu();
    AppendMenuW(menu,MF_STRING,1,L"Open Download Manager");
    SetMenuDefaultItem(menu,1,FALSE);
    AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
    AppendMenuW(menu,MF_STRING,2,L"Exit Download Manager");
    SetForegroundWindow(h);
    UINT id=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,h,nullptr);
    DestroyMenu(menu);
    PostMessageW(h,WM_NULL,0,0);
    if(id==1)showManager(h);
    if(id!=2 || closing)return;
    closing=true;
    for(HWND prompt:prompts)EndDialog(prompt,IDCANCEL);
    if(pauseAll()){
        SetWindowTextW(detail,L"Saving progress...");
    }else DestroyWindow(h);
}
wstring history;
wstring value(HWND h) {
    wstring s(GetWindowTextLengthW(h)+1,L'\0');
    s.resize(GetWindowTextW(h,&s[0],s.size())); return s;
}
wstring nameOf(const wstring& path) { return path.substr(path.find_last_of(L"\\/")+1); }
wstring safeTitle(const wstring& input){
    wstring s;
    for(wchar_t c:input){
        if(c<=32 || wcschr(L"<>:\"/\\|?*",c) || (c>=0x202a && c<=0x202e) || (c>=0x2066 && c<=0x2069))c=L' ';
        if(c==L' ' && (s.empty() || s.back()==L' '))continue;
        s+=c;
        if(s.size()>=140)break;
    }
    while(!s.empty() && (s.back()==L' ' || s.back()==L'.' || (s.back()>=0xd800 && s.back()<=0xdbff)))s.pop_back();
    wstring stem=s.substr(0,s.find(L'.'));
    if(!stem.empty())CharUpperBuffW(&stem[0],stem.size());
    if(stem==L"CON" || stem==L"PRN" || stem==L"AUX" || stem==L"NUL" ||
       (stem.size()==4 && (stem.substr(0,3)==L"COM" || stem.substr(0,3)==L"LPT") && iswdigit(stem.back())))s=L"_"+s;
    return s;
}
wstring titledName(const wstring& title,const wstring& fallback){
    if(title.empty())return fallback;
    auto dot=fallback.find_last_of(L'.');
    if(dot==wstring::npos)return title;
    auto ext=fallback.substr(dot);
    if(title.size()>ext.size() && !_wcsicmp(title.c_str()+title.size()-ext.size(),ext.c_str()))return title;
    return title+ext;
}
wstring units(double n) {
    const wchar_t* names[]={L"B",L"KiB",L"MiB",L"GiB",L"TiB"};
    int i=0; while(n>=1024 && i<4){n/=1024; ++i;}
    std::wostringstream out; out<<std::fixed<<std::setprecision(i?1:0)<<n<<L" "<<names[i]; return out.str();
}
const wchar_t* stateName(State s) {
    switch(s) {
    case State::queued:return L"Queued"; case State::downloading:return L"Downloading";
    case State::pausing:return L"Pausing"; case State::paused:return L"Paused";
    case State::complete:return L"Complete"; default:return L"Failed";
    }
}
void initHistory() {
    wchar_t folder[MAX_PATH];
    DWORD custom=GetEnvironmentVariableW(L"DOWNLOAD_MANAGER_LIBRARY_DIR",folder,MAX_PATH);
    if(custom && custom<MAX_PATH){history=wstring(folder)+L"\\library.dat";return;}
    if (FAILED(SHGetFolderPathW(nullptr,CSIDL_LOCAL_APPDATA,nullptr,0,folder))) return;
    wstring dir=wstring(folder)+L"\\DownloadManager";
    if (CreateDirectoryW(dir.c_str(),nullptr) || GetLastError()==ERROR_ALREADY_EXISTS)
        history=dir+L"\\library.dat";
}
bool writeText(FILE* f,const wstring& s) {
    DWORD n=s.size();
    return fwrite(&n,sizeof(n),1,f)==1 && fwrite(s.data(),sizeof(wchar_t),n,f)==n;
}
bool readText(FILE* f,wstring& s) {
    DWORD n; if(fread(&n,sizeof(n),1,f)!=1 || n>65536) return false;
    s.resize(n); return !n || fread(&s[0],sizeof(wchar_t),n,f)==n;
}
void save() {
    wstring tmp=history+L".tmp";
    FILE* f=history.empty()?nullptr:_wfopen(tmp.c_str(),L"wb");
    bool ok=f!=nullptr;
    if(f) {
        for(auto& j:jobs) {
            int complete=(j->resolution?4:2)+int(j->state==State::complete)+(j->stream?8:0)+(j->referrer.empty()?0:16)
                +(j->priority==0?32:j->priority==2?64:0);
            ok=ok && writeText(f,j->url) && writeText(f,j->path)
                && fwrite(&complete,sizeof(complete),1,f)==1 && writeText(f,j->description);
            if(!j->referrer.empty())ok=ok && writeText(f,j->referrer);
            if(j->resolution)ok=ok && fwrite(&j->resolution,sizeof(DWORD),1,f)==1;
        }
        if(ok)ok=fflush(f)==0 && _commit(_fileno(f))==0;
        ok=fclose(f)==0 && ok;
    }
    if(!ok || !MoveFileExW(tmp.c_str(),history.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        SetWindowTextW(detail,L"Could not save download history.");
}
long long fileSize(const wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if(!GetFileAttributesExW(path.c_str(),GetFileExInfoStandard,&a))return 0;
    return (static_cast<long long>(a.nFileSizeHigh)<<32)+a.nFileSizeLow;
}
void load() {
    FILE* f=_wfopen(history.c_str(),L"rb"); if(!f)return;
    while(true) {
        std::unique_ptr<Job> j(new Job); int complete;
        if(!readText(f,j->url)||!readText(f,j->path)||fread(&complete,sizeof(complete),1,f)!=1)break;
        j->priority=(complete&64)?2:(complete&32)?0:1;
        bool hasReferrer=(complete&16)!=0;
        j->stream=(complete&8)!=0;
        complete &= 7;
        if(complete>=2 && !readText(f,j->description))break;
        if(hasReferrer && !readText(f,j->referrer))break;
        if(complete>=4 && fread(&j->resolution,sizeof(DWORD),1,f)!=1)break;
        complete &= 1;
        j->legacyMedia=!complete && GetFileAttributesW((j->path+L".part").c_str())!=INVALID_FILE_ATTRIBUTES;
        // Restoring history never authorizes a transfer, even after a crash.
        j->state=complete?State::complete:State::paused;
        j->received=fileSize(complete?j->path:j->path+L".part");
        if(!complete && !j->legacyMedia)j->received=fileSize(j->path+L".dm-transfer\\media.mp4.part");
        if(complete) j->total=j->received;
        jobs.push_back(std::move(j));
    }
    fclose(f);
}
// Keep the history and queue in their original order while filtering the view.
int indexOf(Job*);
std::vector<Job*> visibleJobs;
int currentTab=allTab;
wstring query;
bool rebuilding=false,newestFirst=false;
int selected(){
    int item=ListView_GetNextItem(list,-1,LVNI_SELECTED);
    return item>=0 && size_t(item)<visibleJobs.size()?indexOf(visibleJobs[item]):-1;
}
int tabFor(State state){
    switch(state){
    case State::queued:return queuedTab;
    case State::paused:return pausedTab;
    case State::complete:return completeTab;
    case State::failed:return failedTab;
    default:return activeTab;
    }
}
wstring lowerCase(wstring s){
    if(!s.empty())CharLowerBuffW(&s[0],s.size());
    return s;
}
bool matches(const Job& j){
    return (currentTab==allTab || currentTab==tabFor(j.state)) &&
        (query.empty() || lowerCase(nameOf(j.path)+L"\n"+j.description).find(query)!=wstring::npos);
}
void detachRow(Job& j){
    int pos=j.viewIndex;
    if(pos<0)return;
    j.viewIndex=-1;
    visibleJobs.erase(visibleJobs.begin()+pos);
    for(size_t n=pos;n<visibleJobs.size();++n)visibleJobs[n]->viewIndex=n;
    ListView_DeleteItem(list,pos);
}
void actions() {
    if(rebuilding)return;
    if(visibleJobs.empty()){
        SetWindowTextW(emptyList,jobs.empty()?L"Use Add URL or press Ctrl+N to start a download.":L"No downloads match these filters.");
        ShowWindow(emptyList,SW_SHOW);
    }else ShowWindow(emptyList,SW_HIDE);
    int i=selected();
    Job* j=i>=0?jobs[i].get():nullptr;
    auto enable=[](int id,bool enabled){EnableWindow(GetDlgItem(window,id),enabled);};
    enable(pauseId,j && (j->state==State::downloading || j->state==State::queued));
    enable(resumeId,j && (j->state==State::paused || j->state==State::failed));
    enable(folderId,j!=nullptr);enable(detailsId,j!=nullptr);
    enable(removeId,j && !j->cancelling);
    enable(redownloadId,j && !j->cancelling && !j->url.empty());
    enable(priorityId,j && !j->cancelling && j->state!=State::complete);
    SetWindowTextW(detail,j?(j->error.empty()?j->path:j->error).c_str():L"");
    int counts[failedTab-allTab+1]={};
    counts[0]=jobs.size();
    bool canPause=false;
    for(auto& item:jobs){
        ++counts[tabFor(item->state)-allTab];
        if(item->state==State::downloading || item->state==State::queued)canPause=true;
    }
    enable(pauseAllId,canPause);enable(resumeAllId,counts[pausedTab-allTab]>0);
    enable(clearDoneId,counts[completeTab-allTab]>0);
    const wchar_t* names[]={L"All",L"Active",L"Queued",L"Paused",L"Complete",L"Failed"};
    for(int k=0;k<=failedTab-allTab;++k){
        std::wostringstream caption;caption<<names[k]<<L"  "<<counts[k];
        HWND tab=GetDlgItem(window,allTab+k);
        if(value(tab)!=caption.str())SetWindowTextW(tab,caption.str().c_str());
    }
    std::wostringstream line;line<<visibleJobs.size()<<L" of "<<jobs.size()<<L" shown   \u00b7   "<<runningCount()<<L" active";
    SetWindowTextW(summary,line.str().c_str());
}
int percentOf(const Job& j){
    if(j.state==State::complete)return 100;
    if(j.total<=0)return 0;
    return std::min(99,int(100.0*j.received/j.total));
}
wstring totalText(const Job& j){
    if(j.total<=0)return L"\u2014";
    return (j.estimated?L"\u2248 ":L"")+units(j.total);
}
wstring timeLeft(const Job& j){
    if(j.state!=State::downloading || j.finishing || j.speed<1 || j.total<=j.received)return L"\u2014";
    auto t=(long long)std::ceil((j.total-j.received)/j.speed);
    std::wostringstream out;
    if(j.estimated)out<<L"\u2248 ";
    if(t>=3600)out<<t/3600<<L"h "<<t/60%60<<L"m";
    else if(t>=60)out<<t/60<<L"m "<<t%60<<L"s";
    else out<<t<<L"s";
    return out.str();
}
void row(int index) {
    Job& j=*jobs[index];
    if(!matches(j)){detachRow(j);return;}
    int i=j.viewIndex;
    std::wostringstream percent; if(j.total>0)percent<<percentOf(j)<<L"%";
    wstring pct=j.state==State::complete?L"100%":j.total>0?percent.str():L"\u2014";
    wstring cells[]={nameOf(j.path),j.finishing?L"Finalizing":stateName(j.state),pct,units(j.received),
        totalText(j),j.state==State::downloading && !j.finishing?units(j.speed)+L"/s":L"\u2014",priorities[j.priority],timeLeft(j),j.description};
    if(i<0){
        // Rebuilds already iterate in display order. A later state change
        // can also bring an older transfer back into the current filter.
        i=visibleJobs.size();
        if(!rebuilding && (newestFirst || size_t(index)+1!=jobs.size())){
            auto pos=std::lower_bound(visibleJobs.begin(),visibleJobs.end(),index,[](Job* a,int b){
                return newestFirst?indexOf(a)>b:indexOf(a)<b;
            });
            i=pos-visibleJobs.begin();
        }
        visibleJobs.insert(visibleJobs.begin()+i,&j);
        for(size_t n=i;n<visibleJobs.size();++n)visibleJobs[n]->viewIndex=n;
        LVITEMW item{};item.mask=LVIF_TEXT;item.iItem=i;item.pszText=&cells[0][0];ListView_InsertItem(list,&item);
    }
    for(int c=0;c<int(sizeof(cells)/sizeof(*cells));++c){
        wchar_t previous[MAX_PATH+1]={};
        ListView_GetItemText(list,i,c,previous,MAX_PATH+1);
        if(cells[c]!=previous)ListView_SetItemText(list,i,c,const_cast<wchar_t*>(cells[c].c_str()));
    }
}
int indexOf(Job* j) {
    for(size_t i=0;i<jobs.size();++i)if(jobs[i].get()==j)return i;
    return -1;
}
void selectRow(const Job& j){
    if(j.viewIndex<0)return;
    ListView_SetItemState(list,j.viewIndex,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
    ListView_EnsureVisible(list,j.viewIndex,FALSE);
}
void refreshView(int tab){
    int before=selected();
    currentTab=tab;
    query=lowerCase(value(searchBox));
    rebuilding=true;
    SendMessageW(list,WM_SETREDRAW,FALSE,0);
    for(auto* j:visibleJobs)j->viewIndex=-1;
    visibleJobs.clear();ListView_DeleteAllItems(list);
    for(size_t i=0;i<jobs.size();++i)row(newestFirst?jobs.size()-1-i:i);
    if(before>=0)selectRow(*jobs[before]);
    SendMessageW(list,WM_SETREDRAW,TRUE,0);
    InvalidateRect(list,nullptr,TRUE);
    for(int id=allTab;id<=failedTab;++id)InvalidateRect(GetDlgItem(window,id),nullptr,FALSE);
    rebuilding=false;actions();
}
void updateConnection(Job& job,int id,long long bytes,const wchar_t* state,long long assigned){
    ConnectionUpdate event{id,bytes,state,assigned};
    SendMessageW(window,connectionMsg,(WPARAM)&job,(LPARAM)&event);
}
bool reportMetrics(Job& job,long long bytes,long long total,long long network,bool estimated,bool finishing) {
    DWORD now=GetTickCount();
    if(job.firstReport || now-job.lastReport>=180 || finishing) {
        Progress p{bytes,total,network,estimated,finishing}; SendMessageW(window,progressMsg,(WPARAM)&job,(LPARAM)&p);
        job.firstReport=false; job.lastReport=now;
    }
    return !job.stop.load();
}
bool report(Job& job,long long bytes,long long total){
    return reportMetrics(job,bytes,total,bytes,false,false);
}
bool youtubeWatch(const wstring& url) {
    const wstring prefix=L"https://www.youtube.com/watch?v=";
    return url.size()==prefix.size()+11 && url.compare(0,prefix.size(),prefix)==0 &&
        url.find_first_not_of(L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-",prefix.size())==wstring::npos;
}
wstring instagramId(const wstring& url){
    const wstring host=L"https://www.instagram.com/";
    if(url.compare(0,host.size(),host)!=0 || url.back()!=L'/' || url.size()>200)return L"";
    auto path=url.substr(host.size(),url.size()-host.size()-1);
    if(path.compare(0,8,L"stories/")==0){
        auto slash=path.find(L'/',8);
        if(slash==wstring::npos || slash==8 || path.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.",8)!=slash)return L"";
        auto id=path.substr(slash+1);
        return id.find_first_not_of(L"0123456789")==wstring::npos?id:L"";
    }
    if(path.compare(0,5,L"reel/") && path.compare(0,2,L"p/"))return L"";
    auto id=path.substr(path.find(L'/')+1);
    return id.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")==wstring::npos?id:L"";
}
bool validStreamUrl(const wstring& url){
    size_t start=url.compare(0,8,L"https://")==0?8:url.compare(0,7,L"http://")==0?7:0;
    if(!start || url.size()<=start || url.size()>12000 || url.find_first_of(L"\"\\")!=wstring::npos ||
       std::any_of(url.begin(),url.end(),[](wchar_t c){return c<=32;}))return false;
    auto host=url.substr(start,url.find_first_of(L"/?#",start)-start);
    return !host.empty() && host.find(L'@')==wstring::npos;
}
bool mediaJob(const Job& j){
    return j.stream || youtubeWatch(j.url) || !instagramId(j.url).empty();
}
wstring programDirectory(){
    wchar_t module[MAX_PATH];
    if(!GetModuleFileNameW(nullptr,module,MAX_PATH))throw std::runtime_error("Cannot locate downloader.");
    wstring path(module);return path.substr(0,path.find_last_of(L'\\')+1);
}
wstring mediaExecutable(){
    wstring dir=programDirectory()+L"AppFiles\\",fast=dir+L"media-runtime\\yt-dlp.exe";
    return GetFileAttributesW(fast.c_str())!=INVALID_FILE_ATTRIBUTES?fast:dir+L"yt-dlp.exe";
}
bool validReferrer(const wstring& ref){
    if(ref.empty())return true;
    if(!validStreamUrl(ref) || ref.size()>512 || ref.back()!=L'/')return false;
    auto host=ref.find(L"://")+3;
    return ref.find_first_of(L"/?#",host)==ref.size()-1;
}
wstring streamHeaders(const wstring& ref){
    if(ref.empty() || !validReferrer(ref))return L"";
    return L" --referer \""+ref+L"\" --add-headers \"Origin:"+ref.substr(0,ref.size()-1)+L"\"";
}
// Keep inheritable pipes and preview files private to their own child.
// Release the launch lock before waiting, reporting progress or downloading.
struct LaunchSection {
    CRITICAL_SECTION cs;
    LaunchSection(){InitializeCriticalSection(&cs);}
    ~LaunchSection(){DeleteCriticalSection(&cs);}
} launchSection;
struct LaunchGuard {
    bool held=true;
    LaunchGuard(){EnterCriticalSection(&launchSection.cs);}
    LaunchGuard(const LaunchGuard&)=delete;
    void release(){if(held){held=false;LeaveCriticalSection(&launchSection.cs);}}
    ~LaunchGuard(){release();}
};
std::shared_ptr<PreparedVideo> prepareVideo(const wstring& url,const wstring& ref=L""){
    auto prepared=std::make_shared<PreparedVideo>();
    wchar_t folder[MAX_PATH],path[MAX_PATH];
    if(!GetTempPathW(MAX_PATH,folder)||!GetTempFileNameW(folder,L"dmi",0,path))return nullptr;
    prepared->path=path;
    LaunchGuard launch;
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES),nullptr,TRUE};
    HANDLE output=CreateFileW(path,GENERIC_WRITE,FILE_SHARE_READ,&inherit,TRUNCATE_EXISTING,FILE_ATTRIBUTE_TEMPORARY,nullptr);
    if(output==INVALID_HANDLE_VALUE)return nullptr;
    HANDLE nul=CreateFileW(L"NUL",GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,&inherit,OPEN_EXISTING,0,nullptr);
    prepared->group=CreateJobObjectW(nullptr,nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    STARTUPINFOW si{};si.cb=sizeof(si);si.dwFlags=STARTF_USESTDHANDLES;si.hStdOutput=output;si.hStdError=nul;si.hStdInput=nul;
    PROCESS_INFORMATION pi{};
    wstring exe=mediaExecutable(),command=L"\""+exe+L"\" --ignore-config --no-playlist --playlist-items 1 --no-plugin-dirs "
        L"--js-runtimes node --dump-single-json"+streamHeaders(ref)+L" -- \""+url+L"\"";
    bool launched=nul!=INVALID_HANDLE_VALUE && prepared->group &&
        SetInformationJobObject(prepared->group,JobObjectExtendedLimitInformation,&limits,sizeof(limits)) &&
        CreateProcessW(exe.c_str(),&command[0],nullptr,nullptr,TRUE,CREATE_NO_WINDOW|CREATE_SUSPENDED,nullptr,nullptr,&si,&pi);
    CloseHandle(output);if(nul!=INVALID_HANDLE_VALUE)CloseHandle(nul);
    launch.release();
    if(!launched)return nullptr;
    prepared->process=pi.hProcess;
    bool started=AssignProcessToJobObject(prepared->group,pi.hProcess) && ResumeThread(pi.hThread)!=DWORD(-1);
    CloseHandle(pi.hThread);
    if(!started){TerminateProcess(pi.hProcess,1);return nullptr;}
    return prepared;
}
// Keep yt-dlp streams, fragments and merge output separate from user files.
wstring stageDir(const Job& j){return j.path+L".dm-transfer";}
bool stageOwned(const Job& j){
    wstring dir=stageDir(j);
    DWORD attrs=GetFileAttributesW(dir.c_str());
    if(attrs==INVALID_FILE_ATTRIBUTES || (attrs&FILE_ATTRIBUTE_REPARSE_POINT))return false;
    FILE* f=_wfopen((dir+L"\\owner").c_str(),L"rb");
    if(!f)return false;
    wstring url;bool ok=readText(f,url) && url==j.url;fclose(f);return ok;
}
bool clearStage(const Job& j){
    wstring dir=stageDir(j);
    if(GetFileAttributesW(dir.c_str())==INVALID_FILE_ATTRIBUTES){
        DWORD err=GetLastError();return err==ERROR_FILE_NOT_FOUND || err==ERROR_PATH_NOT_FOUND;
    }
    if(!stageOwned(j))return false;
    WIN32_FIND_DATAW data{};
    HANDLE search=FindFirstFileW((dir+L"\\media.*").c_str(),&data);
    if(search!=INVALID_HANDLE_VALUE){
        bool ok=true;
        do{
            if((data.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) ||
                !DeleteFileW((dir+L"\\"+data.cFileName).c_str()))ok=false;
        }while(FindNextFileW(search,&data));
        DWORD err=GetLastError();FindClose(search);
        if(!ok || err!=ERROR_NO_MORE_FILES)return false;
    }else if(GetLastError()!=ERROR_FILE_NOT_FOUND)return false;
    return DeleteFileW((dir+L"\\owner").c_str()) && RemoveDirectoryW(dir.c_str());
}
wstring mediaOutput(const Job& j){
    if(j.legacyMedia)return j.path;
    wstring dir=stageDir(j);
    if(CreateDirectoryW(dir.c_str(),nullptr)){
        FILE* f=_wfopen((dir+L"\\owner").c_str(),L"wb");
        bool ok=f && writeText(f,j.url);
        if(f && fclose(f))ok=false;
        if(!ok)throw std::runtime_error("Cannot save media transfer state.");
    }else if(!stageOwned(j))throw std::runtime_error("Choose a different destination for this video.");
    return dir+L"\\media.mp4";
}
wstring qualityText(DWORD size){
    if(!size)return L"";
    std::wostringstream text;
    unsigned w=LOWORD(size),h=HIWORD(size);
    text<<(w?std::min(w,h):h)<<L"p";
    if(w)text<<L" ("<<w<<L" x "<<h<<L")";
    return text.str();
}
// Probe the actual video stream, independently of yt-dlp's selected-format metadata.
DWORD videoDimensions(const wstring& path){
    wchar_t exe[MAX_PATH]={};
    wchar_t paths[32768]={};
    DWORD n=GetEnvironmentVariableW(L"PATH",paths,32768);
    if(!n || n>=32768)return 0;
    n=SearchPathW(paths,L"ffprobe.exe",nullptr,MAX_PATH,exe,nullptr);
    if(!n || n>=MAX_PATH)return 0;
    wstring cmd=L"\""+wstring(exe)+L"\" -v error -select_streams V:0 -show_entries stream=width,height -of csv=p=0:s=x -i \""+path+L"\"";
    LaunchGuard launch;
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    HANDLE reader=nullptr,writer=nullptr;
    if(!CreatePipe(&reader,&writer,&sa,0))return 0;
    HANDLE nul=CreateFileW(L"NUL",GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,&sa,OPEN_EXISTING,0,nullptr);
    STARTUPINFOW si{};si.cb=sizeof(si);si.dwFlags=STARTF_USESTDHANDLES;
    si.hStdInput=nul;si.hStdError=nul;si.hStdOutput=writer;
    PROCESS_INFORMATION pi{};
    bool started=nul!=INVALID_HANDLE_VALUE && SetHandleInformation(reader,HANDLE_FLAG_INHERIT,0) &&
        CreateProcessW(exe,&cmd[0],nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi);
    CloseHandle(writer);
    if(nul!=INVALID_HANDLE_VALUE)CloseHandle(nul);
    if(!started){CloseHandle(reader);return 0;}
    launch.release();
    CloseHandle(pi.hThread);
    DWORD code=1;
    if(WaitForSingleObject(pi.hProcess,15000)==WAIT_OBJECT_0)GetExitCodeProcess(pi.hProcess,&code);
    else TerminateProcess(pi.hProcess,1);
    CloseHandle(pi.hProcess);
    char buf[128]={};DWORD count=0,available=0;
    if(!code && PeekNamedPipe(reader,nullptr,0,nullptr,&available,nullptr) && available)
        ReadFile(reader,buf,sizeof(buf)-1,&count,nullptr);
    CloseHandle(reader);
    unsigned w=0,h=0;
    if(!count || sscanf(buf,"%ux%u",&w,&h)!=2 || !w || !h || w>32768 || h>32768)return 0;
    return MAKELONG(w,h);
}
wstring mediaSelector(DWORD size){
    unsigned width=LOWORD(size),height=HIWORD(size);
    auto formats=[](const wstring& filter){
        return L"bv*[ext=mp4]"+filter+L"+ba[ext=m4a]/b[ext=mp4]"+filter+
               L"/bv[ext=webm]"+filter+L"+ba[ext=m4a]/bv"+filter+L"+ba";
    };
    if(!size)return formats(L"");
    std::wostringstream horizontal,vertical;
    if(width)horizontal<<L"[width="<<width<<L"]";
    horizontal<<L"[height="<<height<<L"]";
    if(width)return formats(horizontal.str());
    horizontal<<L"[width>="<<height<<L"]";
    vertical<<L"[width="<<height<<L"][height>"<<height<<L"]";
    return formats(horizontal.str())+L"/"+formats(vertical.str());
}
// yt-dlp workers read a single shared rate for this process. No files,
// polling requests or restarts are needed when the user changes priority.
struct MediaRate {
    HANDLE mapping=nullptr;
    LONG* view=nullptr;
    void open(DWORD pid){
        std::wostringstream name;name<<L"Local\\DownloadManagerRate_"<<pid;
        SetLastError(ERROR_SUCCESS);
        mapping=CreateFileMappingW(INVALID_HANDLE_VALUE,nullptr,PAGE_READWRITE,0,sizeof(LONG),name.str().c_str());
        if(mapping && GetLastError()!=ERROR_ALREADY_EXISTS)
            view=static_cast<LONG*>(MapViewOfFile(mapping,FILE_MAP_WRITE,0,0,sizeof(LONG)));
    }
    void publish(LONG value){if(view)InterlockedExchange(view,value);}
    ~MediaRate(){if(view)UnmapViewOfFile(view);if(mapping)CloseHandle(mapping);}
};
DownloadResult downloadMedia(Job& job) {
    if(!validStreamUrl(job.url))throw std::runtime_error("Invalid media URL.");
    wstring exe=mediaExecutable();
    auto prepared=std::move(job.preparation);
    wstring source=L" -- \""+job.url+L"\"";
    bool usingPrepared=false;
    // An explicitly selected quality must not reuse an Auto selection from a preview.
    if(job.resolution)prepared.reset();
    if(prepared && GetTickCount()-prepared->created<120000){
        while(WaitForSingleObject(prepared->process,75)==WAIT_TIMEOUT){
            if(!report(job,0,-1))return DownloadResult::paused;
        }
        DWORD status=1;
        if(GetExitCodeProcess(prepared->process,&status) && status==0){
            usingPrepared=true;
            source=L" --load-info-json \""+prepared->path+L"\"";
        }
    }
    if(GetFileAttributesW(job.path.c_str())!=INVALID_FILE_ATTRIBUTES)
        throw std::runtime_error("Destination already exists.");
    if(job.path.find(L'"')!=wstring::npos)throw std::runtime_error("Invalid output path.");
    wstring output;
    wstring target=mediaOutput(job);
    for(wchar_t c:target){output+=c;if(c==L'%')output+=c;}
    wstring selector=mediaSelector(job.resolution);
    if(job.stream){
        // Keep the input container until ffmpeg remuxes it to media.mp4.
        output.replace(output.size()-3,3,L"%(ext)s");
        std::wostringstream filter;
        if(job.resolution)filter<<L"[width="<<LOWORD(job.resolution)<<L"][height="<<HIWORD(job.resolution)<<L"]";
        selector+=L"/b"+filter.str()+L"/bv"+filter.str();
    }
    wstring plugins=programDirectory()+L"AppFiles\\transfer_plugins";
    wstring command=L"\""+exe+L"\" --ignore-config --no-playlist --playlist-items 1 --no-overwrites --continue --js-runtimes node "
        L"--no-plugin-dirs --plugin-dirs \""+plugins+L"\" --use-postprocessor TransferDetails:when=before_dl --no-progress "
        L"--concurrent-fragments 8 --buffer-size 128K --hls-prefer-native "+
        streamHeaders(job.referrer)+L" -f \""+selector+L"\" --merge-output-format mp4 "+(job.stream?L"--remux-video mp4 ":L"")+L"-o \""+output+L"\""+source;
    struct PipeHandle {
        HANDLE h=nullptr;
        ~PipeHandle(){if(h && h!=INVALID_HANDLE_VALUE)CloseHandle(h);}
    };
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES),nullptr,TRUE};
    LaunchGuard launch;
    PipeHandle reader,writer,input;
    input.h=CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&inherit,OPEN_EXISTING,0,nullptr);
    if(input.h==INVALID_HANDLE_VALUE || !CreatePipe(&reader.h,&writer.h,&inherit,262144) ||
       !SetHandleInformation(reader.h,HANDLE_FLAG_INHERIT,0))
        throw std::runtime_error("Cannot open media progress channel.");
    HANDLE group=CreateJobObjectW(nullptr,nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if(!group || !SetInformationJobObject(group,JobObjectExtendedLimitInformation,&limits,sizeof(limits))){
        if(group)CloseHandle(group);
        throw std::runtime_error("Cannot initialize media download.");
    }
    STARTUPINFOW startup{};startup.cb=sizeof(startup);PROCESS_INFORMATION process{};
    startup.dwFlags=STARTF_USESTDHANDLES;startup.hStdOutput=writer.h;startup.hStdError=writer.h;startup.hStdInput=input.h;
    if(!CreateProcessW(exe.c_str(),&command[0],nullptr,nullptr,TRUE,CREATE_NO_WINDOW|CREATE_SUSPENDED,nullptr,nullptr,&startup,&process)){
        CloseHandle(group);throw std::runtime_error("Cannot launch the video downloader in AppFiles.");
    }
    CloseHandle(writer.h);writer.h=nullptr;
    CloseHandle(input.h);input.h=nullptr;
    launch.release();
    MediaRate mediaRate;
    mediaRate.open(process.dwProcessId);
    bool started=AssignProcessToJobObject(group,process.hProcess) && ResumeThread(process.hThread)!=DWORD(-1);
    CloseHandle(process.hThread);
    if(!started)TerminateProcess(process.hProcess,1);
    std::string pending,reason;
    long long bytes=0,total=-1,network=0;
    std::map<int,long long> counters;
    bool paused=false,estimated=false,finishing=false;
    for(;;){
        mediaRate.publish(job.rate.load());
        bool exited=WaitForSingleObject(process.hProcess,75)!=WAIT_TIMEOUT;
        DWORD available=0;
        while(PeekNamedPipe(reader.h,nullptr,0,nullptr,&available,nullptr) && available){
            char buffer[4096]; DWORD count=0;
            if(!ReadFile(reader.h,buffer,std::min<DWORD>(sizeof(buffer),available),&count,nullptr)||!count)break;
            pending.append(buffer,count);
            size_t end;
            while((end=pending.find('\n'))!=std::string::npos){
                std::string raw=pending.substr(0,end);pending.erase(0,end+1);
                // Keep just the reason, never echo signed links or headers.
                if(job.stream && raw.find("ERROR:")!=std::string::npos){
                    if(raw.find("403")!=std::string::npos || raw.find("401")!=std::string::npos)
                        reason="Access denied by the video server. Reopen the video and select a fresh source.";
                    else if(raw.find("404")!=std::string::npos || raw.find("410")!=std::string::npos)
                        reason="Video link expired or missing. Refresh the player and start a new download.";
                    else if(raw.find("429")!=std::string::npos)
                        reason="Server rate limit reached. Try again later.";
                    else if(raw.find("Unsupported URL")!=std::string::npos)
                        reason="Player page unsupported. Select a playlist from the video menu.";
                    else if(raw.find("DRM")!=std::string::npos)
                        reason="This video is DRM protected.";
                    else if(raw.find("ffmpeg")!=std::string::npos || raw.find("Postprocessing")!=std::string::npos)
                        reason="Video conversion failed. Check FFmpeg and disk space.";
                    else if(raw.find("timed out")!=std::string::npos)
                        reason="The video server timed out. Retry the download.";
                }
                std::istringstream line(raw);
                std::string marker;long long received,length;
                line>>marker;
                if(marker=="DMCONN"){
                    int id;std::string state;
                    if(line>>id>>received>>state && id>0 && received>=0){
                        // Connection reports are cumulative, including the final one.
                        auto& counted=counters[id];
                        if(received>counted){network+=received-counted;counted=received;}
                        wstring label(state.begin(),state.end());
                        long long assigned=-1;line>>assigned;
                        if(assigned<0 && state=="Finished")assigned=received;
                        updateConnection(job,id,received,label.c_str(),assigned);
                    }
                }
                int estimate,finished;
                if(marker=="DMSTAT" && line>>received>>length>>estimate>>finished && received>=0){
                    bytes=received;total=length>=bytes?length:-1;
                    estimated=estimate!=0 && total>0;finishing=finished!=0;
                }
            }
            if(pending.size()>65536)pending.clear();
        }
        if(exited)break;
        if(!reportMetrics(job,bytes,total,network,estimated,finishing)){
            paused=true;TerminateJobObject(group,1);WaitForSingleObject(process.hProcess,INFINITE);break;
        }
    }
    DWORD code=1;GetExitCodeProcess(process.hProcess,&code);
    CloseHandle(process.hProcess);CloseHandle(group);
    if(paused)return DownloadResult::paused;
    // A prepared stream can expire or be unavailable. Retry the regular lookup
    // only before media is written, so a partial file stays with its format.
    if(code && usingPrepared && !bytes && !fileSize(target+L".part") &&
       GetFileAttributesW(job.path.c_str())==INVALID_FILE_ATTRIBUTES){
        if(!report(job,0,-1))return DownloadResult::paused;
        return downloadMedia(job);
    }
    if(code && !reason.empty())throw std::runtime_error(reason);
    if(code && job.resolution)
        throw std::runtime_error("Could not download the selected quality. Check the link or choose another resolution.");
    if(job.stream && (code || !fileSize(target)))
        throw std::runtime_error("No downloadable video found. The stream may be protected, expired or require login.");
    if(code || !fileSize(target) || GetFileAttributesW(target.c_str())==INVALID_FILE_ATTRIBUTES)
        throw std::runtime_error(instagramId(job.url).empty()
            ? "YouTube download failed. Check the connection and public video availability."
            : "Instagram media unavailable. The link may have expired or require sign-in.");
    bytes=fileSize(target);
    if(!reportMetrics(job,bytes,bytes,network,false,true))return DownloadResult::paused;
    if(job.resolution){
        DWORD actual=videoDimensions(target);
        if(!actual)throw std::runtime_error("Cannot verify the video. Check ffprobe and retry.");
        if(LOWORD(job.resolution)?actual!=job.resolution:
           std::min(LOWORD(actual),HIWORD(actual))!=HIWORD(job.resolution)){
            std::ostringstream error;
            error<<"Wrong resolution ("<<LOWORD(actual)<<" x "<<HIWORD(actual)<<"). Cancel and select another quality.";
            throw std::runtime_error(error.str());
        }
    }
    if(!job.legacyMedia){
        if(job.stop.load())return DownloadResult::paused;
        if(!MoveFileW(target.c_str(),job.path.c_str()))throw std::runtime_error("Could not save video to destination.");
        clearStage(job);
    }
    return DownloadResult::complete;
}
unsigned __stdcall worker(void* ptr) {
    Job& j=*static_cast<Job*>(ptr);
    Result result;
    try {
        auto progress=[&j](long long bytes,long long total){return report(j,bytes,total);};
        auto connection=[&j](int id,long long bytes,const wchar_t* state,long long assigned){
            updateConnection(j,id,bytes,state,assigned);
        };
        auto outcome=mediaJob(j)?downloadMedia(j):run(j.url,j.path,progress,connection,[&j](DWORD n){j.pace(n);});
        result.state=outcome==DownloadResult::complete?State::complete:State::paused;
    }
    catch(const std::exception& e) { std::string s=e.what();result.state=State::failed;result.error.assign(s.begin(),s.end()); }
    SendMessageW(window,doneMsg,(WPARAM)&j,(LPARAM)&result); return 0;
}
void pump() {
    if(closing)return;
    size_t busy=runningCount();
    while(busy<maxDownloads){
        Job* j=nullptr;
        for(auto& candidate:jobs)if(candidate->state==State::queued &&
            (!j || candidate->priority>j->priority))j=candidate.get();
        if(!j)break;
        j->attemptBase=j->connections.size();j->state=State::downloading;
        j->sampled=0;j->samples.clear();j->speed=0;
        j->estimated=false;j->finishing=false;
        j->error.clear();j->firstReport=true;j->stop.store(false);
        j->rate.store(0);j->lastData=0;j->tick=0;j->debt=0;
        uintptr_t h=_beginthreadex(nullptr,0,worker,j,0,nullptr);
        if(h){CloseHandle((HANDLE)h);++busy;}
        else{j->state=State::failed;j->error=L"Could not start download.";}
        row(indexOf(j));
    }
    actions();
}
void enqueue(wstring u, wstring p, bool later=false, const wstring& description=L"", std::shared_ptr<PreparedVideo> preparation=nullptr,DWORD resolution=0,bool stream=false,const wstring& ref=L"",int priority=1) {

    if(u.find(L"https://")!=0 && u.find(L"http://")!=0){SetWindowTextW(detail,L"Enter an HTTP or HTTPS download URL.");SetFocus(list);return;}
    if(p.empty()){SetWindowTextW(detail,L"Choose a file using Browse.");SetFocus(list);return;}
    wchar_t full[MAX_PATH]; DWORD n=GetFullPathNameW(p.c_str(),MAX_PATH,full,nullptr);
    if(!n||n>=MAX_PATH){SetWindowTextW(detail,L"Choose a shorter output path.");return;}
    if((stream||youtubeWatch(u)||!instagramId(u).empty()) && GetFileAttributesW((wstring(full)+L".part").c_str())!=INVALID_FILE_ATTRIBUTES){
        SetWindowTextW(detail,L"Partial file exists. Choose a new name.");return;
    }
    for(auto& j:jobs)if(!_wcsicmp(j->path.c_str(),full)){SetWindowTextW(detail,L"This destination is already in the list. Select its row to resume.");return;}
    std::unique_ptr<Job> j(new Job);j->priority=priority;j->referrer=ref;j->stream=stream;j->resolution=resolution;j->url=u;j->path=full;j->description=description;j->preparation=std::move(preparation);if(later)j->state=State::paused;jobs.push_back(std::move(j));
    row(jobs.size()-1);selectRow(*jobs.back());
    save();pump();
}
HWND ctl(const wchar_t* cls,const wchar_t* text,DWORD style,int id=0){
    HWND h=CreateWindowW(cls,text,WS_CHILD|WS_VISIBLE|WS_CLIPSIBLINGS|style,0,0,1,1,window,(HMENU)(INT_PTR)id,GetModuleHandleW(nullptr),nullptr);
    SendMessageW(h,WM_SETFONT,(WPARAM)font,TRUE);return h;
}
bool erasePartial(const wstring& path){
    if(DeleteFileW(path.c_str()))return true;
    DWORD e=GetLastError();return e==ERROR_FILE_NOT_FOUND || e==ERROR_PATH_NOT_FOUND;
}
bool clearPartial(const Job& j){
    wstring part=j.path+L".part",meta=part+L".state";
    if(mediaJob(j)){
        if(j.legacyMedia)return erasePartial(part) && erasePartial(part+L".ytdl");
        return clearStage(j);
    }
    if(GetFileAttributesW((part+L".lock").c_str())!=INVALID_FILE_ATTRIBUTES)return false;
    FILE* f=_wfopen(meta.c_str(),L"rb");
    if(!f)return GetFileAttributesW(meta.c_str())==INVALID_FILE_ATTRIBUTES &&
                 GetFileAttributesW(part.c_str())==INVALID_FILE_ATTRIBUTES;
    wstring prefix=j.url+L"\n",record(prefix.size(),0);
    size_t n=fread(&record[0],sizeof(wchar_t),record.size(),f);
    bool owned=!ferror(f) && (record==prefix || (!n && ftell(f)==0 && !fileSize(part)));
    fclose(f);
    return owned && erasePartial(part) && erasePartial(meta);
}
void forget(int i){
    if(jobs[i]->progressWindow)DestroyWindow(jobs[i]->progressWindow);
    detachRow(*jobs[i]);jobs.erase(jobs.begin()+i);actions();save();
}
void cancelTransfer(Job& j){
    int i=indexOf(&j);
    if(i<0 || j.state==State::complete)return;
    if(j.running()){
        j.cancelling=true;j.requestPause();
    }else if(clearPartial(j)){
        forget(i);return;
    }else{
        j.cancelling=false;j.state=State::failed;
        j.error=L"Could not safely remove partial files. Check the folder and try Cancel again.";
    }
    row(i);actions();save();
}
wstring settingsPath();
#include "dashboard.h"
Removal savedRemoval(){
    if(history.empty())return Removal::ask;
    int choice=GetPrivateProfileIntW(L"Dashboard",L"Removal",0,settingsPath().c_str());
    return choice==1?Removal::entry:choice==2?Removal::file:Removal::ask;
}
void saveRemoval(Removal choice){
    const wchar_t* setting=choice==Removal::ask?nullptr:choice==Removal::file?L"2":L"1";
    if(history.empty() || !WritePrivateProfileStringW(L"Dashboard",L"Removal",setting,settingsPath().c_str()))
        MessageBoxW(window,L"Could not save your delete preference.",L"Download Manager",MB_OK|MB_ICONWARNING);
}
struct RemovalPrompt {
    wstring path;
    bool complete;
    bool remember=false;
    Removal choice=Removal::entry;
};
INT_PTR CALLBACK removalProc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    auto prompt=reinterpret_cast<RemovalPrompt*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if(msg==WM_INITDIALOG){
        prompt=reinterpret_cast<RemovalPrompt*>(lp);
        SetWindowLongPtrW(h,GWLP_USERDATA,lp);
        SetDlgItemTextW(h,401,prompt->path.c_str());
        CheckRadioButton(h,402,403,402);
    }else if(msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL)){
        EndDialog(h,IDCANCEL);return TRUE;
    }else if(msg==WM_COMMAND && prompt && LOWORD(wp)==IDOK){
        prompt->choice=IsDlgButtonChecked(h,403)==BST_CHECKED?Removal::file:Removal::entry;
        prompt->remember=IsDlgButtonChecked(h,405)==BST_CHECKED;
        EndDialog(h,IDOK);return TRUE;
    }else if(msg!=WM_COMMAND || !prompt || (LOWORD(wp)!=402 && LOWORD(wp)!=403))return FALSE;
    bool file=IsDlgButtonChecked(h,403)==BST_CHECKED;
    SetDlgItemTextW(h,404,prompt->complete?
        (file?L"Remove the entry and move the file to the Recycle Bin when available.":L"Keep the file on your computer."):
        (file?L"Stop the transfer and delete the entry and downloaded data.":L"Stop the transfer and keep downloaded data on disk."));
    return TRUE;
}
bool removeDownloadedFile(const Job& j){
    if(j.state!=State::complete)return clearPartial(j);
    if(j.path.empty() || j.path.find_first_of(L"*?")!=wstring::npos || j.path.find(L'\0')!=wstring::npos)return false;
    DWORD attrs=GetFileAttributesW(j.path.c_str());
    if(attrs==INVALID_FILE_ATTRIBUTES){
        DWORD error=GetLastError();
        return error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND;
    }
    if(attrs&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))return false;
    wstring path=j.path;path.push_back(L'\0'); // Shell expects a double-null-terminated list.
    SHFILEOPSTRUCTW op{};
    op.hwnd=window;op.wFunc=FO_DELETE;op.pFrom=path.c_str();
    constexpr WORD warnIfPermanent=0x4000; // FOF_WANTNUKEWARNING on older MinGW headers
    op.fFlags=FOF_ALLOWUNDO|FOF_SILENT|FOF_NOCONFIRMATION|FOF_NOERRORUI|warnIfPermanent;
    return SHFileOperationW(&op)==0 && !op.fAnyOperationsAborted;
}
void finishRemoval(Job& job,Removal choice){
    if(job.running())return;
    job.cancelling=true;
    bool removed=choice==Removal::entry || removeDownloadedFile(job);
    job.cancelling=false;
    job.pendingRemoval=Removal::ask;
    int index=indexOf(&job);
    if(index<0)return;
    if(!removed){
        row(index);actions();save();
        if(!closing)MessageBoxW(window,L"The file could not be removed. The entry was kept.",L"Download Manager",MB_OK|MB_ICONWARNING);
        return;
    }
    forget(index);
    if(!closing && IsWindowVisible(window))SetFocus(list);
}
void requestRemoval(Job* job){
    if(job->cancelling || closing)return;
    Removal choice=savedRemoval();
    RemovalPrompt prompt{job->path,job->state==State::complete};
    if(choice==Removal::ask){
        if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(103),window,removalProc,(LPARAM)&prompt)!=IDOK)return;
        choice=prompt.choice;
    }
    // Other jobs may finish or disappear while the modal dialog runs.
    if(closing || indexOf(job)<0 || job->path!=prompt.path || job->cancelling)return;
    if(job->running()){
        job->pendingRemoval=choice;
        job->cancelling=true;job->requestPause();
        row(indexOf(job));actions();
    }else finishRemoval(*job,choice);
    if(prompt.remember)saveRemoval(choice);
}
LRESULT CALLBACK transferProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    auto job=reinterpret_cast<Job*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(msg==WM_CREATE){
        job=static_cast<Job*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,(LONG_PTR)job);
        auto child=[&](const wchar_t* cls,const wchar_t* text,int id,int y,int h,DWORD style){
            HWND control=CreateWindowW(cls,text,WS_CHILD|WS_VISIBLE|style,18,y,420,h,hwnd,(HMENU)(INT_PTR)id,GetModuleHandleW(nullptr),nullptr);
            SendMessageW(control,WM_SETFONT,(WPARAM)font,TRUE);
        };
        wstring heading=job->resolution?qualityText(job->resolution)+L"   ":L"";
        heading+=nameOf(job->path);
        if(!job->description.empty())heading+=L"  -  "+job->description;
        child(L"STATIC",heading.c_str(),1,16,28,SS_ENDELLIPSIS);
        child(PROGRESS_CLASSW,L"",2,52,18,PBS_SMOOTH);
        child(L"STATIC",L"",3,82,64,0);
        child(L"STATIC",job->path.c_str(),4,153,25,SS_PATHELLIPSIS);
        child(L"BUTTON",L"Pause",5,191,32,WS_TABSTOP);
        child(L"BUTTON",L"Minimize",8,191,32,WS_TABSTOP);
        child(L"BUTTON",L"Cancel",9,191,32,WS_TABSTOP);
        MoveWindow(GetDlgItem(hwnd,5),18,191,152,32,TRUE);
        MoveWindow(GetDlgItem(hwnd,8),180,191,124,32,TRUE);
        MoveWindow(GetDlgItem(hwnd,9),314,191,124,32,TRUE);
        child(L"STATIC",L"Active connections: 0",6,240,24,0);
        MoveWindow(GetDlgItem(hwnd,6),18,240,214,24,TRUE);
        child(L"STATIC",L"Priority",10,240,24,0);
        MoveWindow(GetDlgItem(hwnd,10),238,240,66,24,TRUE);
        child(L"COMBOBOX",L"",11,236,130,CBS_DROPDOWNLIST|WS_TABSTOP|WS_VSCROLL);
        MoveWindow(GetDlgItem(hwnd,11),304,236,134,130,TRUE);
        for(auto label:priorities)SendDlgItemMessageW(hwnd,11,CB_ADDSTRING,0,(LPARAM)label);
        SendDlgItemMessageW(hwnd,11,CB_SETCURSEL,job->priority,0);
        child(WC_LISTVIEWW,L"",7,271,130,LVS_REPORT|LVS_SINGLESEL);
        HWND table=GetDlgItem(hwnd,7);
        ListView_SetExtendedListViewStyle(table,LVS_EX_FULLROWSELECT);
        const wchar_t* titles[]={L"ID",L"Received",L"Status",L"Progress"};
        int widths[]={45,110,102,140};
        for(int i=0;i<4;++i){
            LVCOLUMNW column{};column.mask=LVCF_TEXT|LVCF_WIDTH;
            column.pszText=const_cast<wchar_t*>(titles[i]);column.cx=widths[i];
            ListView_InsertColumn(table,i,&column);
        }
        SetTimer(hwnd,1,300,nullptr);
        SendMessageW(hwnd,WM_TIMER,1,0);
        return 0;
    }
    if(!job)return DefWindowProcW(hwnd,msg,wp,lp);
    if(msg==WM_NOTIFY){
        auto* draw=reinterpret_cast<NMLVCUSTOMDRAW*>(lp);
        if(draw->nmcd.hdr.hwndFrom==GetDlgItem(hwnd,7) && draw->nmcd.hdr.code==NM_CUSTOMDRAW){
            switch(draw->nmcd.dwDrawStage){
            case CDDS_PREPAINT:return CDRF_NOTIFYITEMDRAW;
            case CDDS_ITEMPREPAINT:return CDRF_NOTIFYSUBITEMDRAW;
            case CDDS_ITEMPREPAINT|CDDS_SUBITEM:{
                size_t i=draw->nmcd.dwItemSpec;
                if(draw->iSubItem!=3 || i>=job->connections.size())break;
                const auto& c=job->connections[i];
                RECT r{};ListView_GetSubItemRect(draw->nmcd.hdr.hwndFrom,i,3,LVIR_BOUNDS,&r);
                InflateRect(&r,-4,-2);HDC dc=draw->nmcd.hdc;
                SetDCBrushColor(dc,RGB(220,228,235));
                FillRect(dc,&r,(HBRUSH)GetStockObject(DC_BRUSH));
                wstring label=L"Size unknown";
                if(c.assigned>0){
                    int pct=std::min(100,int(100.0*c.bytes/c.assigned));
                    RECT fill=r;fill.right=r.left+MulDiv(r.right-r.left,pct,100);
                    SetDCBrushColor(dc,RGB(107,213,182));FillRect(dc,&fill,(HBRUSH)GetStockObject(DC_BRUSH));
                    std::wostringstream out;out<<pct<<L"%";label=out.str();
                }
                SetBkMode(dc,TRANSPARENT);SetTextColor(dc,RGB(20,34,48));
                DrawTextW(dc,label.c_str(),-1,&r,DT_CENTER|DT_VCENTER|DT_SINGLELINE);
                return CDRF_SKIPDEFAULT;
            }
            }
        }
    }
    if(msg==WM_TIMER){
        std::wostringstream line;
        if(job->state==State::queued)line<<L"Queued  (waiting for one of "<<maxDownloads<<L" download slots)";
        else if(job->finishing && !job->cancelling)line<<L"Finalizing";
        else if(job->state==State::downloading && !job->received && job->connections.size()==job->attemptBase)
            line<<(youtubeWatch(job->url)?L"Preparing YouTube stream":L"Connecting to server");
        else line<<(job->cancelling?L"Cancelling...":stateName(job->state));
        line<<L"   "<<units(job->received);
        if(job->total>0 && !job->finishing)line<<L" / "<<totalText(*job)<<L"   ("<<percentOf(*job)<<L"%)";
        if(job->state==State::downloading && !job->finishing){
            line<<L"\r\n"<<units(job->speed)<<L"/s";
            if(job->speed>0 && job->total>job->received){
                auto seconds=(long long)std::ceil((job->total-job->received)/job->speed);
                line<<L"     "<<(job->estimated?L"\u2248 ":L"");
                if(seconds>=3600)line<<seconds/3600<<L" h ";
                if(seconds>=60)line<<(seconds/60)%60<<L" min ";
                line<<seconds%60<<L" s remaining";
            }
        }
        if(!job->error.empty())line<<L"\r\n"<<job->error;
        HWND table=GetDlgItem(hwnd,7);
        size_t receiving=0;
        int rows=ListView_GetItemCount(table);
        for(size_t i=0;i<job->connections.size();++i){
            Connection& c=job->connections[i];
            if(c.state==L"Receiving")++receiving;
            if(!c.dirty && int(i)<rows)continue;
            if(int(i)>=rows){
                std::wostringstream id;id<<i+1;wstring text=id.str();
                LVITEMW item{};item.mask=LVIF_TEXT;item.iItem=i;item.pszText=&text[0];
                ListView_InsertItem(table,&item);
            }
            wstring text=units(c.bytes);
            wchar_t previous[64]={};
            ListView_GetItemText(table,i,1,previous,64);
            if(text!=previous)ListView_SetItemText(table,i,1,&text[0]);
            ListView_GetItemText(table,i,2,previous,64);
            if(c.state!=previous)ListView_SetItemText(table,i,2,const_cast<wchar_t*>(c.state.c_str()));
            c.dirty=false;
            ListView_RedrawItems(table,i,i);
        }
        std::wostringstream count;count<<L"Active connections: "<<receiving;
        SetDlgItemTextW(hwnd,6,count.str().c_str());        SetDlgItemTextW(hwnd,3,line.str().c_str());
        SendDlgItemMessageW(hwnd,2,PBM_SETPOS,percentOf(*job),0);
        SetDlgItemTextW(hwnd,5,job->state==State::complete?L"Open folder":job->state==State::failed?L"Retry":job->state==State::paused?L"Resume":L"Pause");
        SetDlgItemTextW(hwnd,9,job->state==State::complete?L"Close":L"Cancel");
        EnableWindow(GetDlgItem(hwnd,9),!job->cancelling);
        EnableWindow(GetDlgItem(hwnd,5),job->state!=State::pausing);
        return 0;
    }
    if(msg==WM_COMMAND && LOWORD(wp)==11 && HIWORD(wp)==CBN_SELCHANGE){
        int choice=SendDlgItemMessageW(hwnd,11,CB_GETCURSEL,0,0);
        if(!closing && choice>=0 && choice<3 && indexOf(job)>=0){
            job->priority=choice;balanceBandwidth();row(indexOf(job));save();
        }
        return 0;
    }
    if(msg==WM_COMMAND && LOWORD(wp)==8){ShowWindow(hwnd,SW_MINIMIZE);return 0;}
    if(msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(wp)==9)){
        if(job->state==State::complete)DestroyWindow(hwnd);
        else if(!job->cancelling)cancelTransfer(*job);
        return 0;
    }
    if(msg==WM_COMMAND && LOWORD(wp)==5){
        int i=indexOf(job);
        if(i>=0){
            UINT command=job->state==State::complete?folderId:
                (job->state==State::paused || job->state==State::failed)?resumeId:pauseId;
            // A popup can belong to a transfer hidden by a dashboard filter.
            SendMessageW(window,WM_APP+8,command,(LPARAM)job);
        }
        return 0;
    }
    if(msg==WM_NCDESTROY)job->progressWindow=nullptr;
    return DefWindowProcW(hwnd,msg,wp,lp);
}
void showTransfer(Job& job){
    if(!job.progressWindow)
        job.progressWindow=CreateWindowW(L"DownloadTransfer",L"Download progress",
            WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,CW_USEDEFAULT,CW_USEDEFAULT,474,460,
            nullptr,nullptr,GetModuleHandleW(nullptr),&job);
    if(job.progressWindow){ShowWindow(job.progressWindow,IsIconic(job.progressWindow)?SW_RESTORE:SW_SHOW);SetForegroundWindow(job.progressWindow);}
}
INT_PTR CALLBACK completeProc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==WM_INITDIALOG){
        const Job& job=*reinterpret_cast<const Job*>(lp);
        SendDlgItemMessageW(h,301,STM_SETICON,(WPARAM)LoadIconW(nullptr,IDI_INFORMATION),0);
        SetDlgItemTextW(h,302,(L"Download complete   ("+units(job.received)+L")   "+qualityText(job.resolution)).c_str());
        SetDlgItemTextW(h,303,nameOf(job.path).c_str());
        SetDlgItemTextW(h,304,job.path.c_str());
        SetPropW(h,L"DMCompletion",(HANDLE)1);
        SetFocus(GetDlgItem(h,IDCANCEL));
        return FALSE;
    }
    if(msg==WM_NCDESTROY)RemovePropW(h,L"DMCompletion");
    if(msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL)){
        DestroyWindow(h);return TRUE;
    }
    if(msg!=WM_COMMAND || (LOWORD(wp)!=305 && LOWORD(wp)!=306))return FALSE;
    // Each modeless popup keeps its own path even if the history row is removed.
    wstring path=value(GetDlgItem(h,304));
    bool folder=LOWORD(wp)==306;
    bool exists=GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES;
    wstring args=L"/select,\""+path+L"\"";
    wstring parent=path.substr(0,path.find_last_of(L"\\/")+1);
    const wchar_t* target=folder?(exists?L"explorer.exe":parent.c_str()):path.c_str();
    if((!folder && !exists) ||
       (INT_PTR)ShellExecuteW(h,L"open",target,folder && exists?args.c_str():nullptr,nullptr,SW_SHOWNORMAL)<=32){
        MessageBoxW(h,folder?L"Could not open the folder.":L"Could not open the downloaded file.",
                    L"Download complete",MB_ICONWARNING);
    }else DestroyWindow(h);
    return TRUE;
}
void showComplete(Job& job){
    HWND dialog=CreateDialogParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(102),nullptr,completeProc,(LPARAM)&job);
    if(!dialog){showTransfer(job);return;}
    if(job.progressWindow)DestroyWindow(job.progressWindow);
    ShowWindow(dialog,SW_SHOW);
    SetForegroundWindow(dialog);
}
struct DownloadInfo {
    wstring url,name,folder;
    bool browserFile;
    std::shared_ptr<PreparedVideo> preparation;
    wstring direct;
    wstring referrer;
    DWORD selectedSize=0;
    bool stream=false;
    bool useMetadata=false;
    wstring suggestedPath;
};
std::map<wstring,std::shared_ptr<PreparedVideo>> previews;
void expirePreviews(){
    for(auto it=previews.begin();it!=previews.end();){
        if(GetTickCount()-it->second->created>=120000)it=previews.erase(it);
        else ++it;
    }
    if(previews.empty())KillTimer(window,12);
}
// Read only direct members of each formats[] object. Strings, fragments and
// HTTP headers may themselves contain braces or words like "height".
struct FormatReader {
    const std::string& data;
    size_t pos=0;
    char peek(){
        pos=data.find_first_not_of(" \r\n\t",pos);
        return pos<data.size()?data[pos]:0;
    }
    void skipString(){
        ++pos;
        while(pos<data.size()){
            char c=data[pos++];
            if(c=='"')break;
            if(c=='\\' && pos<data.size())++pos;
        }
    }
    std::string scalar(size_t limit=80){
        char c=peek();
        if(!c)return {};
        size_t start=pos;
        if(c=='"'){
            skipString();
            return pos-start>1 && pos-start<=limit?data.substr(start+1,pos-start-2):std::string();
        }
        if(c=='{' || c=='['){
            int depth=0;
            do{
                char token=data[pos];
                if(token=='"'){skipString();continue;}
                if(token=='{' || token=='[')++depth;
                if(token=='}' || token==']')--depth;
                ++pos;
            }while(depth && pos<data.size());
            return {};
        }
        pos=data.find_first_of(",}] \t\r\n",pos);
        return pos!=std::string::npos && pos-start<40?data.substr(start,pos-start):std::string();
    }
};
void collectFormatSizes(const std::string& data,std::vector<DWORD>& sizes){
    FormatReader in{data};
    while(in.pos<data.size()){
        in.pos=data.find("\"formats\"",in.pos);
        if(in.pos==std::string::npos)return;
        in.pos+=9;
        if(in.peek()!=':')continue;
        ++in.pos;
        if(in.peek()!='[')continue;
        ++in.pos;
        bool audio=false;
        std::vector<DWORD> separate;
        while(in.peek()=='{'){
            ++in.pos;
            unsigned width=0,height=0;
            std::string ext,videoCodec,audioCodec;
            bool drm=false;
            while(in.peek()=='"'){
                auto key=in.scalar();
                if(in.peek()!=':')return;
                ++in.pos;
                auto val=in.scalar();
                if(key=="width")width=strtoul(val.c_str(),nullptr,10);
                else if(key=="height")height=strtoul(val.c_str(),nullptr,10);
                else if(key=="vcodec")videoCodec=val;
                else if(key=="acodec")audioCodec=val;
                else if(key=="ext")ext=val;
                else if(key=="has_drm")drm=val=="true" || val=="1";
                if(in.peek()!=',')break;
                ++in.pos;
            }
            if(in.peek()!='}')return;
            ++in.pos;
            if(!drm){
                if(videoCodec=="none" && audioCodec!="none" && (ext=="m4a" || ext=="webm"))audio=true;
                if(videoCodec!="none" && width && height && width<=32768 && height<=32768){
                    if(audioCodec=="none" && (ext=="mp4" || ext=="webm"))separate.push_back(MAKELONG(width,height));
                    else if(audioCodec!="none" && ext=="mp4")sizes.push_back(MAKELONG(width,height));
                }
            }
            if(in.peek()!=',')break;
            ++in.pos;
        }
        if(audio)sizes.insert(sizes.end(),separate.begin(),separate.end());
        if(!sizes.empty())break;
    }
    std::sort(sizes.begin(),sizes.end(),[](DWORD a,DWORD b){
        unsigned areaA=LOWORD(a)*HIWORD(a),areaB=LOWORD(b)*HIWORD(b);
        return areaA==areaB?a>b:areaA>areaB;
    });
    sizes.erase(std::unique(sizes.begin(),sizes.end()),sizes.end());
}
wstring metadataTitle(const std::string& data){
    FormatReader in{data};
    if(in.peek()!='{')return {};
    ++in.pos;
    while(in.peek()=='"'){
        auto key=in.scalar();
        if(in.peek()!=':')break;
        ++in.pos;
        if(key=="title" && in.peek()=='"'){
            auto text=in.scalar(8192);
            int count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),text.size(),nullptr,0);
            if(count<=0)return {};
            wstring raw(count,0),decoded;
            MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),text.size(),&raw[0],count);
            for(size_t i=0;i<raw.size();++i){
                if(raw[i]!=L'\\' || i+1>=raw.size()){decoded+=raw[i];continue;}
                wchar_t c=raw[++i];
                if(c==L'u' && i+4<raw.size()){
                    decoded+=wchar_t(wcstoul(raw.substr(i+1,4).c_str(),nullptr,16));i+=4;
                }else decoded+=wcschr(L"nrtbf",c)?L' ':c;
            }
            return safeTitle(decoded);
        }
        in.scalar();
        if(in.peek()!=',')break;
        ++in.pos;
    }
    return {};
}
void readSizes(PreparedVideo& prepared){
    if(prepared.parsed)return;
    prepared.parsed=true;
    FILE* f=_wfopen(prepared.path.c_str(),L"rb");
    std::string json;
    if(f){
        char buf[16384];size_t n;
        while(json.size()<32*1024*1024 && (n=fread(buf,1,sizeof(buf),f)))json.append(buf,n);
        fclose(f);
    }
    prepared.title=metadataTitle(json);
    collectFormatSizes(json,prepared.sizes);
}
LRESULT previewSize(const wstring& url,size_t index,bool stream=false,const wstring& ref=L""){
    if(stream?!validStreamUrl(url):(!youtubeWatch(url) && instagramId(url).empty()))return 0;
    expirePreviews();
    wstring key=ref+L"\n"+url;
    if(!previews.count(key)){
        if(index)return 0;
        if(previews.size()>=8)return 2;
        auto p=prepareVideo(url,ref);
        if(!p)return 2;
        previews[key]=p;
        SetTimer(window,12,10000,nullptr);
    }
    auto p=previews[key];
    if(WaitForSingleObject(p->process,0)==WAIT_TIMEOUT)return 1;
    readSizes(*p);
    if(p->sizes.empty()){
        DWORD code=1;GetExitCodeProcess(p->process,&code);
        previews.erase(key);
        return code?2:3;
    }
    return index<p->sizes.size()?p->sizes[index]:0;
}
void addQuality(HWND box,DWORD size,bool select){
    unsigned w=LOWORD(size),hgt=HIWORD(size);
    std::wostringstream label;
    if(w)label<<std::min(w,hgt)<<L"p    ("<<w<<L" x "<<hgt<<L")";
    else label<<hgt<<L"p    (YouTube player)";
    LRESULT i=SendMessageW(box,CB_ADDSTRING,0,(LPARAM)label.str().c_str());
    if(i>0){
        SendMessageW(box,CB_SETITEMDATA,i,size);
        if(select)SendMessageW(box,CB_SETCURSEL,i,0);
    }
}
void fillQualities(HWND h,DownloadInfo& info){
    HWND box=GetDlgItem(h,209);
    readSizes(*info.preparation);
    for(auto size:info.preparation->sizes){
        if(size==info.selectedSize)continue;
        if(info.selectedSize && !LOWORD(info.selectedSize) &&
           std::min(LOWORD(size),HIWORD(size))==HIWORD(info.selectedSize)){
            SendMessageW(box,CB_SETITEMDATA,1,size);
            continue;
        }
        addQuality(box,size,false);
    }
    bool found=SendMessageW(box,CB_GETCOUNT,0,0)>1;
    EnableWindow(box,found);
    SetDlgItemTextW(h,207,found?L"Select a resolution or keep the default.":L"No alternate MP4 resolutions found. You can still try the default.");
}
wstring settingsPath(){return history+L".ini";}
const wchar_t* categories[]={L"General",L"Video",L"Audio",L"Documents",L"Archives",L"Programs"};
int categoryFor(const wstring& name){
    auto dot=name.find_last_of(L'.');if(dot==wstring::npos)return 0;
    wstring ext=name.substr(dot);CharLowerBuffW(&ext[0],ext.size());ext+=L"|";
    const wchar_t* types[]={L"",L"|.mp4|.webm|.mov|.mkv|",L"|.mp3|.wav|.ogg|",L"|.pdf|.docx|.xlsx|.txt|.csv|",L"|.zip|.7z|.rar|.gz|",L"|.msi|.exe|"};
    for(int i=1;i<6;++i)if(wcsstr(types[i],(L"|"+ext).c_str()))return i;
    return 0;
}
bool occupied(const wstring& path){
    return GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES ||
        GetFileAttributesW((path+L".part").c_str())!=INVALID_FILE_ATTRIBUTES ||
        std::any_of(jobs.begin(),jobs.end(),[&](const std::unique_ptr<Job>& j){return !_wcsicmp(path.c_str(),j->path.c_str());});
}
bool hasTransferData(const wstring& path){
    for(const auto* suffix:{L".part",L".part.state",L".part.lock",L".part.ytdl",L".dm-transfer"}){
        if(GetFileAttributesW((path+suffix).c_str())!=INVALID_FILE_ATTRIBUTES)return true;
    }
    return false;
}
void redownload(Job& original){
    const auto slash=original.path.find_last_of(L"\\/");
    const wstring folder=original.path.substr(0,slash+1);
    const DWORD attrs=GetFileAttributesW(folder.c_str());
    if(attrs==INVALID_FILE_ATTRIBUTES || !(attrs&FILE_ATTRIBUTE_DIRECTORY)){
        MessageBoxW(window,L"The original download folder is unavailable.",L"Re-download",MB_ICONWARNING);
        return;
    }
    // A missing completed file can use its original row and path. Never resume
    // stale bytes or share a staging directory with an existing transfer.
    if(original.state==State::complete && GetFileAttributesW(original.path.c_str())==INVALID_FILE_ATTRIBUTES &&
       GetLastError()==ERROR_FILE_NOT_FOUND && !hasTransferData(original.path)){
        if(original.progressWindow)DestroyWindow(original.progressWindow);
        original.connections.clear();original.attemptBase=0;original.samples.clear();
        original.received=0;original.total=-1;original.speed=0;
        original.finishing=false;original.estimated=false;original.legacyMedia=false;
        original.preparation.reset();original.error.clear();original.state=State::queued;
        row(indexOf(&original));save();pump();showTransfer(original);
        return;
    }
    wstring name=nameOf(original.path);
    auto dot=name.find_last_of(L'.');
    if(dot==0)dot=wstring::npos;
    if(dot!=wstring::npos && dot>=4 && !_wcsicmp(name.substr(dot-4,4).c_str(),L".tar"))dot-=4;
    wstring stem=name.substr(0,dot),ext=dot==wstring::npos?L"":name.substr(dot);
    for(int i=1;i<10000;++i){
        std::wostringstream suffix;suffix<<L" ("<<i<<L")"<<ext;
        size_t reserved=folder.size()+suffix.str().size()+(mediaJob(original)?48:13);
        if(reserved>=MAX_PATH)break;
        wstring base=stem.substr(0,MAX_PATH-reserved);
        if(!base.empty() && base.back()>=0xd800 && base.back()<=0xdbff)base.pop_back();
        if(base.empty())break;
        wstring path=folder+base+suffix.str();
        if(occupied(path) || hasTransferData(path))continue;
        auto count=jobs.size();
        enqueue(original.url,path,false,original.description,nullptr,original.resolution,
                original.stream,original.referrer,original.priority);
        if(jobs.size()>count)showTransfer(*jobs.back());
        return;
    }
    MessageBoxW(window,L"Could not create a new file name in the original folder.",L"Re-download",MB_ICONWARNING);
}
void proposePath(HWND h,const DownloadInfo& info){
    int category=SendDlgItemMessageW(h,202,CB_GETCURSEL,0,0);
    wchar_t remembered[MAX_PATH]={};
    GetPrivateProfileStringW(L"Folders",categories[category],L"",remembered,MAX_PATH,settingsPath().c_str());
    CheckDlgButton(h,205,*remembered?BST_CHECKED:BST_UNCHECKED);
    wstring folder=*remembered?remembered:info.folder;
    wstring name=nameOf(value(GetDlgItem(h,203)));if(name.empty())name=info.name;
    auto dot=name.find_last_of(L'.');wstring stem=name.substr(0,dot),ext=dot==wstring::npos?L"":name.substr(dot);
    if(folder.size()+ext.size()+48<MAX_PATH){
        auto limit=MAX_PATH-folder.size()-ext.size()-48;
        if(stem.size()>limit){
            stem.resize(limit);
            if(stem.back()>=0xd800 && stem.back()<=0xdbff)stem.pop_back();
        }
    }
    for(int i=0;i<10000;++i){
        std::wostringstream path;path<<folder;if(folder.back()!=L'\\')path<<L"\\";path<<stem;if(i)path<<L" ("<<i<<L")";path<<ext;
        if(!occupied(path.str())){SetDlgItemTextW(h,203,path.str().c_str());break;}
    }
}
INT_PTR CALLBACK infoProc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    auto info=reinterpret_cast<DownloadInfo*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if(msg==WM_INITDIALOG){
        info=reinterpret_cast<DownloadInfo*>(lp);SetWindowLongPtrW(h,GWLP_USERDATA,lp);
        prompts.push_back(h);
        SetDlgItemTextW(h,201,info->url.c_str());
        for(auto category:categories)SendDlgItemMessageW(h,202,CB_ADDSTRING,0,(LPARAM)category);
        SendDlgItemMessageW(h,202,CB_SETCURSEL,categoryFor(info->name),0);
        proposePath(h,*info);
        info->suggestedPath=value(GetDlgItem(h,203));
        bool media=info->stream || youtubeWatch(info->url) || !instagramId(info->url).empty();
        if(media){
            const wchar_t* initial=info->direct.empty()?L"Auto (best available MP4)":L"Original (current stream)";
            SendDlgItemMessageW(h,209,CB_ADDSTRING,0,(LPARAM)initial);
            SendDlgItemMessageW(h,209,CB_SETCURSEL,0,0);
            if(info->selectedSize)addQuality(GetDlgItem(h,209),info->selectedSize,true);
            EnableWindow(GetDlgItem(h,209),info->selectedSize!=0);
            if(info->preparation){
                SetDlgItemTextW(h,207,L"Checking available resolutions...");
                SetTimer(h,11,200,nullptr);
            }
        }else{
            ShowWindow(GetDlgItem(h,209),SW_HIDE);ShowWindow(GetDlgItem(h,210),SW_HIDE);
        }
        if(info->browserFile)SetDlgItemTextW(h,207,L"Cancel stops this download in the browser too.");
        SetForegroundWindow(h);SetFocus(GetDlgItem(h,IDOK));return FALSE;
    }
    if(msg==WM_TIMER && wp==11 && info && info->preparation){
        if(WaitForSingleObject(info->preparation->process,0)==WAIT_OBJECT_0){
            KillTimer(h,11);fillQualities(h,*info);
            const auto& title=info->preparation->title;
            if(info->useMetadata && !title.empty() && value(GetDlgItem(h,203))==info->suggestedPath){
                info->name=titledName(title,L"Video.mp4");
                SetDlgItemTextW(h,203,L"");
                proposePath(h,*info);
            }
        }
        return TRUE;
    }
    if(msg==WM_NCDESTROY)prompts.erase(std::remove(prompts.begin(),prompts.end(),h),prompts.end());
    if(msg!=WM_COMMAND || !info)return FALSE;
    int id=LOWORD(wp);
    if(id==IDCANCEL){EndDialog(h,IDCANCEL);return TRUE;}
    if(id==202 && HIWORD(wp)==CBN_SELCHANGE){proposePath(h,*info);return TRUE;}
    if(id==204){
        wchar_t path[MAX_PATH]={};lstrcpynW(path,value(GetDlgItem(h,203)).c_str(),MAX_PATH);
        OPENFILENAMEW d{};d.lStructSize=sizeof(d);d.hwndOwner=h;d.lpstrFile=path;d.nMaxFile=MAX_PATH;
        d.Flags=OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;d.lpstrTitle=L"Choose folder and file name";
        if(GetSaveFileNameW(&d))SetDlgItemTextW(h,203,path);return TRUE;
    }
    if(id!=IDOK && id!=208)return FALSE;
    wstring path=value(GetDlgItem(h,203));auto slash=path.find_last_of(L"\\/");
    wstring folder=slash==wstring::npos?L"":path.substr(0,slash+1);
    DWORD attrs=GetFileAttributesW(folder.c_str());
    if(attrs==INVALID_FILE_ATTRIBUTES || !(attrs&FILE_ATTRIBUTE_DIRECTORY) || nameOf(path).empty() ||
       path.size()+12>=MAX_PATH || occupied(path)){
        SetDlgItemTextW(h,207,L"Choose an existing folder and an unused file name.");return TRUE;
    }
    int choice=SendDlgItemMessageW(h,209,CB_GETCURSEL,0,0);
    DWORD size=choice>0?SendDlgItemMessageW(h,209,CB_GETITEMDATA,choice,0):0;
    if((choice==CB_ERR && info->selectedSize) || (choice>0 && (!size || size==DWORD(CB_ERR)))){
        SetDlgItemTextW(h,207,L"Please select the video quality again.");return TRUE;
    }
    bool original=!size && !info->direct.empty();
    size_t before=jobs.size();
    enqueue(original?info->direct:info->url,path,id==208,value(GetDlgItem(h,206)),
            id==IDOK && !original?info->preparation:nullptr,size,info->stream,info->referrer);
    if(jobs.size()==before){SetDlgItemTextW(h,207,L"Could not add this file. Check the destination.");return TRUE;}
    int category=SendDlgItemMessageW(h,202,CB_GETCURSEL,0,0);
    WritePrivateProfileStringW(L"Folders",categories[category],IsDlgButtonChecked(h,205)==BST_CHECKED?folder.c_str():nullptr,settingsPath().c_str());
    EndDialog(h,id);return TRUE;
}
int promptDownload(const wstring& url,const wstring& name,bool browserFile,const wstring& direct=L"",bool manual=false,DWORD picked=0,bool stream=false,const wstring& ref=L"",const wstring& title=L""){
    const GUID downloads={0x374de290,0x123f,0x4565,{0x91,0x64,0x39,0xc4,0x92,0x5e,0x46,0x7b}};
    using Locate=HRESULT(WINAPI*)(const GUID&,DWORD,HANDLE,wchar_t**);
    auto locate=reinterpret_cast<Locate>(GetProcAddress(GetModuleHandleW(L"shell32.dll"),"SHGetKnownFolderPath"));
    wchar_t* folder=nullptr;if(!locate || FAILED(locate(downloads,0,nullptr,&folder)))return false;
    DownloadInfo info{url,titledName(title,name),folder,browserFile};CoTaskMemFree(folder);
    info.useMetadata=title.empty();
    if(!manual && trayReady && IsWindowVisible(window))ShowWindow(window,SW_HIDE);
    info.direct=direct;
    info.stream=stream;info.referrer=ref;
    if(stream || youtubeWatch(url) || !instagramId(url).empty()){
        info.selectedSize=picked;
        expirePreviews();
        auto it=previews.find(ref+L"\n"+url);
        if(it!=previews.end()){info.preparation=it->second;previews.erase(it);}
        else info.preparation=prepareVideo(url,ref);
        if(info.useMetadata && info.preparation && !info.preparation->title.empty()){
            info.name=titledName(info.preparation->title,name);info.useMetadata=false;
        }
    }
    INT_PTR result=DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(101),nullptr,infoProc,(LPARAM)&info);
    if(result==IDOK)showTransfer(*jobs.back());
    if(result==IDCANCEL)return 2;
    return result==IDOK || result==208;
}
int captureFile(wstring payload){
    auto split=payload.find(L'\n');
    if(split==wstring::npos || !split || split>200)return false;
    wstring name=payload.substr(0,split),url=payload.substr(split+1);
    if(name.find_first_of(L"<>:\"/\\|?*")!=wstring::npos || name==L"." || name==L".." ||
       std::any_of(name.begin(),name.end(),[](wchar_t c){return c<32;}) ||
       url.find_first_of(L"\r\n")!=wstring::npos ||
       (url.find(L"https://")!=0 && url.find(L"http://")!=0))return false;
    return promptDownload(url,name,true);
}
void dashboardMenu(int id){
    HWND button=GetDlgItem(window,id);
    RECT rc{};GetWindowRect(button,&rc);
    HMENU menu=CreatePopupMenu();
    int sel=selected();
    Job* j=sel>=0?jobs[sel].get():nullptr;
    auto option=[&](int command,const wchar_t* label,bool enabled=true){
        HWND tool=GetDlgItem(window,command);
        bool ok=enabled && (!tool || IsWindowEnabled(tool));
        AppendMenuW(menu,MF_STRING|(ok?MF_ENABLED:MF_GRAYED),command,label);
    };
    auto divider=[&](){AppendMenuW(menu,MF_SEPARATOR,0,nullptr);};
    switch(id){
    case tasksMenu:
        option(addId,L"&Add URL...\tCtrl+N");option(redownloadId,L"&Re-download");
        divider();option(removeId,L"&Delete...\tDel");option(clearDoneId,L"Clear completed entries...");
        break;
    case fileMenu:
        option(openId,L"&Open",j && j->state==State::complete);option(folderId,L"Open &folder");
        option(detailsId,L"Show &progress\tEnter");break;
    case downloadsMenu:
        option(resumeId,L"&Resume / Retry");option(pauseId,L"&Pause");
        option(cancelId,L"&Cancel download",j && !j->cancelling && j->state!=State::complete);
        divider();option(resumeAllId,L"Resume all paused");option(pauseAllId,L"Pause all downloads");break;
    case viewMenu:
        option(findId,L"&Search\tCtrl+F");option(themeId,isLight?L"Dark mode":L"Light mode");
        option(newestId,L"Newest first");
        CheckMenuItem(menu,newestId,MF_BYCOMMAND|(newestFirst?MF_CHECKED:MF_UNCHECKED));
        divider();
        for(int tab=allTab;tab<=failedTab;++tab)option(tab,value(GetDlgItem(window,tab)).c_str());
        CheckMenuRadioItem(menu,allTab,failedTab,currentTab,MF_BYCOMMAND);
        divider();option(resetDeleteId,L"Reset delete choice",savedRemoval()!=Removal::ask);
        break;
    case priorityId:
        if(!j){DestroyMenu(menu);return;}
        for(int k=0;k<3;++k)option(priorityLowId+k,priorities[k]);
        CheckMenuRadioItem(menu,priorityLowId,priorityHighId,priorityLowId+j->priority,MF_BYCOMMAND);break;
    case helpMenu:option(shortcutsId,L"Keyboard shortcuts");break;
    }
    int cmd=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_LEFTALIGN,rc.left,rc.bottom,0,window,nullptr);
    DestroyMenu(menu);
    if(!cmd || closing)return;
    // The clicked transfer may have left the filtered view while the menu was open.
    if(cmd==openId || cmd==detailsId || cmd==redownloadId || cmd==removeId || cmd==folderId ||
       cmd==pauseId || cmd==resumeId || cmd==cancelId || (cmd>=priorityLowId && cmd<=priorityHighId)){
        if(selected()<0 || jobs[selected()].get()!=j)return;
    }
    SendMessageW(window,WM_COMMAND,cmd,0);
}
void changeAll(bool pause){
    for(size_t i=0;i<jobs.size();++i){
        Job& j=*jobs[i];
        if(j.cancelling)continue;
        if(pause && j.state==State::queued)j.state=State::paused;
        else if(pause && j.state==State::downloading)j.requestPause();
        else if(!pause && j.state==State::paused)j.state=State::queued;
        else continue;
        row(i);
    }
    save();pump();
}
void clearCompleted(){
    if(MessageBoxW(window,L"Remove all completed entries from the entire history?\nFiles will stay on disk.",
            L"Clear completed downloads",MB_ICONQUESTION|MB_YESNO|MB_DEFBUTTON2)!=IDYES || closing)return;
    rebuilding=true;
    for(size_t n=jobs.size();n>0;--n){
        Job& j=*jobs[n-1];
        if(j.state!=State::complete || j.cancelling)continue;
        if(j.progressWindow)DestroyWindow(j.progressWindow);
        detachRow(j);jobs.erase(jobs.begin()+n-1);
    }
    rebuilding=false;save();actions();SetFocus(list);
}
INT_PTR CALLBACK addressProc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==WM_INITDIALOG){
        SetWindowLongPtrW(h,GWLP_USERDATA,lp);prompts.push_back(h);
        SendDlgItemMessageW(h,501,EM_SETLIMITTEXT,16384,0);
        return TRUE;
    }
    if(msg==WM_NCDESTROY)prompts.erase(std::remove(prompts.begin(),prompts.end(),h),prompts.end());
    if(msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL)){EndDialog(h,IDCANCEL);return TRUE;}
    if(msg!=WM_COMMAND || LOWORD(wp)!=IDOK)return FALSE;
    wstring url=value(GetDlgItem(h,501));
    auto first=url.find_first_not_of(L" \t\r\n");
    if(first!=wstring::npos)url=url.substr(first,url.find_last_not_of(L" \t\r\n")-first+1);
    size_t host=url.find(L"https://")==0?8:url.find(L"http://")==0?7:0;
    if(!host || url.size()<=host || url.find_first_of(L" \r\n\t")!=wstring::npos || url[host]==L'/'){
        SetDlgItemTextW(h,502,L"Enter a valid HTTP or HTTPS download link.");SetFocus(GetDlgItem(h,501));return TRUE;
    }
    *reinterpret_cast<wstring*>(GetWindowLongPtrW(h,GWLP_USERDATA))=url;
    EndDialog(h,IDOK);return TRUE;
}
void addAddress(){
    wstring url;
    if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(104),window,addressProc,(LPARAM)&url)!=IDOK || closing)return;
    wstring ig=instagramId(url),path=url.substr(0,url.find_first_of(L"?#"));
    wstring name=path.find(L'/',path.find(L"://")+3)==wstring::npos?L"":safeTitle(nameOf(path));
    if(youtubeWatch(url))name=L"YouTube - "+url.substr(url.size()-11)+L".mp4";
    else if(!ig.empty())name=L"Instagram - "+ig+L".mp4";
    promptDownload(url,name.empty()?L"download":name,false,L"",true);
}
LRESULT CALLBACK proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    if(taskbarCreated && msg==taskbarCreated && !closing){installTray(hwnd);return 0;}
    switch(msg) {
    case WM_APP+6:return closing?0:0x444D5101;
    case WM_APP+7:return closing?0:0x444D4D01;
    case showManagerMsg:showManager(hwnd);return 0;
    case WM_TIMER:if(wp==10 && !closing)installTray(hwnd);if(wp==12)expirePreviews();if(wp==13 && !closing){balanceBandwidth();updateTotalSpeed();}return 0;
    case trayMsg:
        if(!closing && wp==1){
            if(lp==WM_LBUTTONUP || lp==WM_LBUTTONDBLCLK)showManager(hwnd);
            if(lp==WM_RBUTTONUP)trayMenu(hwnd);
        }
        return 0;
    case WM_SYSCOMMAND:
        if((wp&0xfff0)==SC_MINIMIZE && trayReady){ShowWindow(hwnd,SW_HIDE);return 0;}
        break;
    case WM_CREATE:{
        window=hwnd;
        summary=ctl(L"Static",L"",SS_RIGHT);totalSpeed=ctl(L"Static",L"",SS_RIGHT);
        createDashboardTools();
        searchProc=reinterpret_cast<WNDPROC>(SetWindowLongPtrW(searchBox,GWLP_WNDPROC,(LONG_PTR)searchHint));
        list=ctl(WC_LISTVIEWW,L"",LVS_REPORT|LVS_SINGLESEL|LVS_SHOWSELALWAYS|LVS_OWNERDRAWFIXED|LVS_NOSORTHEADER|WS_TABSTOP);
        ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT|LVS_EX_LABELTIP);
        for(int i=0;i<columnCount;++i){LVCOLUMNW col{};col.mask=LVCF_TEXT|LVCF_WIDTH;col.cx=100;col.pszText=const_cast<wchar_t*>(headings[i]);ListView_InsertColumn(list,i,&col);}
        HWND header=ListView_GetHeader(list);
        if(header)headerProc=reinterpret_cast<WNDPROC>(SetWindowLongPtrW(header,GWLP_WNDPROC,(LONG_PTR)dashboardHeader));
        SetTimer(hwnd,13,1000,nullptr);
        emptyList=ctl(L"Static",L"",SS_CENTER);
        detail=ctl(L"Static",L"",SS_PATHELLIPSIS|SS_NOPREFIX);
        for(HWND control:{summary,detail,list,searchBox,emptyList})SendMessageW(control,WM_SETFONT,(WPARAM)uiText,FALSE);
        SendMessageW(totalSpeed,WM_SETFONT,(WPARAM)uiStrong,FALSE);
        applyTheme(isLight);
        newestFirst=!history.empty() && GetPrivateProfileIntW(L"Dashboard",L"NewestFirst",0,settingsPath().c_str())==1;
        load();refreshView(allTab);SetFocus(list);return 0;
    }
    case WM_SIZE:
        if(wp==SIZE_MINIMIZED){if(trayReady)ShowWindow(hwnd,SW_HIDE);}
        else layout(LOWORD(lp),HIWORD(lp));
        return 0;
    case WM_GETMINMAXINFO:((MINMAXINFO*)lp)->ptMinTrackSize=POINT{944,450};return 0;
    case WM_ERASEBKGND:return TRUE;
    case WM_PAINT:paintDashboard(hwnd);return 0;
    case WM_MEASUREITEM:{
        auto measure=reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
        if(measure->CtlType==ODT_LISTVIEW){measure->itemHeight=29;return TRUE;}
        break;
    }
    case WM_CTLCOLORSTATIC:case WM_CTLCOLOREDIT:{
        bool edit=msg==WM_CTLCOLOREDIT;HDC dc=(HDC)wp;
        SetTextColor(dc,(HWND)lp==totalSpeed?colors.accent:edit?colors.text:colors.subtle);
        bool surface=edit || (HWND)lp==emptyList;SetBkColor(dc,surface?colors.surface:colors.canvas);
        return (LRESULT)(surface?field:background);
    }
    case WM_DRAWITEM:{
        auto d=reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        if(d->CtlType==ODT_BUTTON){dashboardButton(*d);return TRUE;}
        if(d->CtlType==ODT_LISTVIEW && d->hwndItem==list){dashboardRow(*d);return TRUE;}
        break;
    }
    case WM_CONTEXTMENU:{
        if((HWND)wp!=list || closing)break;
        POINT pt{short(LOWORD(lp)),short(HIWORD(lp))};
        int i=ListView_GetNextItem(list,-1,LVNI_SELECTED);
        if(pt.x==-1 && pt.y==-1){
            RECT rc{};if(i<0 || !ListView_GetItemRect(list,i,&rc,LVIR_BOUNDS))return 0;
            pt={rc.left+24,rc.bottom};ClientToScreen(list,&pt);
        }else{
            LVHITTESTINFO hit{};hit.pt=pt;ScreenToClient(list,&hit.pt);
            i=ListView_SubItemHitTest(list,&hit);if(i<0)return 0;
            ListView_SetItemState(list,i,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
        }
        if(size_t(i)>=visibleJobs.size())return 0;
        Job* target=visibleJobs[i];
        State state=target->state;
        HMENU menu=CreatePopupMenu();
        auto item=[&](UINT id,const wchar_t* text,bool enabled=true){
            AppendMenuW(menu,MF_STRING|(enabled?MF_ENABLED:MF_GRAYED),id,text);
        };
        item(openId,L"&Open",state==State::complete);
        item(folderId,L"Open &folder");item(detailsId,L"Show &progress");
        item(redownloadId,L"&Re-download",!target->cancelling && !target->url.empty());
        if(state!=State::complete){
            HMENU priorityMenu=CreatePopupMenu();
            for(int k=0;k<3;++k)AppendMenuW(priorityMenu,MF_STRING,priorityLowId+k,priorities[k]);
            CheckMenuRadioItem(priorityMenu,priorityLowId,priorityHighId,priorityLowId+target->priority,MF_BYCOMMAND);
            AppendMenuW(menu,MF_POPUP,(UINT_PTR)priorityMenu,L"Priority");
        }
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        item(pauseId,L"Pause",state==State::queued || state==State::downloading);
        item(resumeId,state==State::failed?L"Retry":L"Resume",state==State::failed || state==State::paused);
        item(cancelId,L"Cancel download",state!=State::complete && !target->cancelling);
        item(removeId,L"Remove...\tDel",!target->cancelling);
        if(savedRemoval()!=Removal::ask)item(resetDeleteId,L"Reset delete choice");
        int cmd=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,hwnd,nullptr);
        DestroyMenu(menu);
        if(cmd && selected()>=0 && jobs[selected()].get()==target)SendMessageW(hwnd,WM_COMMAND,cmd,0);
        return 0;
    }
    case WM_NOTIFY:if(((NMHDR*)lp)->hwndFrom==list && ((NMHDR*)lp)->code==NM_DBLCLK && selected()>=0)showTransfer(*jobs[selected()]);if(((NMHDR*)lp)->hwndFrom==list && ((NMHDR*)lp)->code==LVN_ITEMCHANGED)actions();return 0;
    case WM_APP+8: // Transfer popup, independent of the current selection.
    case WM_COMMAND:{
        if(closing)return 0;
        if(msg==WM_COMMAND && searchBox && (HWND)lp==searchBox){
            if(HIWORD(wp)==EN_CHANGE)refreshView(currentTab);
            if(HIWORD(wp)==EN_SETFOCUS || HIWORD(wp)==EN_KILLFOCUS){
                InvalidateRect(hwnd,&searchFrame,FALSE);InvalidateRect(searchBox,nullptr,TRUE);
            }
            return 0;
        }
        if(LOWORD(wp)==themeId){
            applyTheme(!isLight);
            if(!history.empty() && !WritePrivateProfileStringW(L"Dashboard",L"Theme",isLight?L"1":L"0",settingsPath().c_str()))
                SetWindowTextW(detail,L"Could not save the theme preference.");
            return 0;
        }
        int id=LOWORD(wp),i=msg==WM_APP+8?indexOf(reinterpret_cast<Job*>(lp)):selected();
        if(id==resetDeleteId){saveRemoval(Removal::ask);return 0;}
        if(id==newestId){
            newestFirst=!newestFirst;refreshView(currentTab);
            if(!history.empty() && !WritePrivateProfileStringW(L"Dashboard",L"NewestFirst",newestFirst?L"1":L"0",settingsPath().c_str()))
                SetWindowTextW(detail,L"Could not save sort preference.");
            return 0;
        }
        if((id>=tasksMenu && id<=helpMenu) || id==priorityId){dashboardMenu(id);return 0;}
        if(id>=allTab && id<=failedTab){refreshView(id);SetFocus(list);return 0;}
        if(id==addId){addAddress();return 0;}
        if(id==findId){SetFocus(searchBox);SendMessageW(searchBox,EM_SETSEL,0,-1);return 0;}
        if(id==pauseAllId || id==resumeAllId){changeAll(id==pauseAllId);return 0;}
        if(id==clearDoneId){clearCompleted();return 0;}
        if(id==shortcutsId){
            MessageBoxW(hwnd,L"Ctrl+N     Add URL\nCtrl+F      Search downloads\nEsc           Clear search\nEnter        Show progress for the selected file\nDelete      Remove selected download",
                L"Keyboard shortcuts",MB_OK|MB_ICONINFORMATION);return 0;
        }
        if(i<0 || size_t(i)>=jobs.size())return 0;
        Job& j=*jobs[i];
        if(id==removeId){requestRemoval(&j);return 0;}
        if(j.cancelling)return 0;
        if(id==redownloadId){redownload(j);return 0;}
        if(id>=priorityLowId && id<=priorityHighId){
            j.priority=id-priorityLowId;
            if(j.progressWindow)SendDlgItemMessageW(j.progressWindow,11,CB_SETCURSEL,j.priority,0);
            balanceBandwidth();row(i);save();return 0;
        }
        if(id==cancelId){cancelTransfer(j);return 0;}
        if(id==detailsId){showTransfer(j);return 0;}
        if(id==openId && j.state==State::complete){
            if(GetFileAttributesW(j.path.c_str())==INVALID_FILE_ATTRIBUTES ||
               (INT_PTR)ShellExecuteW(hwnd,L"open",j.path.c_str(),nullptr,nullptr,SW_SHOWNORMAL)<=32)
                SetWindowTextW(detail,L"Could not open the file.");
            return 0;
        }
        if(id==folderId){
            if(GetFileAttributesW(j.path.c_str())==INVALID_FILE_ATTRIBUTES){
                wstring folder=j.path.substr(0,j.path.find_last_of(L"\\/")+1);
                if((INT_PTR)ShellExecuteW(hwnd,L"open",folder.c_str(),nullptr,nullptr,SW_SHOWNORMAL)<=32)
                    SetWindowTextW(detail,L"Could not open folder.");
                return 0;
            }
            wstring args=L"/select,\""+j.path+L"\"";
            if((INT_PTR)ShellExecuteW(hwnd,L"open",L"explorer.exe",args.c_str(),nullptr,SW_SHOWNORMAL)<=32)
                SetWindowTextW(detail,L"Could not open File Explorer.");
            return 0;
        }
        if(id==pauseId){
            if(j.state==State::queued)j.state=State::paused;
            else if(j.running())j.requestPause();
        } else if(id==resumeId && (j.state==State::paused || j.state==State::failed)){j.state=State::queued;pump();}
        else return 0;
        row(i);actions();save();return 0;
    }
    case connectionMsg:{
        auto active=reinterpret_cast<Job*>(wp);
        if(indexOf(active)<0 || !active->running())return 0;
        auto event=reinterpret_cast<ConnectionUpdate*>(lp);
        size_t index=active->attemptBase+event->id-1;
        if(index>=active->connections.size())active->connections.resize(index+1);
        active->connections[index]={event->bytes,event->state,event->assigned};
        return 0;
    }
    case progressMsg:{
        auto active=reinterpret_cast<Job*>(wp);
        if(indexOf(active)<0 || !active->running())return 0;
        auto& j=*active;auto p=(Progress*)lp;DWORD now=GetTickCount();
        if(j.samples.empty() || now-j.sampled>=200){
            if(!j.samples.empty() && p->network<j.samples.back().second)j.samples.clear();
            if(!j.samples.empty() && p->network>j.samples.back().second)j.lastData=now;
            j.samples.emplace_back(now,p->network);
            while(j.samples.size()>1 && now-j.samples[1].first>=4000)j.samples.pop_front();
            DWORD elapsed=now-j.samples.front().first;
            j.speed=elapsed>=800?1000.0*(p->network-j.samples.front().second)/elapsed:0;
            j.sampled=now;
        }
        j.estimated=p->estimated;j.finishing=p->finishing;
        j.received=p->bytes;j.total=p->total;row(indexOf(active));return 0;
    }
    case doneMsg:{
        auto finished=reinterpret_cast<Job*>(wp);
        if(indexOf(finished)<0 || !finished->running())return 0;
        auto r=(Result*)lp;finished->state=r->state;finished->error=r->error;finished->speed=0;
        for(auto& c:finished->connections)if(c.state==L"Receiving" || c.state==L"Connecting"){
            c.state=stateName(finished->state);c.dirty=true;
        }
        finished->finishing=false;
        if(finished->state==State::complete){finished->estimated=false;finished->total=finished->received=fileSize(finished->path);}
        if(finished->pendingRemoval!=Removal::ask)finishRemoval(*finished,finished->pendingRemoval);
        else if(finished->cancelling && finished->state!=State::complete)cancelTransfer(*finished);
        else{
            finished->cancelling=false;row(indexOf(finished));actions();save();
            if(!closing && finished->state==State::complete)showComplete(*finished);
        }
        if(closing){if(!runningCount())DestroyWindow(hwnd);}else pump();return 0;
    }
    case WM_COPYDATA:{
        auto data=reinterpret_cast<const COPYDATASTRUCT*>(lp);
        if(closing || !data || (data->dwData!=0x56494431 && data->dwData!=0x46494c31 && data->dwData!=0x51525931 &&
           data->dwData!=0x4D454431 && data->dwData!=0x4D515231) || !data->lpData ||
           data->cbData<4 || data->cbData>24002 || data->cbData%2)return FALSE;
        auto chars=static_cast<const wchar_t*>(data->lpData);
        wstring url(chars,data->cbData/2);
        if(url.back()!=0)return FALSE;
        url.pop_back();
        wstring title;
        if(data->dwData==0x56494431 || data->dwData==0x4D454431){
            auto marker=url.rfind(L"\nTITLE=");
            if(marker!=wstring::npos){
                title=safeTitle(url.substr(marker+7));
                url.resize(marker);
            }
        }
        if(data->dwData==0x4D454431 || data->dwData==0x4D515231){
            wstring ref;
            auto separator=url.find(L'\n');
            if(separator!=wstring::npos){ref=url.substr(separator+1);url.resize(separator);}
            if(!validStreamUrl(url) || !validReferrer(ref))return FALSE;
            if(data->dwData==0x4D515231)return previewSize(url,wp,true,ref);
            auto host=url.substr(url.find(L"://")+3);
            host=host.substr(0,std::min<size_t>(60,host.find_first_of(L"/?#")));
            for(auto& c:host)if(wcschr(L"<>:\"/\\|?*",c))c=L'_';
            return promptDownload(url,L"Video - "+host+L".mp4",false,L"",false,wp,true,ref,title);
        }
        if(data->dwData==0x51525931)return previewSize(url,wp);
        if(data->dwData==0x46494c31)return url.find(L'\0')==wstring::npos ? captureFile(url) : FALSE;
        auto split=url.find(L'\n');
        if(split!=wstring::npos && url.find(L'\0')==wstring::npos){
            wstring page=url.substr(0,split),direct=url.substr(split+1),id=instagramId(page);
            if(id.empty() || direct.find(L"https://")!=0 || direct.find_first_of(L"\r\n")!=wstring::npos)return FALSE;
            return promptDownload(page,L"Instagram - "+id+L".mp4",false,direct,false,wp,false,L"",title);
        }
        if(url.find(L'\0')!=wstring::npos || url.find_first_of(L"\r\n")!=wstring::npos ||
           (url.find(L"https://")!=0 && url.find(L"http://")!=0))return FALSE;
        wstring instagram=instagramId(url);
        if(!instagram.empty())return promptDownload(url,L"Instagram - "+instagram+L".mp4",false,L"",false,wp,false,L"",title);
        auto clean=url.substr(0,url.find_first_of(L"?#"));
        if(youtubeWatch(url))clean=L"https://www.youtube.com/YouTube-"+url.substr(url.size()-11)+L".mp4";
        auto slash=clean.find_last_of(L'/');
        if(slash<clean.find(L"://")+3)return FALSE;
        wstring base=clean.substr(slash+1);
        auto dot=base.find_last_of(L'.');
        if(dot==wstring::npos)return FALSE;
        wstring ext=base.substr(dot);
        if(!_wcsicmp(ext.c_str(),L".jpg") || !_wcsicmp(ext.c_str(),L".jpeg") ||
           !_wcsicmp(ext.c_str(),L".png") || !_wcsicmp(ext.c_str(),L".webp")){
            wstring photo=base.substr(0,std::min<size_t>(dot,72));
            for(auto& c:photo)if(c<32 || wcschr(L"<>:\"/\\|?*",c))c=L'_';
            return promptDownload(url,L"Photo - "+photo+ext,false,L"",false,0,false,L"",title);
        }
        if(_wcsicmp(ext.c_str(),L".mp4") && _wcsicmp(ext.c_str(),L".webm"))return FALSE;
        wstring stem=L"Video - "+base.substr(0,std::min<size_t>(dot,72));
        for(auto& c:stem)if(c<32 || wcschr(L"<>:\"/\\|?*",c))c=L'_';
        return promptDownload(url,stem+ext,false,L"",false,wp,false,L"",title);
    }
    case WM_QUERYENDSESSION:return TRUE;
    case WM_ENDSESSION:
        if(wp){
            closing=true;
            pauseAll();
            save();
        }
        return 0;
    case WM_CLOSE:
        ShowWindow(hwnd,trayReady?SW_HIDE:SW_MINIMIZE);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd,10);
        Shell_NotifyIconW(NIM_DELETE,&tray);
        PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
}
int WINAPI WinMain(HINSTANCE instance,HINSTANCE,LPSTR args,int show) {
    bool popup=lstrcmpA(args,"--popup")==0;
    HANDLE guard=CreateMutexW(nullptr,FALSE,L"Local\\DownloadManagerLibraryV3");
    if(GetLastError()==ERROR_ALREADY_EXISTS){HWND prev=FindWindowW(L"DownloadManagerLibrary",nullptr);if(prev && !popup){DWORD pid=0;GetWindowThreadProcessId(prev,&pid);AllowSetForegroundWindow(pid);PostMessageW(prev,showManagerMsg,0,0);}return 0;}
    taskbarCreated=RegisterWindowMessageW(L"TaskbarCreated");
    InitCommonControls();initHistory();
    font=CreateFontW(-16,0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
    uiText=CreateFontW(-15,0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
    uiStrong=CreateFontW(-14,0,0,0,FW_SEMIBOLD,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
    uiIcon=CreateFontW(-15,0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe MDL2 Assets");
    isLight=!history.empty() && GetPrivateProfileIntW(L"Dashboard",L"Theme",0,settingsPath().c_str())==1;
    WNDCLASSW wc{};wc.hInstance=instance;wc.lpfnWndProc=proc;wc.lpszClassName=L"DownloadManagerLibrary";wc.hCursor=LoadCursor(nullptr,IDC_ARROW);
    wc.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(1));
    RegisterClassW(&wc);
    WNDCLASSW transfer=wc;transfer.lpfnWndProc=transferProc;transfer.lpszClassName=L"DownloadTransfer";transfer.hbrBackground=(HBRUSH)(COLOR_BTNFACE+1);RegisterClassW(&transfer);
    HWND h=CreateWindowW(wc.lpszClassName,L"Download Manager",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,1190,710,nullptr,nullptr,instance,nullptr);
    if(!h)return 1;
    installTray(h);
    if(!popup)ShowWindow(h,show);MSG m;
    while(GetMessageW(&m,nullptr,0,0)>0){
        if(m.message==WM_KEYDOWN && GetAncestor(m.hwnd,GA_ROOT)==h && IsWindowEnabled(h)){
            if((GetKeyState(VK_CONTROL)&0x8000) && (m.wParam=='N' || m.wParam=='F')){
                if(!(m.lParam&(1L<<30)))SendMessageW(h,WM_COMMAND,m.wParam=='N'?addId:findId,0);
                continue;
            }
            if(m.wParam==VK_ESCAPE && (m.hwnd==searchBox || !query.empty())){
                SetWindowTextW(searchBox,L"");SetFocus(list);continue;
            }
            if(m.wParam==VK_RETURN && m.hwnd==searchBox){
                SetFocus(list);if(!visibleJobs.empty())selectRow(*visibleJobs.front());continue;
            }
            if(m.wParam==VK_RETURN && m.hwnd==list){SendMessageW(h,WM_COMMAND,detailsId,0);continue;}
        }
        if(m.hwnd==list && m.message==WM_KEYDOWN && m.wParam==VK_DELETE){
            // One physical press removes at most one entry, even with a saved choice.
            if(!(m.lParam&(1L<<30)))SendMessageW(h,WM_COMMAND,removeId,0);
            continue;
        }
        HWND root=GetAncestor(m.hwnd,GA_ROOT);
        HWND dialog=root && GetPropW(root,L"DMCompletion")?root:h;
        if(!IsDialogMessageW(dialog,&m)){TranslateMessage(&m);DispatchMessageW(&m);}
    }
    DeleteObject(uiText);DeleteObject(uiStrong);DeleteObject(uiIcon);
    for(auto& entry:icons)if(entry.second)DestroyIcon(entry.second);
    DeleteObject(font);DeleteObject(background);DeleteObject(field);CloseHandle(guard);return 0;
}
















