#define UNICODE
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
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
#include <set>
#include "download.h"
#include "number_text.h"
#include <oleauto.h>
#include <wincrypt.h>
#include "engine_pool.h"
#include "http_retry.h"

using std::wstring;
namespace {
constexpr UINT progressMsg=WM_APP+1, doneMsg=WM_APP+2;
enum { addId=101,pauseId,resumeId,removeId,folderId,openId,detailsId,cancelId,themeId,resetDeleteId,redownloadId,
       pauseAllId,resumeAllId,clearDoneId,priorityId,findId,shortcutsId,newestId,refreshId,settingsId,schedulerId,queueViewId,batchId,
       browserSetupId, browserDisconnectId,
       tasksMenu=160,fileMenu,downloadsMenu,viewMenu,helpMenu,
       allTab=180,activeTab,queuedTab,pausedTab,completeTab,failedTab,videoTab,documentTab,archiveTab,programTab,moreId };
enum class Removal { ask, entry, file, permanent };
enum { priorityLowId=2100,priorityNormalId,priorityHighId,priorityAutoId };
const wchar_t* const priorities[]={L"Low",L"Normal",L"High"};
enum class State { queued, waiting, downloading, pausing, paused, complete, failed, cancelling, cancelled };
bool resumableState(State state){return state==State::paused || state==State::waiting;}
bool retryable(State state){return state==State::failed || state==State::cancelled;}
bool activeTransfer(State state){return state==State::queued || state==State::downloading;}
struct Connection {long long bytes=0; wstring state;long long assigned=-1;DownloadSpan span;};
struct ManifestProbe {
    wstring url,ref;
    std::vector<DWORD> sizes;
    std::atomic<bool> stop{false};
};
struct PreparedVideo {
    bool resumeSnapshot=false;
    std::shared_ptr<ManifestProbe> manifest;
    wstring title;
    std::vector<DWORD> sizes;
    bool parsed=false;
    HANDLE process=nullptr, group=nullptr;
    DWORD created=GetTickCount();
    wstring path;
    ~PreparedVideo(){
        if(manifest)manifest->stop=true;
        if(group)CloseHandle(group);
        if(process){if(!manifest)WaitForSingleObject(process,2000);CloseHandle(process);}
        if(!path.empty())DeleteFileW(path.c_str());
    }
};
struct Source {
    wstring url;
    bool redirect=false; // Original file request, never a referring HTML page.
};
enum class CompletionAction { prompt, folder, silent };
struct Artwork {
    wstring path;
    HWND owner;
    HBITMAP image=nullptr;
    HICON icon=nullptr;
    bool painted=false;
    std::atomic<bool> ready{false};
    ~Artwork(){if(image)DeleteObject(image);if(icon)DestroyIcon(icon);}
};
struct Progress { long long bytes,total,network;bool estimated,finishing;int segmentsDone,segmentsTotal; };
// Worker-owned snapshots. At most one UI wakeup is pending per job.
// All strings and counters are copied before the worker can reuse them.
struct TransferUpdates {
    CRITICAL_SECTION lock;
    std::map<int,Connection> connections;
    Progress progress{};
    bool hasProgress=false,posted=false;
    TransferUpdates(){InitializeCriticalSection(&lock);}
    ~TransferUpdates(){DeleteCriticalSection(&lock);}
    struct Guard {
        CRITICAL_SECTION& lock;
        explicit Guard(TransferUpdates& u):lock(u.lock){EnterCriticalSection(&lock);}
        ~Guard(){LeaveCriticalSection(&lock);}
    };
};
struct Job {
    TransferUpdates updates;
    Source source;
    bool redownloading=false,refreshed=false,needsLink=false;
    std::atomic<bool> resolving{false};
    int viewIndex=-1; // UI thread only. A hidden transfer has no ListView row.
    std::atomic<bool> stop{false};
    int priority=1;
    bool automatic=false,scheduled=false,returnToQueue=false,resumeToQueue=false;
    unsigned batch=0;
    CompletionAction onComplete=CompletionAction::prompt;
    std::atomic<int> resumable{-1};
    LONG limit=0,share=0;
    // Preserve the user's cap even when the automatic balancer removes
    // its share restriction. Both download engines read the same rate.
    void setShare(LONG value){
        share=value;
        rate.store(!limit?share:!share?limit:std::min(limit,share));
    }
    DWORD lastData=0;
    std::atomic<LONG> rate{0}; // bytes/s, zero means unrestricted
    // All ranges share this job's budget. The UI never waits on the gate.
    CRITICAL_SECTION gate;
    DWORD tick=0;
    double debt=0;
    Job(){InitializeCriticalSection(&gate);}
    std::shared_ptr<Artwork> artwork;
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
    wstring browserTracks;
    std::shared_ptr<PreparedVideo> preparation;
    std::vector<Connection> connections;
    size_t attemptBase=0;
    HWND progressWindow=nullptr;
    bool cancelling=false,legacyMedia=false;
    unsigned cleanupRetries=0;
    Removal pendingRemoval=Removal::ask;
    bool estimated=false,finishing=false;
    wstring url,path,error,description;
    State state=State::queued;
    bool running() const {return state==State::downloading || state==State::pausing || state==State::cancelling;}
    void requestPause(){scheduled=false;returnToQueue=false;if(state!=State::cancelling)state=State::pausing;stop.store(true);}
    void pauseByUser(){
        resumeToQueue=scheduled || state==State::waiting;
        if(state==State::downloading)requestPause();
        else{state=State::paused;scheduled=false;}
    }
    long long received=0,total=-1;
    int segmentsDone=0,segmentsTotal=0;
    double speed=0;
    DWORD sampled=0;
    bool rowPending=false;
    bool reconnecting=false;
    std::deque<std::pair<DWORD,long long>> samples;
};
struct Result { State state; wstring error,replacement; bool needsLink=false; };
std::vector<std::unique_ptr<Job>> jobs;
constexpr size_t maxDownloads=10;
#include "bandwidth.h"
// Only the UI thread changes the queue. Running jobs stay alive until doneMsg.
size_t runningCount(){
    return std::count_if(jobs.begin(),jobs.end(),[](const std::unique_ptr<Job>& j){return j->running();});
}
bool pauseAll(){
    bool pending=false;
    for(auto& job:jobs)if(job->running()){
        if(job->state==State::downloading)job->requestPause();
        pending=true;
    }
    return pending;
}
HWND window,list,searchBox,detail,emptyList,summary,themeButton,totalSpeed;
HFONT dialogTitle,largeTitle,font,uiText,uiStrong,uiIcon,transferFont;
HBRUSH background,field;
bool closing=false;
constexpr UINT trayMsg=WM_APP+4,showManagerMsg=WM_APP+5;
UINT taskbarCreated=0;
NOTIFYICONDATAW tray{};
HICON leapIcon(bool compact){
    const int size=GetSystemMetrics(compact?SM_CXSMICON:SM_CXICON);
    return (HICON)LoadImageW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1),
                            IMAGE_ICON,size,size,LR_SHARED);
}
void setLeapIcons(HWND h){
    SendMessageW(h,WM_SETICON,ICON_SMALL,(LPARAM)leapIcon(true));
    SendMessageW(h,WM_SETICON,ICON_BIG,(LPARAM)leapIcon(false));
}
bool trayReady=false;
std::vector<HWND> prompts;
void closeOverlayPrompts();
void installTray(HWND h){
    tray.cbSize=sizeof(tray);
    tray.hWnd=h;tray.uID=1;
    tray.uFlags=NIF_ICON|NIF_MESSAGE|NIF_TIP;
    tray.uCallbackMessage=trayMsg;
    tray.hIcon=leapIcon(true);
    lstrcpyW(tray.szTip,L"Flash Download Manager");
    trayReady=Shell_NotifyIconW(NIM_ADD,&tray) || Shell_NotifyIconW(NIM_MODIFY,&tray);
    if(trayReady)KillTimer(h,10);
    else SetTimer(h,10,3000,nullptr);
}
void showManager(HWND h){
    if(closing)return;
    ShowWindow(h,IsIconic(h)?SW_RESTORE:SW_SHOW);
    SetForegroundWindow(h);
}
struct MenuEntry {
    const wchar_t* label;
    const wchar_t* key;
};
void menuSurface(HMENU menu){
    MENUINFO info{};info.cbSize=sizeof(info);info.fMask=MIM_BACKGROUND|MIM_APPLYTOSUBMENUS;
    info.hbrBack=field;SetMenuInfo(menu,&info);
}
void trayMenu(HWND h){
    POINT pt{};GetCursorPos(&pt);
    HMENU menu=CreatePopupMenu();
    MenuEntry items[]={{L"Open Flash Download Manager",nullptr},{nullptr,nullptr},{L"Exit Flash Download Manager",nullptr}};
    AppendMenuW(menu,MF_OWNERDRAW,1,(LPCWSTR)&items[0]);
    SetMenuDefaultItem(menu,1,FALSE);
    AppendMenuW(menu,MF_OWNERDRAW|MF_GRAYED,0,(LPCWSTR)&items[1]);
    AppendMenuW(menu,MF_OWNERDRAW,2,(LPCWSTR)&items[2]);
    menuSurface(menu);
    SetForegroundWindow(h);
    UINT id=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,h,nullptr);
    DestroyMenu(menu);
    PostMessageW(h,WM_NULL,0,0);
    if(id==1)showManager(h);
    if(id!=2 || closing)return;
    closing=true;
    closeOverlayPrompts();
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
    case State::cancelling:return L"Cancelling";
    case State::waiting:return L"Queued (manual)";
    case State::cancelled:return L"Cancelled";
    case State::complete:return L"Completed"; default:return L"Failed";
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
bool save() {
    wstring tmp=history+L".tmp";
    FILE* f=history.empty()?nullptr:_wfopen(tmp.c_str(),L"wb");
    bool ok=f!=nullptr;
    if(f) {
        for(auto& j:jobs) {
            // Keep the legacy record length. The upper half of the flags
            // stores the batch ID, with zero reserved for individual jobs.
            bool waiting=j->state==State::waiting || (j->scheduled && j->state==State::queued)
                         || (j->returnToQueue && j->state==State::pausing);
            unsigned complete=(j->batch<<16)+(j->resumeToQueue?16384:0)
                +(j->resolution?4:2)+int(j->state==State::complete)+(j->stream?8:0)+(j->referrer.empty()?0:16)
                +(j->automatic?8192:0)+(j->priority==0?32:j->priority==2?64:0)
                +(j->source.url.empty()?0:128)+(j->source.redirect?256:0)+(j->redownloading?512:0)
                +(j->state==State::cancelled?1024:j->state==State::failed?2048:waiting?4096:0);
            ok=ok && writeText(f,j->url) && writeText(f,j->path)
                && fwrite(&complete,sizeof(complete),1,f)==1 && writeText(f,j->description);
            if(!j->referrer.empty())ok=ok && writeText(f,j->referrer);
            if(j->resolution)ok=ok && fwrite(&j->resolution,sizeof(DWORD),1,f)==1;
            if(!j->source.url.empty())ok=ok && writeText(f,j->source.url);
        }
        if(ok)ok=fflush(f)==0 && _commit(_fileno(f))==0;
        ok=fclose(f)==0 && ok;
    }
    ok=ok && MoveFileExW(tmp.c_str(),history.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
    if(!ok)SetWindowTextW(detail,L"Could not save download history.");
    return ok;
}
long long fileSize(const wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if(!GetFileAttributesExW(path.c_str(),GetFileExInfoStandard,&a))return 0;
    return (static_cast<long long>(a.nFileSizeHigh)<<32)+a.nFileSizeLow;
}
bool mediaJob(const Job&);
long long savedMediaBytes(const Job&);
void load() {
    FILE* f=_wfopen(history.c_str(),L"rb"); if(!f)return;
    while(true) {
        std::unique_ptr<Job> j(new Job); unsigned complete;
        if(!readText(f,j->url)||!readText(f,j->path)||fread(&complete,sizeof(complete),1,f)!=1)break;
        j->batch=complete>>16;
        j->resumeToQueue=(complete&16384)!=0;
        j->automatic=(complete&8192)!=0;
        j->priority=(complete&64)?2:(complete&32)?0:1;
        bool hasReferrer=(complete&16)!=0;
        bool hasSource=(complete&128)!=0;
        j->source.redirect=hasSource && (complete&256)!=0;
        j->redownloading=(complete&512)!=0;
        j->stream=(complete&8)!=0;
        State stopped=(complete&1024)?State::cancelled:(complete&2048)?State::failed:(complete&4096)?State::waiting:State::paused;
        complete &= 7;
        if(complete>=2 && !readText(f,j->description))break;
        if(hasReferrer && !readText(f,j->referrer))break;
        if(complete>=4 && fread(&j->resolution,sizeof(DWORD),1,f)!=1)break;
        if(hasSource && !readText(f,j->source.url))break;
        complete &= 1;
        j->legacyMedia=!complete && mediaJob(*j) && GetFileAttributesW((j->path+L".part").c_str())!=INVALID_FILE_ATTRIBUTES;
        // Restoring history never authorizes a transfer, even after a crash.
        j->state=complete?State::complete:stopped;
        if(j->state==State::cancelled){
            j->legacyMedia=false;j->resumable.store(0);
            jobs.push_back(std::move(j));
            continue;
        }
        j->received=fileSize(complete?j->path:j->path+L".part");
        if(!complete && !mediaJob(*j))j->received=savedDirectBytes(j->path,j->received);
        if(!complete && mediaJob(*j) && !j->legacyMedia){
            j->received=savedMediaBytes(*j);
        }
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
bool changingSelection=false;
std::vector<Job*> selection(){
    std::vector<Job*> out;
    for(int i=ListView_GetNextItem(list,-1,LVNI_SELECTED);i>=0;i=ListView_GetNextItem(list,i,LVNI_SELECTED))
        if(size_t(i)<visibleJobs.size())out.push_back(visibleJobs[i]);
    return out;
}
void actions();
void selectRange(int anchor,int end){
    int n=int(visibleJobs.size());
    if(anchor<0 || end<0 || end>=n || anchor>=n)return;
    int lo=std::min(anchor,end),hi=std::max(anchor,end);
    changingSelection=true;
    if(lo==0 && hi==n-1){ListView_SetItemState(list,-1,LVIS_SELECTED,LVIS_SELECTED);}
    else for(int i=0;i<n;++i){
        UINT want=i>=lo && i<=hi?LVIS_SELECTED:0;
        if(ListView_GetItemState(list,i,LVIS_SELECTED)!=want)
            ListView_SetItemState(list,i,want,LVIS_SELECTED);
    }
    ListView_SetItemState(list,end,LVIS_FOCUSED,LVIS_FOCUSED);
    ListView_SetSelectionMark(list,anchor);
    changingSelection=false;actions();
}
// Keep native Ctrl/Shift clicks and empty-space marquee selection. A plain
// drag starting on a row selects the entire range, even across scrolls.
WNDPROC originalListProc=nullptr;
constexpr int rowActionsColumn=9;
int rowAction(const Job& j){
    if(j.cancelling || j.finishing)return detailsId;
    if(j.state==State::complete)return folderId;
    if(activeTransfer(j.state))return pauseId;
    if(resumableState(j.state) || j.state==State::failed)return resumeId;
    return detailsId;
}
LRESULT CALLBACK selectionProc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    static Job* anchor=nullptr;
    static Job* last=nullptr;
    static POINT origin{};
    static bool dragging=false;
    constexpr UINT scrollTimer=731;
    if(msg==WM_LBUTTONDBLCLK){
        LVHITTESTINFO hit{};hit.pt={short(LOWORD(lp)),short(HIWORD(lp))};
        int i=ListView_SubItemHitTest(h,&hit);
        if(i>=0 && size_t(i)<visibleJobs.size()){
            if(hit.iSubItem==rowActionsColumn)return 0;
            NMITEMACTIVATE event{};
            event.hdr.hwndFrom=h;event.hdr.idFrom=GetDlgCtrlID(h);event.hdr.code=NM_DBLCLK;
            event.iItem=i;event.iSubItem=hit.iSubItem;event.ptAction=hit.pt;
            SendMessageW(window,WM_NOTIFY,event.hdr.idFrom,(LPARAM)&event);
        }
        return 0;
    }
    if(msg==WM_LBUTTONDOWN && !(wp&(MK_CONTROL|MK_SHIFT))){
        LVHITTESTINFO hit{};hit.pt={short(LOWORD(lp)),short(HIWORD(lp))};
        int i=ListView_SubItemHitTest(h,&hit);
        if(i>=0 && size_t(i)<visibleJobs.size()){
            RECT rowBox{};
            if(hit.iSubItem==rowActionsColumn && ListView_GetSubItemRect(h,i,rowActionsColumn,LVIR_BOUNDS,&rowBox)){
                Job* target=visibleJobs[i];
                SetFocus(h);
                if(hit.pt.x>=rowBox.right-34){
                    POINT screen=hit.pt;ClientToScreen(h,&screen);
                    SendMessageW(window,WM_CONTEXTMENU,(WPARAM)h,MAKELPARAM(screen.x,screen.y));
                }else{
                    selectRange(i,i);
                    SendMessageW(window,WM_APP+8,rowAction(*target),(LPARAM)target);
                }
                return 0;
            }
            if(hit.iSubItem==0 && ListView_GetItemRect(h,i,&rowBox,LVIR_BOUNDS) && hit.pt.x-rowBox.left<34){
                SetFocus(h);
                auto selected=ListView_GetItemState(h,i,LVIS_SELECTED);
                ListView_SetItemState(h,i,LVIS_FOCUSED|(selected?0:LVIS_SELECTED),LVIS_SELECTED|LVIS_FOCUSED);
                return 0;
            }
            SetFocus(h);SetCapture(h);
            origin=hit.pt;anchor=last=visibleJobs[i];dragging=false;
            selectRange(i,i);return 0;
        }
    }
    if(anchor && (msg==WM_CAPTURECHANGED || msg==WM_LBUTTONUP || msg==WM_CANCELMODE)){
        anchor=last=nullptr;KillTimer(h,scrollTimer);
        if(GetCapture()==h && msg!=WM_CAPTURECHANGED)ReleaseCapture();
        if(msg==WM_LBUTTONUP)return 0;
    }
    if(anchor && (msg==WM_MOUSEMOVE || (msg==WM_TIMER && wp==scrollTimer))){
        if(indexOf(anchor)<0 || anchor->viewIndex<0 || !(GetKeyState(VK_LBUTTON)&0x8000)){
            ReleaseCapture();return 0;
        }
        POINT pt{};GetCursorPos(&pt);ScreenToClient(h,&pt);
        if(!dragging){
            if(abs(pt.y-origin.y)<GetSystemMetrics(SM_CYDRAG) && abs(pt.x-origin.x)<GetSystemMetrics(SM_CXDRAG))return 0;
            dragging=true;SetTimer(h,scrollTimer,65,nullptr);
        }
        RECT client{},top{};GetClientRect(h,&client);
        int first=ListView_GetTopIndex(h);
        if(!ListView_GetItemRect(h,first,&top,LVIR_BOUNDS) || top.bottom<=top.top)return 0;
        int lastVisible=std::min(int(visibleJobs.size())-1,first+std::max(1,ListView_GetCountPerPage(h))-1);
        int end=pt.y<top.top?std::max(0,first-1):
            pt.y>=client.bottom?std::min(int(visibleJobs.size())-1,lastVisible+1):
            std::min(int(visibleJobs.size())-1,first+int((pt.y-top.top)/(top.bottom-top.top)));
        if(msg==WM_TIMER && (pt.y<top.top || pt.y>=client.bottom))ListView_EnsureVisible(h,end,FALSE);
        if(last!=visibleJobs[end]){
            last=visibleJobs[end];selectRange(anchor->viewIndex,end);
        }
        return 0;
    }
    if(msg==WM_NCDESTROY)SetWindowLongPtrW(h,GWLP_WNDPROC,(LONG_PTR)originalListProc);
    return CallWindowProcW(originalListProc,h,msg,wp,lp);
}
int selected(){
    int item=ListView_GetNextItem(list,-1,LVNI_SELECTED|LVNI_FOCUSED);
    if(item<0)item=ListView_GetNextItem(list,-1,LVNI_SELECTED);
    return item>=0 && size_t(item)<visibleJobs.size()?indexOf(visibleJobs[item]):-1;
}
int tabFor(State state){
    switch(state){
    case State::waiting:case State::queued:return queuedTab;
    case State::paused:return pausedTab;
    case State::complete:return completeTab;
    case State::cancelled:case State::failed:return failedTab;
    default:return activeTab;
    }
}
wstring lowerCase(wstring s){
    if(!s.empty())CharLowerBuffW(&s[0],s.size());
    return s;
}
int fileGroup(const wstring& path){
    auto i=path.find_last_of(L'.');
    if(i==wstring::npos || path.size()-i>10)return 0;
    auto ext=L"|"+lowerCase(path.substr(i+1))+L"|";
    const wchar_t* groups[]={L"|mp4|mov|mkv|avi|webm|flv|m4v|wmv|mpeg|mpg|ts|ogv|3gp|",
        L"|doc|docx|pdf|xls|xlsx|ppt|pptx|csv|txt|md|rtf|epub|odt|",
        L"|zip|7z|rar|tar|gz|bz2|xz|iso|tgz|zst|",
        L"|exe|msi|msix|msixbundle|appx|apk|dmg|deb|rpm|"};
    for(int k=0;k<4;k++)if(wcsstr(groups[k],ext.c_str()))return videoTab+k;
    return 0;
}
bool matches(const Job& j){
    return (currentTab==allTab || currentTab==tabFor(j.state) || (currentTab>=videoTab && fileGroup(j.path)==currentTab)) &&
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
    if(rebuilding || changingSelection)return;
    if(visibleJobs.empty()){
        SetWindowTextW(emptyList,jobs.empty()?L"Use Add URL or press Ctrl+N to start a download.":L"No downloads match these filters.");
        ShowWindow(emptyList,SW_SHOW);
    }else ShowWindow(emptyList,SW_HIDE);
    int i=selected();
    Job* j=i>=0?jobs[i].get():nullptr;
    auto enable=[](int id,bool enabled){EnableWindow(GetDlgItem(window,id),enabled);};
    enable(pauseId,j && (j->state==State::downloading || j->state==State::queued));
    enable(resumeId,j && (resumableState(j->state) || retryable(j->state)));
    enable(folderId,j!=nullptr);enable(detailsId,j!=nullptr);
    enable(removeId,j && !j->cancelling);
    enable(redownloadId,j && !j->cancelling && !j->url.empty());
    enable(priorityId,j && !j->cancelling && j->state!=State::complete);
    if(ListView_GetSelectedCount(list)>1){
        auto picked=selection();
        bool pause=false,resume=false,remove=false,priority=false;
        for(auto p:picked)if(!p->cancelling){
            pause|=activeTransfer(p->state);
            resume|=resumableState(p->state) || retryable(p->state);
            priority|=p->state!=State::complete;remove=true;
        }
        enable(pauseId,pause);enable(resumeId,resume);enable(removeId,remove);enable(priorityId,priority);
        std::wostringstream count;count<<picked.size()<<L" downloads selected";
        SetWindowTextW(detail,count.str().c_str());
    }else SetWindowTextW(detail,j?(j->error.empty()?j->path:j->error).c_str():L"");
    int counts[failedTab-allTab+1]={};
    counts[0]=jobs.size();
    bool canPause=false;
    for(auto& item:jobs){
        ++counts[tabFor(item->state)-allTab];
        if(item->state==State::downloading || item->state==State::queued)canPause=true;
    }
    enable(pauseAllId,canPause);enable(resumeAllId,counts[pausedTab-allTab]>0);
    enable(clearDoneId,counts[completeTab-allTab]>0);
    const wchar_t* names[]={L"All Downloads",L"Active",L"Queued",L"Paused",L"Completed",L"Failed"};
    for(int k=0;k<=failedTab-allTab;++k){
        std::wostringstream caption;caption<<names[k]<<L"  "<<counts[k];
        HWND tab=GetDlgItem(window,allTab+k);
        if(value(tab)!=caption.str())SetWindowTextW(tab,caption.str().c_str());
    }
    std::wostringstream line;line<<visibleJobs.size()<<L" of "<<jobs.size()<<L" shown   \u00b7   "<<runningCount()<<L" active";
    if(value(summary)!=line.str())SetWindowTextW(summary,line.str().c_str());
}
int percentOf(const Job& j){
    if(j.state==State::complete)return 100;
    if(j.total<=0)return j.segmentsTotal?std::min(99,100*j.segmentsDone/j.segmentsTotal):0;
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
    std::wostringstream percent; if(j.total>0 || j.segmentsTotal)percent<<percentOf(j)<<L"%";
    wstring pct=j.state==State::complete?L"100%":(j.total>0 || j.segmentsTotal)?percent.str():L"\u2014";
    wstring cells[]={nameOf(j.path),j.cancelling?L"Cancelling":j.finishing?L"Finalizing":
        j.state==State::downloading && j.reconnecting?L"Resuming":stateName(j.state),pct,units(j.received),
        totalText(j),j.state==State::downloading && !j.finishing?units(j.speed)+L"/s":L"\u2014",j.automatic?wstring(L"Auto ")+priorities[j.priority]:wstring(priorities[j.priority]),timeLeft(j),j.description};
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
    selectRange(j.viewIndex,j.viewIndex);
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
    for(int id=allTab;id<=programTab;++id)InvalidateRect(GetDlgItem(window,id),nullptr,FALSE);
    rebuilding=false;actions();
}
#include "transfer_updates.h"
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
    DWORD n=GetModuleFileNameW(nullptr,module,MAX_PATH);
    if(!n || n>=MAX_PATH)throw std::runtime_error("Extract Flash to a shorter folder path.");
    wstring path(module);return path.substr(0,path.find_last_of(L'\\')+1);
}
wstring mediaExecutable(){
    wstring dir=programDirectory()+L"AppFiles\\",fast=dir+L"media-runtime\\yt-dlp.exe";
    return GetFileAttributesW(fast.c_str())!=INVALID_FILE_ATTRIBUTES?fast:dir+L"yt-dlp.exe";
}
bool regularFile(const wstring& file){
    DWORD flags=GetFileAttributesW(file.c_str());
    return flags!=INVALID_FILE_ATTRIBUTES && !(flags&FILE_ATTRIBUTE_DIRECTORY);
}
wstring mediaTool(const wchar_t* name){
    auto local=programDirectory()+L"AppFiles\\tools\\"+name;
    if(regularFile(local))return local;
    wchar_t paths[32768],exe[MAX_PATH];
    DWORD n=GetEnvironmentVariableW(L"PATH",paths,32768);
    if(!n || n>=32768)return {};
    n=SearchPathW(paths,name,nullptr,MAX_PATH,exe,nullptr);
    return n && n<MAX_PATH?exe:L"";
}
wstring mediaOptions(){
    auto dir=programDirectory()+L"AppFiles\\tools";
    auto node=dir+L"\\node.exe";
    wstring options=regularFile(node)?L"--js-runtimes \"node:"+node+L"\"":L"--js-runtimes node";
    if(regularFile(dir+L"\\ffmpeg.exe") && regularFile(dir+L"\\ffprobe.exe"))
        options+=L" --ffmpeg-location \""+dir+L"\"";
    return options;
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
#include "manifest.h"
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
unsigned __stdcall probeManifest(void* ptr){
    std::unique_ptr<std::shared_ptr<ManifestProbe>> owner(static_cast<std::shared_ptr<ManifestProbe>*>(ptr));
    auto& probe=**owner;
    try{
        adaptive::Reader reader{probe.ref,[&]{return probe.stop.load();}};
        probe.sizes=adaptive::parse(probe.url,reader,0,true).sizes;
        return 0;
    }catch(...){return 1;}
}
std::shared_ptr<PreparedVideo> prepareVideo(const wstring& url,const wstring& ref=L"",bool stream=false){
    auto prepared=std::make_shared<PreparedVideo>();
    if(stream && adaptive::manifestUrl(url)){
        auto probe=std::make_shared<ManifestProbe>();
        probe->url=url;probe->ref=ref;prepared->manifest=probe;
        auto arg=new std::shared_ptr<ManifestProbe>(probe);
        prepared->process=(HANDLE)_beginthreadex(nullptr,0,probeManifest,arg,0,nullptr);
        if(!prepared->process){delete arg;return nullptr;}
        return prepared;
    }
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
        +mediaOptions()+L" --dump-single-json"+streamHeaders(ref)+L" -- \""+url+L"\"";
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
namespace adaptive { long long checkpointBytes(const wstring& path); }
long long savedMediaBytes(const Job& j){
    if(!stageOwned(j))return 0;
    auto base=stageDir(j)+L"\\media.";
    if(GetFileAttributesW((base+L"native.state").c_str())!=INVALID_FILE_ATTRIBUTES)
        return adaptive::checkpointBytes(base+L"native.state");
    // Split YouTube downloads use media.f<format>.mp4.part and a separate
    // audio track. Never include fragments, merge scratch files or sidecars.
    long long whole=fileSize(base+L"mp4.part");
    if(whole || !youtubeWatch(j.url))return whole;
    WIN32_FIND_DATAW data{};
    HANDLE search=FindFirstFileW((base+L"f*").c_str(),&data);
    if(search==INVALID_HANDLE_VALUE)return 0;
    long long bytes=0;
    do{
        if(data.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))continue;
        wstring name=data.cFileName;
        auto dot=name.find(L'.',7);
        if(dot==wstring::npos || dot==7)continue;
        auto ext=name.substr(dot);
        if(ext!=L".mp4" && ext!=L".mp4.part" && ext!=L".webm" && ext!=L".webm.part" &&
           ext!=L".m4a" && ext!=L".m4a.part")continue;
        bytes+=(static_cast<long long>(data.nFileSizeHigh)<<32)+data.nFileSizeLow;
    }while(FindNextFileW(search,&data));
    FindClose(search);
    return bytes;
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
    auto exe=mediaTool(L"ffprobe.exe");
    if(exe.empty())return 0;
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
        CreateProcessW(exe.c_str(),&cmd[0],nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi);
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
#include "native_stream.h"
DownloadResult downloadMedia(Job& job) {
    if(!validStreamUrl(job.url))throw std::runtime_error("Invalid media URL.");
    auto prepared=std::move(job.preparation);
    if(prepared && prepared->manifest)prepared.reset();
    DownloadResult native;
    if(adaptive::download(job,native))return native;
    wstring exe=mediaExecutable();
    wstring source=L" -- \""+job.url+L"\"";
    bool usingPrepared=false;
    // YouTube previews include the full format list. Pass the requested -f
    // selector even when the preview's default rendition was different.
    if(job.resolution && prepared && !prepared->resumeSnapshot && !youtubeWatch(job.url))prepared.reset();
    if(prepared && prepared->resumeSnapshot && GetTickCount()-prepared->created<600000 &&
       fileSize(prepared->path)>0){
        usingPrepared=true;
        source=L" --load-info-json \""+prepared->path+L"\"";
    }else if(prepared && !prepared->resumeSnapshot && GetTickCount()-prepared->created<120000){
        DWORD waitStarted=GetTickCount();
        while(WaitForSingleObject(prepared->process,40)==WAIT_TIMEOUT){
            if(job.stop.load()){
                job.preparation=prepared;
                return DownloadResult::paused;
            }
            // Never hold Start behind the entire background metadata lookup.
            if(GetTickCount()-waitStarted>=450)break;
        }
        DWORD status=1;
        if(GetExitCodeProcess(prepared->process,&status) && status==0 &&
           GetTickCount()-prepared->created<120000 && fileSize(prepared->path)>0){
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
    int cap=engine::fairLimit(engine::ceiling());
    wstring command=L"\""+exe+L"\" --ignore-config --no-playlist --playlist-items 1 --no-overwrites --continue "+mediaOptions()+
        L" --no-plugin-dirs --plugin-dirs \""+plugins+L"\" --use-postprocessor \"TransferDetails:when=before_dl;ceiling="+adaptive::num(cap)+L"\" --no-progress "
        L"--concurrent-fragments "+adaptive::num(std::min(16,cap))+L" --buffer-size 128K --hls-prefer-native "+
        streamHeaders(job.referrer)+L" -f \""+selector+L"\" --merge-output-format mp4 "+(job.stream?L"--remux-video mp4 ":L"")+L"-o \""+output+L"\""+source;
    struct PipeHandle {
        HANDLE h=nullptr;
        ~PipeHandle(){if(h && h!=INVALID_HANDLE_VALUE)CloseHandle(h);}
    };
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES),nullptr,TRUE};
    LaunchGuard launch;
    std::shared_ptr<PreparedVideo> snapshot;
    PipeHandle reader,writer,input,snapshotOutput;
    input.h=CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,&inherit,OPEN_EXISTING,0,nullptr);
    if(input.h==INVALID_HANDLE_VALUE || !CreatePipe(&reader.h,&writer.h,&inherit,262144) ||
       !SetHandleInformation(reader.h,HANDLE_FLAG_INHERIT,0))
        throw std::runtime_error("Cannot open media progress channel.");
    // yt-dlp prints the selected item before transferring. Keep that output
    // separate from the plugin's stderr counters and out of download history.
    if(usingPrepared && prepared->resumeSnapshot)snapshot=prepared;
    else if(youtubeWatch(job.url)){
        wchar_t folder[MAX_PATH],path[MAX_PATH];
        DWORD n=GetTempPathW(MAX_PATH,folder);
        if(n && n<MAX_PATH && GetTempFileNameW(folder,L"fdm",0,path)){
            snapshot=std::make_shared<PreparedVideo>();
            snapshot->path=path;snapshot->resumeSnapshot=true;
            snapshotOutput.h=CreateFileW(path,GENERIC_WRITE,FILE_SHARE_READ,&inherit,
                                         TRUNCATE_EXISTING,FILE_ATTRIBUTE_TEMPORARY,nullptr);
            if(snapshotOutput.h==INVALID_HANDLE_VALUE)snapshot.reset();
            else command.insert(exe.size()+2,L" --dump-json --no-simulate");
        }
    }
    HANDLE group=CreateJobObjectW(nullptr,nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if(!group || !SetInformationJobObject(group,JobObjectExtendedLimitInformation,&limits,sizeof(limits))){
        if(group)CloseHandle(group);
        throw std::runtime_error("Cannot initialize media download.");
    }
    STARTUPINFOW startup{};startup.cb=sizeof(startup);PROCESS_INFORMATION process{};
    startup.dwFlags=STARTF_USESTDHANDLES;startup.hStdOutput=writer.h;startup.hStdError=writer.h;startup.hStdInput=input.h;
    if(snapshotOutput.h && snapshotOutput.h!=INVALID_HANDLE_VALUE)startup.hStdOutput=snapshotOutput.h;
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
    bool paused=false,estimated=false,finishing=false,haveProgress=false;
    for(;;){
        mediaRate.publish(job.rate.load());
        bool exited=WaitForSingleObject(process.hProcess,haveProgress?75:25)!=WAIT_TIMEOUT;
        DWORD available=0;
        while(PeekNamedPipe(reader.h,nullptr,0,nullptr,&available,nullptr) && available){
            char buffer[4096]; DWORD count=0;
            if(!ReadFile(reader.h,buffer,std::min<DWORD>(sizeof(buffer),available),&count,nullptr)||!count)break;
            pending.append(buffer,count);
            size_t end;
            while((end=pending.find('\n'))!=std::string::npos){
                std::string raw=pending.substr(0,end);pending.erase(0,end+1);
                // Keep just the reason, never echo signed links or headers.
                if(raw.find("ERROR:")!=std::string::npos){
                    if(raw.find("HTTP Error 401")!=std::string::npos || raw.find("login required")!=std::string::npos ||
                       raw.find("Login required")!=std::string::npos || raw.find("Sign in to")!=std::string::npos)
                        reason="Sign-in required. Reopen the source in your browser.";
                    else if(raw.find("HTTP Error 403")!=std::string::npos)
                        reason="Access denied by the video server. Reopen the video and select a fresh source.";
                    else if(raw.find("HTTP Error 404")!=std::string::npos || raw.find("HTTP Error 410")!=std::string::npos)
                        reason="Video link expired or missing. Refresh the player and start a new download.";
                    else if(raw.find("HTTP Error 429")!=std::string::npos)
                        reason="Server rate limit reached. Try again later.";
                    else if(raw.find("Unsupported URL")!=std::string::npos)
                        reason="Player page unsupported. Select a playlist from the video menu.";
                    else if(raw.find("DRM")!=std::string::npos)
                        reason="This video is DRM protected.";
                    else if(raw.find("Requested format is not available")!=std::string::npos)
                        reason="Selected quality unavailable. Choose a different quality in the browser.";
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
                    if(!received && !finished)continue;
                    haveProgress=true;
                    bytes=received;total=length>=bytes?length:-1;
                    estimated=estimate!=0 && total>0;finishing=finished!=0;
                }
            }
            if(pending.size()>65536)pending.clear();
        }
        if(exited)break;
        if(job.stop.load() || (haveProgress && !reportMetrics(job,bytes,total,network,estimated,finishing))){
            paused=true;TerminateJobObject(group,1);WaitForSingleObject(process.hProcess,INFINITE);break;
        }
    }
    DWORD code=1;GetExitCodeProcess(process.hProcess,&code);
    CloseHandle(process.hProcess);CloseHandle(group);
    if(snapshotOutput.h && snapshotOutput.h!=INVALID_HANDLE_VALUE){
        CloseHandle(snapshotOutput.h);snapshotOutput.h=nullptr;
    }
    if(paused){
        if(haveProgress)reportMetrics(job,bytes,total,network,estimated,false,0,0,true);
        if(snapshot && GetTickCount()-snapshot->created<600000 &&
           fileSize(snapshot->path)>0 && fileSize(snapshot->path)<=32*1024*1024)
            job.preparation=snapshot;
        return DownloadResult::paused;
    }
    // A prepared stream can expire or be unavailable. Retry the regular lookup
    // only before media is written, so a partial file stays with its format.
    if(code && usingPrepared && !haveProgress && !network &&
       (prepared->resumeSnapshot || !fileSize(target+L".part")) &&
       GetFileAttributesW(job.path.c_str())==INVALID_FILE_ATTRIBUTES){
        if(job.stop.load())return DownloadResult::paused;
        return downloadMedia(job);
    }
    if(code && !reason.empty()){
        if(reason.find("Sign-in")==0 || reason.find("Access denied")==0 || reason.find("Video link")==0 ||
           reason.find("Selected quality")==0)throw SourceUnavailable(reason);
        throw std::runtime_error(reason);
    }
    if(code && job.resolution)
        throw SourceUnavailable("Could not download the selected quality. Reopen the source and check the resolution.");
    if(job.stream && (code || !fileSize(target)))
        throw SourceUnavailable("No matching stream available. Reopen the source to check access.");
    if(code || !fileSize(target) || GetFileAttributesW(target.c_str())==INVALID_FILE_ATTRIBUTES)
        throw SourceUnavailable(instagramId(job.url).empty()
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
wstring freshMediaLink(Job& job);
unsigned __stdcall worker(void* ptr) {
    Job& j=*static_cast<Job*>(ptr);
    Result result;
    try {
        auto progress=[&j](long long bytes,long long total){return report(j,bytes,total);};
        auto connection=[&j](int id,long long bytes,const wchar_t* state,long long assigned,DownloadSpan span){
            if(span.start>span.committed && bytes>0)j.resumable.store(1);
            updateConnection(j,id,bytes,state,assigned,span);
        };
        auto outcome=mediaJob(j)?downloadMedia(j):run(j.url,j.path,progress,connection,[&j](DWORD n){j.pace(n);},
            j.redownloading,j.source.redirect?j.source.url:L"",[&j](int capability){j.resumable.store(capability);});
        result.state=outcome==DownloadResult::complete?State::complete:State::paused;
    }
    catch(const SourceUnavailable& e){
        std::string message=e.what();
        result.error.assign(message.begin(),message.end());
        result.needsLink=true;
        if(j.redownloading && !j.refreshed && !j.source.redirect && !j.source.url.empty() &&
           j.url!=j.source.url && !j.stop.load() && !j.legacyMedia && !fileSize(j.path+L".part")){
            j.resolving.store(true);
            try{result.replacement=freshMediaLink(j);}catch(const std::exception&){/* Preserve the original error. */}
            j.resolving.store(false);
        }
        result.state=j.stop.load()?State::paused:State::failed;
    }
    catch(const std::exception& e) { std::string s=e.what();result.state=State::failed;result.error.assign(s.begin(),s.end()); }
    SendMessageW(window,doneMsg,(WPARAM)&j,(LPARAM)&result); return 0;
}
bool scheduleActive();
void pump(bool persist=false) {
    if(closing)return;
    bool admittedScheduled=false;
    size_t busy=runningCount();
    engine::activeJobs().store(int(busy));
    while(busy<maxDownloads){
        Job* j=nullptr;
        bool allowScheduled=scheduleActive();
        for(auto& candidate:jobs)if(candidate->state==State::queued && (!candidate->scheduled || allowScheduled) &&
            (!j || candidate->priority>j->priority))j=candidate.get();
        if(!j)break;
        admittedScheduled|=j->scheduled;
        j->resumeToQueue=false;
        j->connections.clear();j->attemptBase=0;j->state=State::downloading;
        j->sampled=0;j->samples.clear();j->speed=0;
        j->reconnecting=j->received>0;
        if(!j->reconnecting){j->estimated=false;j->segmentsDone=j->segmentsTotal=0;}
        j->finishing=false;
        j->error.clear();j->needsLink=false;j->firstReport=true;j->stop.store(false);
        j->setShare(0);j->resumable.store(-1);j->lastData=0;j->tick=0;j->debt=0;
        uintptr_t h=_beginthreadex(nullptr,0,worker,j,0,nullptr);
        if(h){CloseHandle((HANDLE)h);++busy;engine::activeJobs().store(int(busy));}
        else{j->scheduled=false;j->state=State::failed;j->error=L"Could not start download.";}
        row(indexOf(j));
    }
    if(admittedScheduled || persist)save();
    actions();
}
void enqueue(wstring u, wstring p, bool later=false, const wstring& description=L"", std::shared_ptr<PreparedVideo> preparation=nullptr,DWORD resolution=0,bool stream=false,const wstring& ref=L"",int priority=1,Source source={},bool redownloading=false,bool manualQueue=false,const wstring& browserTracks=L"") {

    if(u.find(L"https://")!=0 && u.find(L"http://")!=0){SetWindowTextW(detail,L"Enter an HTTP or HTTPS download URL.");SetFocus(list);return;}
    if(p.empty()){SetWindowTextW(detail,L"Choose a file using Browse.");SetFocus(list);return;}
    wchar_t full[MAX_PATH]; DWORD n=GetFullPathNameW(p.c_str(),MAX_PATH,full,nullptr);
    if(!n||n>=MAX_PATH){SetWindowTextW(detail,L"Choose a shorter output path.");return;}
    if((stream||youtubeWatch(u)||!instagramId(u).empty()) && GetFileAttributesW((wstring(full)+L".part").c_str())!=INVALID_FILE_ATTRIBUTES){
        SetWindowTextW(detail,L"Partial file exists. Choose a new name.");return;
    }
    for(auto& j:jobs)if(!_wcsicmp(j->path.c_str(),full)){SetWindowTextW(detail,L"This destination is already in the list. Select its row to resume.");return;}
    std::unique_ptr<Job> j(new Job);j->priority=priority;j->referrer=ref;j->stream=stream;j->resolution=resolution;j->url=u;j->path=full;j->description=description;j->preparation=std::move(preparation);if(later)j->state=State::paused;jobs.push_back(std::move(j));
    jobs.back()->source=std::move(source);
    jobs.back()->browserTracks=browserTracks;
    jobs.back()->redownloading=redownloading;
    if(manualQueue)jobs.back()->state=State::waiting;
    row(jobs.size()-1);
    if(ListView_GetSelectedCount(list)<2 && GetCapture()!=list)selectRow(*jobs.back());
    // Start the worker before flushing history. Disk sync can be slow, and
    // worker progress is dispatched back on this same UI thread.
    pump();save();
}
HWND ctl(const wchar_t* cls,const wchar_t* text,DWORD style,int id=0){
    HWND h=CreateWindowW(cls,text,WS_CHILD|WS_VISIBLE|WS_CLIPSIBLINGS|style,0,0,1,1,window,(HMENU)(INT_PTR)id,GetModuleHandleW(nullptr),nullptr);
    SendMessageW(h,WM_SETFONT,(WPARAM)font,TRUE);return h;
}
bool absentOnDisk(const wstring& path){
    if(GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES)return false;
    DWORD e=GetLastError();return e==ERROR_FILE_NOT_FOUND || e==ERROR_PATH_NOT_FOUND;
}
bool erasePartial(const wstring& path){
    DeleteFileW(path.c_str());
    return absentOnDisk(path);
}
bool clearPartial(const Job& j){
    wstring part=j.path+L".part",meta=part+L".state";
    if(mediaJob(j)){
        if(j.legacyMedia)return erasePartial(part) && erasePartial(part+L".ytdl");
        return clearStage(j) && absentOnDisk(stageDir(j));
    }
    if(!absentOnDisk(part+L".lock"))return false;
    FILE* f=_wfopen(meta.c_str(),L"rb");
    if(!f)return absentOnDisk(meta) && absentOnDisk(part);
    wstring prefix=j.url+L"\n",record(prefix.size(),0);
    size_t n=fread(&record[0],sizeof(wchar_t),record.size(),f);
    bool owned=!ferror(f) && (record==prefix || (!n && ftell(f)==0 && !fileSize(part)));
    fclose(f);
    return owned && erasePartial(part) && erasePartial(meta);
}
// Only relink a stopped, empty transfer. A partly downloaded file must
// retain its validator and owner, even if a different link looks similar.
bool canRelink(const Job& j){
    if((j.state!=State::failed && j.state!=State::paused) || j.received ||
       j.cancelling || j.legacyMedia || j.finishing ||
       GetFileAttributesW(j.path.c_str())!=INVALID_FILE_ATTRIBUTES)return false;
    const auto part=j.path+L".part";
    WIN32_FILE_ATTRIBUTE_DATA attr{};
    if(GetFileAttributesExW(part.c_str(),GetFileExInfoStandard,&attr)){
        if(mediaJob(j) || attr.nFileSizeHigh || attr.nFileSizeLow ||
           (attr.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY)))return false;
    }else if(GetLastError()!=ERROR_FILE_NOT_FOUND)return false;
    if(GetFileAttributesW(stageDir(j).c_str())==INVALID_FILE_ATTRIBUTES)
        return GetLastError()==ERROR_FILE_NOT_FOUND;
    if(!mediaJob(j) || !stageOwned(j))return false;
    WIN32_FIND_DATAW data{};
    HANDLE files=FindFirstFileW((stageDir(j)+L"\\media.*").c_str(),&data);
    if(files!=INVALID_HANDLE_VALUE){FindClose(files);return false;}
    return GetLastError()==ERROR_FILE_NOT_FOUND;
}
bool relink(Job& j,const wstring& link,const Source& source,bool stream,const wstring& ref){
    if(closing || !validStreamUrl(link) || !canRelink(j) || !clearPartial(j))return false;
    j.source=source;j.url=link;j.stream=stream;j.referrer=ref;j.browserTracks.clear();
    j.preparation.reset();j.error.clear();j.needsLink=false;
    j.redownloading=true;j.refreshed=true;j.state=State::queued;
    j.total=-1;j.estimated=false;j.speed=0;
    j.connections.clear();j.attemptBase=0;
    if(j.progressWindow)ListView_SetItemCount(GetDlgItem(j.progressWindow,7),0);
    return true;
}
void forget(int i,bool batch=false){
    if(jobs[i]->progressWindow)DestroyWindow(jobs[i]->progressWindow);
    detachRow(*jobs[i]);jobs.erase(jobs.begin()+i);
    if(!batch){actions();save();}
}
void pauseTransfer(Job& j){
    int i=indexOf(&j);
    if(i<0 || j.cancelling || !activeTransfer(j.state))return;
    j.pauseByUser();
    row(i);actions();save();
}
// Only called after the writer has closed, or for a job with no worker.
void finishCancellation(Job& j){
    int i=indexOf(&j);
    if(i<0 || j.state==State::complete || j.state==State::cancelled)return;
    if(clearPartial(j)){
        // Discard partial data only. History removal belongs to Delete.
        if(j.progressWindow)DestroyWindow(j.progressWindow);
        j.scheduled=j.returnToQueue=j.resumeToQueue=false;j.state=State::cancelled;j.cancelling=false;j.legacyMedia=false;j.cleanupRetries=0;
        j.received=0;j.total=-1;j.speed=0;j.finishing=false;j.estimated=false;
        j.segmentsDone=j.segmentsTotal=0;j.resumable.store(0);
        std::vector<Connection>().swap(j.connections);j.attemptBase=0;j.samples.clear();
        j.preparation.reset();j.error.clear();j.needsLink=false;
    }else if(j.cleanupRetries<12 && (j.cleanupRetries || SetTimer(window,14,250,nullptr))){
        // A child process or file scanner can briefly hold the partial file.
        // Keep the job reserved until cleanup completes, without blocking the UI.
        ++j.cleanupRetries;j.cancelling=true;j.state=State::cancelling;
        if(j.cleanupRetries>1)return;
    }else{
        j.cleanupRetries=0;j.cancelling=false;j.state=State::failed;
        j.error=L"Could not safely remove partial files. Check the folder and try Cancel again.";
    }
    row(i);actions();save();
}
void cancelTransfer(Job& j){
    int i=indexOf(&j);
    if(i<0 || j.cancelling || j.state==State::complete || j.state==State::cancelled)return;
    bool waitForWriter=j.running();
    j.cancelling=true;j.state=State::cancelling;j.stop.store(true);
    if(!waitForWriter){finishCancellation(j);return;}
    row(i);actions();
}
wstring settingsPath();
#include "dashboard.h"
#include "desktop_notice.h"
Removal savedRemoval(){
    if(history.empty())return Removal::ask;
    int choice=GetPrivateProfileIntW(L"Dashboard",L"Removal",0,settingsPath().c_str());
    return choice==1?Removal::entry:choice==2?Removal::file:Removal::ask;
}
void saveRemoval(Removal choice){
    const wchar_t* setting=choice==Removal::ask?nullptr:choice==Removal::file?L"2":L"1";
    if(history.empty() || !WritePrivateProfileStringW(L"Dashboard",L"Removal",setting,settingsPath().c_str()))
        desktopNotice(window,L"Could not save your delete preference.",L"Flash Download Manager",MB_OK|MB_ICONWARNING);
}
struct RemovalPrompt {
    wstring path;
    bool complete;
    bool remember=false;
    Removal choice=Removal::entry;
    size_t count=1;
};
INT_PTR CALLBACK removalProc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    if(auto brush=dialogColors(msg,wp))return brush;
    auto prompt=reinterpret_cast<RemovalPrompt*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if(msg==WM_INITDIALOG){
        desktopDialog(h);
        prompt=reinterpret_cast<RemovalPrompt*>(lp);
        SetWindowLongPtrW(h,GWLP_USERDATA,lp);

        SendDlgItemMessageW(h,406,STM_SETICON,(WPARAM)LoadIconW(nullptr,IDI_QUESTION),0);
        SetDlgItemTextW(h,401,prompt->path.c_str());
        if(prompt->count>1){
            SetDlgItemTextW(h,950,L"Remove selected downloads");
            SetDlgItemTextW(h,407,L"Remove the selected downloads?");
            SetDlgItemTextW(h,402,L"Only delete &entries");
            SetDlgItemTextW(h,403,L"Also delete &files");
        }
        CheckRadioButton(h,402,403,402);
    }else if(msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL)){
        EndDialog(h,IDCANCEL);return TRUE;
    }else if(msg==WM_COMMAND && prompt && LOWORD(wp)==IDOK){
        prompt->choice=IsDlgButtonChecked(h,403)==BST_CHECKED?Removal::file:Removal::entry;
        prompt->remember=IsDlgButtonChecked(h,405)==BST_CHECKED;
        EndDialog(h,IDOK);return TRUE;
    }else if(msg!=WM_COMMAND || !prompt || (LOWORD(wp)!=402 && LOWORD(wp)!=403))return FALSE;
    bool file=IsDlgButtonChecked(h,403)==BST_CHECKED;
    if(prompt->count>1){
        SetDlgItemTextW(h,404,file?
            L"Stop downloads and delete files and partial data. Use the Recycle Bin where possible.":
            L"Stop downloads and keep all files and partial data on disk.");
        return TRUE;
    }
    SetDlgItemTextW(h,404,prompt->complete?
        (file?L"Remove the entry and move the file to the Recycle Bin when available.":L"Keep the file on your computer."):
        (file?L"Stop the transfer and delete the entry and downloaded data.":L"Stop the transfer and keep downloaded data on disk."));
    return TRUE;
}
bool removeDownloadedFile(const Job& j,Removal choice){
    if(j.state==State::cancelled)return true;
    if(j.state!=State::complete)return clearPartial(j);
    if(j.path.empty() || j.path.find_first_of(L"*?")!=wstring::npos || j.path.find(L'\0')!=wstring::npos)return false;
    DWORD attrs=GetFileAttributesW(j.path.c_str());
    if(attrs==INVALID_FILE_ATTRIBUTES){
        DWORD error=GetLastError();
        return error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND;
    }
    if(attrs&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))return false;
    if(choice==Removal::permanent)return DeleteFileW(j.path.c_str())!=FALSE;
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
    bool removed=choice==Removal::entry || removeDownloadedFile(job,choice);
    job.cancelling=false;
    job.pendingRemoval=Removal::ask;
    int index=indexOf(&job);
    if(index<0)return;
    if(!removed){
        row(index);actions();save();
        if(!closing)desktopNotice(window,L"The file could not be removed. The entry was kept.",L"Flash Download Manager",MB_OK|MB_ICONWARNING);
        return;
    }
    forget(index);
    if(!closing && IsWindowVisible(window))SetFocus(list);
}
void requestRemoval(bool permanent=false){
    struct Target {Job* job;wstring path;};
    std::vector<Target> targets;
    for(auto j:selection())if(!j->cancelling)targets.push_back({j,j->path});
    if(targets.empty() || closing)return;
    Removal choice=permanent?Removal::permanent:savedRemoval();
    RemovalPrompt prompt{targets.front().path,targets.front().job->state==State::complete};
    prompt.count=targets.size();
    if(prompt.count>1){
        std::wostringstream title;title<<prompt.count<<L" selected downloads";
        prompt.path=title.str();
        // A saved single-file preference should never silently erase a batch of files.
        if(choice==Removal::file)choice=Removal::ask;
    }
    if(choice==Removal::permanent){
        std::wostringstream warning;
        warning<<L"Permanently delete "<<(targets.size()==1?L"this download":prompt.path)
               <<L" and remove "<<(targets.size()==1?L"its history entry?":L"their history entries?")<<L"\n";
        for(size_t k=0;k<targets.size() && k<4;++k)warning<<L"\n"<<targets[k].path;
        if(targets.size()>4)warning<<L"\n... and "<<targets.size()-4<<L" more";
        warning<<L"\n\nSelected transfers will stop. Files and partial data will be deleted without using the Recycle Bin. This cannot be undone.";
        if(desktopNotice(window,warning.str().c_str(),L"Permanently delete downloads",
                       MB_YESNO|MB_DEFBUTTON2|MB_ICONWARNING)!=IDYES)return;
    }else if(choice==Removal::ask){
        if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(103),window,removalProc,(LPARAM)&prompt)!=IDOK)return;
        choice=prompt.choice;
    }
    if(closing)return;
    // Freeze the original targets before Shell operations can pump messages.
    for(auto& t:targets){
        auto j=t.job;
        if(indexOf(j)<0 || j->path!=t.path || j->cancelling){t.job=nullptr;continue;}
        j->cancelling=true;
        if(j->running()){
            j->pendingRemoval=choice;j->requestPause();row(indexOf(j));t.job=nullptr;
        }else if(j->state==State::queued)j->state=State::paused;
    }
    unsigned failed=0;
    for(auto it=targets.rbegin();it!=targets.rend();++it){
        auto j=it->job;
        if(!j || indexOf(j)<0)continue;
        bool ok=choice==Removal::entry || removeDownloadedFile(*j,choice);
        int index=indexOf(j);if(index<0)continue;
        if(ok)forget(index,true);
        else{j->cancelling=false;row(index);++failed;}
    }
    actions();save();
    if(prompt.remember)saveRemoval(choice);
    if(!closing && IsWindowVisible(window))SetFocus(list);
    if(failed && !closing)desktopNotice(window,L"Some files could not be removed. Their entries were kept.",L"Flash Download Manager",MB_ICONWARNING);
}
#include "transfer_window.h"
INT_PTR CALLBACK completeProc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    if(auto brush=dialogColors(msg,wp))return brush;
    if(msg==WM_INITDIALOG){
        desktopDialog(h,305);
        const Job& job=*reinterpret_cast<const Job*>(lp);
        SendDlgItemMessageW(h,301,STM_SETICON,(WPARAM)leapIcon(false),0);
        SetDlgItemTextW(h,302,(L"Saved   \u00B7   "+units(job.received)+L"   "+qualityText(job.resolution)).c_str());
        SetDlgItemTextW(h,303,nameOf(job.path).c_str());
        SetDlgItemTextW(h,304,job.path.c_str());
        SendDlgItemMessageW(h,303,EM_SETSEL,0,0);
        SendDlgItemMessageW(h,304,EM_SETSEL,job.path.size(),job.path.size());
        SendDlgItemMessageW(h,304,EM_SCROLLCARET,0,0);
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
        desktopNotice(h,folder?L"Could not open the folder.":L"Could not open the downloaded file.",
                    L"Download complete",MB_ICONWARNING);
    }else DestroyWindow(h);
    return TRUE;
}
void showComplete(Job& job){
    if(job.onComplete!=CompletionAction::prompt){
        if(job.progressWindow)DestroyWindow(job.progressWindow);
        if(job.onComplete==CompletionAction::silent)return;
        wstring args=L"/select,\""+job.path+L"\"";
        if((INT_PTR)ShellExecuteW(window,L"open",L"explorer.exe",args.c_str(),nullptr,SW_SHOWNORMAL)>32)return;
        // Keep the saved file accessible if Explorer could not be started.
    }
    HWND dialog=CreateDialogParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(102),nullptr,completeProc,(LPARAM)&job);
    if(!dialog){showTransfer(job);return;}
    if(job.progressWindow)DestroyWindow(job.progressWindow);
    ShowWindow(dialog,SW_SHOW);
    SetForegroundWindow(dialog);
}
struct DownloadInfo {
    wstring url,name,folder;
    bool browserFile;
    Source source;
    std::shared_ptr<PreparedVideo> preparation;
    wstring direct;
    wstring browserTracks;
    std::vector<DWORD> playerLevels;
    wstring referrer;
    DWORD selectedSize=0;
    bool stream=false;
    bool useMetadata=false;
    wstring suggestedPath;
    bool overlay=false;
    HICON fileIcon=nullptr;
    wstring iconExt;
    std::shared_ptr<std::atomic<long long>> sizeResult;
};
#include "info_dialog.h"
// A video overlay only asks us to display the dialog. Browser file capture
// still needs the actual Start / Cancel result before releasing its download.
std::map<HWND,std::shared_ptr<DownloadInfo>> overlayPrompts;
void closeOverlayPrompts(){
    while(!overlayPrompts.empty())DestroyWindow(overlayPrompts.begin()->first);
}
void presentInfo(HWND h){
    if(IsIconic(h))ShowWindow(h,SW_RESTORE);
    // Raise it above a full-screen browser once, without pinning it on top.
    const UINT flags=SWP_NOMOVE|SWP_NOSIZE|SWP_SHOWWINDOW;
    SetWindowPos(h,HWND_TOPMOST,0,0,0,0,flags);
    SetWindowPos(h,HWND_NOTOPMOST,0,0,0,0,flags);
    SetForegroundWindow(h);
    SetFocus(GetDlgItem(h,IDOK));
}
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
wstring decodedString(const std::string& text){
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
    return decoded;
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
            return safeTitle(decodedString(in.scalar(8192)));
        }
        in.scalar();
        if(in.peek()!=',')break;
        ++in.pos;
    }
    return {};
}
std::string previewData(const PreparedVideo& prepared){
    FILE* f=_wfopen(prepared.path.c_str(),L"rb");
    std::string json;
    if(f){
        char buf[16384];size_t n;
        while(json.size()<32*1024*1024 && (n=fread(buf,1,sizeof(buf),f)))json.append(buf,n);
        fclose(f);
    }
    return json;
}
// Resolve the original public page without borrowing browser credentials.
// Never pick the first video on a page or a random variant of a playlist.
wstring freshMediaLink(Job& job){
    if(!validStreamUrl(job.source.url) || job.source.redirect)return {};
    if(!mediaJob(job) && instagramId(job.source.url).empty()){
        auto link=refreshFileLink(job.source.url,job.url,[&job](){return job.stop.load();});
        if(!link.empty() || job.stop.load())return link;
        auto ext=lowerCase(job.path.substr(job.path.find_last_of(L'.')==wstring::npos?job.path.size():job.path.find_last_of(L'.')));
        if(ext!=L".mp4" && ext!=L".webm" && ext!=L".mov" && ext!=L".mkv" && ext!=L".m4v")return {};
    }
    auto probe=prepareVideo(job.source.url);
    if(!probe)return {};
    DWORD start=GetTickCount();
    while(WaitForSingleObject(probe->process,100)==WAIT_TIMEOUT){
        if(job.stop.load() || GetTickCount()-start>15000)return {};
    }
    DWORD exitCode=1;
    if(!GetExitCodeProcess(probe->process,&exitCode) || exitCode || job.stop.load())return {};
    auto data=previewData(*probe);
    FormatReader reader{data};
    wstring match;
    // Scan only URL-valued JSON keys, skipping quoted descriptions.
    while(reader.pos<data.size()){
        if(data[reader.pos]!='"'){++reader.pos;continue;}
        auto key=reader.scalar();
        if(key!="url" && key!="manifest_url" && key!="thumbnail")continue;
        if(reader.peek()!=':')continue;
        ++reader.pos;
        if(reader.peek()!='"')continue;
        auto link=decodedString(reader.scalar(24002));
        if(link==job.url || !validStreamUrl(link) || !sameAsset(job.url,link))continue;
        if(!match.empty() && match!=link)return {};
        match=link;
    }
    return match;
}
void readSizes(PreparedVideo& prepared){
    if(prepared.parsed)return;
    prepared.parsed=true;
    if(prepared.manifest){prepared.sizes=prepared.manifest->sizes;return;}
    auto json=previewData(prepared);
    prepared.title=metadataTitle(json);
    collectFormatSizes(json,prepared.sizes);
}
LRESULT previewSize(const wstring& url,size_t index,bool stream=false,const wstring& ref=L""){
    if(stream?!validStreamUrl(url):(!youtubeWatch(url) && instagramId(url).empty()))return 0;
    expirePreviews();
    wstring key=ref+L"\n"+url;
    if(!previews.count(key)){
        if(index)return 0;
        if(previews.size()>=8){
            // Keep in-flight lookups and dialogs alive. Reuse a slot from
            // the oldest finished preview rather than blocking new videos.
            auto oldest=previews.end();
            DWORD now=GetTickCount();
            for(auto it=previews.begin();it!=previews.end();++it){
                if(it->second.use_count()!=1 || WaitForSingleObject(it->second->process,0)!=WAIT_OBJECT_0)continue;
                if(oldest==previews.end() || now-it->second->created>now-oldest->second->created)oldest=it;
            }
            if(oldest==previews.end())return 2;
            previews.erase(oldest);
        }
        auto p=prepareVideo(url,ref,stream);
        if(!p)return 2;
        previews[key]=p;
        SetTimer(window,12,10000,nullptr);
    }
    auto p=previews[key];
    if(WaitForSingleObject(p->process,0)==WAIT_TIMEOUT)return 1;
    readSizes(*p);
    if(p->sizes.empty()){
        DWORD code=1;
        if(p->manifest)GetExitCodeThread(p->process,&code);
        else GetExitCodeProcess(p->process,&code);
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
    infoStatus(h,found?L"":L"No other resolutions found. You can still try the default.");
}
wstring settingsPath(){return history+L".ini";}
const wchar_t* categories[]={L"General",L"Video",L"Audio",L"Documents",L"Archives",L"Programs"};
int categoryFor(const wstring& name){
    auto dot=name.find_last_of(L'.');if(dot==wstring::npos)return 0;
    wstring ext=name.substr(dot);CharLowerBuffW(&ext[0],ext.size());ext+=L"|";
    const wchar_t* types[]={L"",L"|.mp4|.webm|.mov|.mkv|",L"|.mp3|.wav|.ogg|.m4a|.flac|.opus|.aac|.oga|",L"|.pdf|.docx|.xlsx|.txt|.csv|",L"|.zip|.7z|.rar|.gz|",L"|.msi|.exe|"};
    for(int i=1;i<6;++i)if(wcsstr(types[i],(L"|"+ext).c_str()))return i;
    return 0;
}
bool occupied(const wstring& path){
    return GetFileAttributesW(path.c_str())!=INVALID_FILE_ATTRIBUTES ||
        GetFileAttributesW((path+L".part").c_str())!=INVALID_FILE_ATTRIBUTES ||
        std::any_of(jobs.begin(),jobs.end(),[&](const std::unique_ptr<Job>& j){return !_wcsicmp(path.c_str(),j->path.c_str());});
}
const wchar_t* const transferSuffixes[]={L".part",L".part.state",L".part.lock",L".part.ytdl",L".dm-transfer"};
bool hasTransferData(const wstring& path){
    for(const auto* suffix:transferSuffixes){
        if(GetFileAttributesW((path+suffix).c_str())!=INVALID_FILE_ATTRIBUTES)return true;
    }
    return false;
}
void redownload(Job& original,bool manualQueue=false){
    const auto slash=original.path.find_last_of(L"\\/");
    const wstring folder=original.path.substr(0,slash+1);
    const DWORD attrs=GetFileAttributesW(folder.c_str());
    if(attrs==INVALID_FILE_ATTRIBUTES || !(attrs&FILE_ATTRIBUTE_DIRECTORY)){
        desktopNotice(window,L"The original download folder is unavailable.",L"Re-download",MB_ICONWARNING);
        return;
    }
    if(canRelink(original)){
        original.redownloading=true;original.refreshed=false;original.needsLink=false;
        original.preparation.reset();original.error.clear();original.state=State::queued;
        if(manualQueue)original.state=State::waiting;
        row(indexOf(&original));save();pump();if(!manualQueue)showTransfer(original);return;
    }
    // A missing completed file can use its original row and path. Never resume
    // stale bytes or share a staging directory with an existing transfer.
    if((original.state==State::complete || original.state==State::cancelled) && GetFileAttributesW(original.path.c_str())==INVALID_FILE_ATTRIBUTES &&
       GetLastError()==ERROR_FILE_NOT_FOUND && !hasTransferData(original.path)){
        if(original.progressWindow)DestroyWindow(original.progressWindow);
        original.connections.clear();original.attemptBase=0;original.samples.clear();
        original.received=0;original.total=-1;original.speed=0;
        original.finishing=false;original.estimated=false;original.legacyMedia=false;
        original.redownloading=true;original.refreshed=false;original.needsLink=false;
        original.preparation.reset();original.error.clear();original.state=State::queued;
        if(manualQueue)original.state=State::waiting;
        row(indexOf(&original));save();pump();if(!manualQueue)showTransfer(original);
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
                original.stream,original.referrer,original.priority,original.source,true,manualQueue);
        if(!manualQueue && jobs.size()>count)showTransfer(*jobs.back());
        return;
    }
    desktopNotice(window,L"Could not create a new file name in the original folder.",L"Re-download",MB_ICONWARNING);
}
void proposePath(HWND h,const DownloadInfo& info){
    wstring category=value(GetDlgItem(h,202));
    wchar_t remembered[MAX_PATH]={};
    GetPrivateProfileStringW(L"Folders",category.c_str(),L"",remembered,MAX_PATH,settingsPath().c_str());
    CheckDlgButton(h,205,*remembered?BST_CHECKED:BST_UNCHECKED);
    SetDlgItemTextW(h,205,(L"Remember this path for \""+category+L"\" category").c_str());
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
        if(!occupied(path.str())){infoSetPath(h,path.str());break;}
    }
}
INT_PTR CALLBACK infoProc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    if(auto brush=dialogColors(msg,wp))return brush;
    auto info=reinterpret_cast<DownloadInfo*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if(msg==WM_INITDIALOG){
        desktopDialog(h);
        info=reinterpret_cast<DownloadInfo*>(lp);SetWindowLongPtrW(h,GWLP_USERDATA,lp);
        if(!info->overlay)prompts.push_back(h);

        SetDlgItemTextW(h,201,info->url.c_str());
        SendDlgItemMessageW(h,201,EM_SETSEL,0,0);
        SendDlgItemMessageW(h,203,CB_LIMITTEXT,MAX_PATH-1,0);
        SendDlgItemMessageW(h,203,CB_SETDROPPEDWIDTH,510,0);
        for(auto category:categories)SendDlgItemMessageW(h,202,CB_ADDSTRING,0,(LPARAM)category);
        wchar_t custom[4096]={};
        GetPrivateProfileStringW(L"Categories",nullptr,L"",custom,4096,settingsPath().c_str());
        for(auto c=custom;*c;c+=lstrlenW(c)+1)SendDlgItemMessageW(h,202,CB_ADDSTRING,0,(LPARAM)c);
        SendDlgItemMessageW(h,202,CB_SETCURSEL,categoryFor(info->name),0);
        proposePath(h,*info);
        info->suggestedPath=value(GetDlgItem(h,203));
        bool media=info->stream || youtubeWatch(info->url) || !instagramId(info->url).empty();
        if(!media || !info->direct.empty())startSize(h,*info,media?info->direct:info->url);
        showInfoSize(h,*info);
        if(media){
            const wchar_t* initial=info->direct.empty()?L"Auto (best available MP4)":L"Original (current stream)";
            SendDlgItemMessageW(h,209,CB_ADDSTRING,0,(LPARAM)initial);
            SendDlgItemMessageW(h,209,CB_SETCURSEL,0,0);
            if(info->selectedSize)addQuality(GetDlgItem(h,209),info->selectedSize,true);
            const auto picked=info->selectedSize;
            const auto level=LOWORD(picked)?std::min(LOWORD(picked),HIWORD(picked)):HIWORD(picked);
            for(auto height:info->playerLevels)
                if(height!=level)addQuality(GetDlgItem(h,209),MAKELONG(0,height),false);
            EnableWindow(GetDlgItem(h,209),picked!=0 || !info->playerLevels.empty());
            infoStatus(h,info->playerLevels.empty()?L"Checking available resolutions...":L"Qualities from YouTube player");
            PostMessageW(h,WM_APP+12,0,0);
        }else{
            ShowWindow(GetDlgItem(h,209),SW_HIDE);ShowWindow(GetDlgItem(h,210),SW_HIDE);
            infoStatus(h,L"");
        }
        if(info->browserFile)infoStatus(h,L"Cancel stops this download in the browser too.");
        if(!info->overlay)presentInfo(h);
        return FALSE;
    }
    if(msg==WM_TIMER && wp==15 && info){showInfoSize(h,*info);return TRUE;}
    if(msg==WM_APP+12 && info && !closing){
        // Show the form and release the overlay bridge before launching yt-dlp.
        // The dialog may arrive before the extension's warm request. Use
        // the same cache in both orders to launch a single extractor.
        if(youtubeWatch(info->url)){
            bool playerList=!info->playerLevels.empty();
            if(playerList && !info->browserTracks.empty())return TRUE;
            previewSize(info->url,0);
            auto cached=previews.find(L"\n"+info->url);
            if(cached!=previews.end())info->preparation=cached->second;
            if(playerList)return TRUE;
            if(info->preparation)SetTimer(h,11,200,nullptr);
            else infoStatus(h,L"Quality lookup unavailable. You can still start the download.");
            return TRUE;
        }
        expirePreviews();
        auto it=previews.find(info->referrer+L"\n"+info->url);
        // The bridge may still be polling while the user opens this dialog.
        // Keep the shared lookup indexed until it expires.
        if(it!=previews.end())info->preparation=it->second;
        else info->preparation=prepareVideo(info->url,info->referrer,info->stream);
        if(info->preparation)SetTimer(h,11,200,nullptr);
        else infoStatus(h,L"Quality lookup unavailable. You can still start the download.");
        return TRUE;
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
    if(msg==WM_NCDESTROY){
        if(info && info->fileIcon){DestroyIcon(info->fileIcon);info->fileIcon=nullptr;}
        SetWindowLongPtrW(h,GWLP_USERDATA,0);
        prompts.erase(std::remove(prompts.begin(),prompts.end(),h),prompts.end());
        overlayPrompts.erase(h);
        return FALSE;
    }
    if(info && (msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL))){
        if(info->overlay)DestroyWindow(h);else EndDialog(h,IDCANCEL);
        return TRUE;
    }
    if(msg!=WM_COMMAND || !info)return FALSE;
    int id=LOWORD(wp);
    if(id==202 && HIWORD(wp)==CBN_SELCHANGE){proposePath(h,*info);return TRUE;}
    if(id==211){
        if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(106),h,categoryProc,0)==1 && IsWindow(h)){
            proposePath(h,*info);
            CheckDlgButton(h,205,BST_CHECKED);
        }
        return TRUE;
    }
    if(id==203){
        switch(HIWORD(wp)){
        case CBN_DROPDOWN:recentPaths(h);break;
        case CBN_SELCHANGE:{
            auto box=GetDlgItem(h,203);
            int idx=SendMessageW(box,CB_GETCURSEL,0,0);
            int n=SendMessageW(box,CB_GETLBTEXTLEN,idx,0);
            if(n>0){
                wstring path(n+1,L'\0');SendMessageW(box,CB_GETLBTEXT,idx,(LPARAM)&path[0]);
                path.resize(n);infoPath(h,path);
            }
            break;
        }
        case CBN_EDITCHANGE:infoPath(h,value(GetDlgItem(h,203)));break;
        }
        return TRUE;
    }
    if(id==209 && HIWORD(wp)==CBN_SELCHANGE){showInfoSize(h,*info);return TRUE;}
    if(id==215){
        auto path=value(GetDlgItem(h,203));
        wstring text=nameOf(path)+L"\n\nCategory    "+value(GetDlgItem(h,202))+
            L"\nSize    "+value(GetDlgItem(h,214))+L"\nFolder    "+infoFolder(path);
        if(IsWindowVisible(GetDlgItem(h,209)))text+=L"\nQuality    "+value(GetDlgItem(h,209));
        auto desc=value(GetDlgItem(h,206));if(!desc.empty())text+=L"\n\n"+desc;
        desktopNotice(h,text.c_str(),L"Download Preview",MB_OK|MB_ICONINFORMATION);
        return TRUE;
    }
    if(id==204){
        wchar_t path[MAX_PATH]={};lstrcpynW(path,value(GetDlgItem(h,203)).c_str(),MAX_PATH);
        OPENFILENAMEW d{};d.lStructSize=sizeof(d);d.hwndOwner=h;d.lpstrFile=path;d.nMaxFile=MAX_PATH;
        d.Flags=OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;d.lpstrTitle=L"Choose folder and file name";
        if(GetSaveFileNameW(&d) && IsWindow(h))infoSetPath(h,path);
        return TRUE;
    }
    if(id!=IDOK && id!=208)return FALSE;
    wstring path=value(GetDlgItem(h,203));auto slash=path.find_last_of(L"\\/");
    wstring folder=slash==wstring::npos?L"":path.substr(0,slash+1);
    DWORD attrs=GetFileAttributesW(folder.c_str());
    if(attrs==INVALID_FILE_ATTRIBUTES || !(attrs&FILE_ATTRIBUTE_DIRECTORY) || nameOf(path).empty() ||
       path.size()+12>=MAX_PATH || occupied(path)){
        infoStatus(h,L"Choose an existing folder and an unused file name.");return TRUE;
    }
    int choice=SendDlgItemMessageW(h,209,CB_GETCURSEL,0,0);
    DWORD size=choice>0?SendDlgItemMessageW(h,209,CB_GETITEMDATA,choice,0):0;
    if((choice==CB_ERR && info->selectedSize) || (choice>0 && (!size || size==DWORD(CB_ERR)))){
        infoStatus(h,L"Please select the video quality again.");return TRUE;
    }
    bool original=!size && !info->direct.empty();
    size_t before=jobs.size();
    enqueue(original?info->direct:info->url,path,id==208,value(GetDlgItem(h,206)),
            id==IDOK && !original?info->preparation:nullptr,size,info->stream,info->referrer,
            1,original?Source{info->url,false}:info->source,false,false,
            choice==1 && info->selectedSize?info->browserTracks:L"");
    if(jobs.size()==before){infoStatus(h,L"Could not add this file. Check the destination.");return TRUE;}
    wstring category=value(GetDlgItem(h,202));
    WritePrivateProfileStringW(L"Folders",category.c_str(),IsDlgButtonChecked(h,205)==BST_CHECKED?folder.c_str():nullptr,settingsPath().c_str());
    if(info->overlay){
        Job* added=jobs.back().get();
        DestroyWindow(h);
        if(id==IDOK && indexOf(added)>=0)showTransfer(*added);
    }else EndDialog(h,id);
    return TRUE;
}
struct LinkPrompt {
    Job* job;
    wstring path,page;
    HWND dialog=nullptr;
    bool confirming=false;
};
LinkPrompt* linkPrompt=nullptr;
wstring sourcePage(const Job& j){
    if(!j.source.redirect && validStreamUrl(j.source.url))return j.source.url;
    return youtubeWatch(j.url) || !instagramId(j.url).empty()?j.url:L"";
}
bool waitingForLink(const LinkPrompt& p){
    return !closing && indexOf(p.job)>=0 && p.job->path==p.path && canRelink(*p.job);
}
bool useLink(LinkPrompt& p,const wstring& url,Source source,bool stream,const wstring& ref){
    if(!waitingForLink(p))return false;
    Job& j=*p.job;
    if(!validStreamUrl(url) || (j.url.find(L"https://")==0 && url.find(L"https://")!=0)){
        SetDlgItemTextW(p.dialog,603,L"Use a valid link with the original security level.");return false;
    }
    if(j.resolution && !stream && !youtubeWatch(url) && instagramId(url).empty()){
        SetDlgItemTextW(p.dialog,603,L"Use the original video page or playlist to verify the selected quality.");return false;
    }
    if((youtubeWatch(j.url) && j.url!=url) ||
       (!instagramId(j.url).empty() && !instagramId(url).empty() && instagramId(j.url)!=instagramId(url))){
        SetDlgItemTextW(p.dialog,603,L"That link identifies a different item.");return false;
    }
    if(source.url.empty() && !p.page.empty() && p.page!=url)source={p.page,false};
    if(source.url.empty() && j.source.redirect && sameAsset(j.url,url))source=j.source;
    if(!relink(j,url,source,stream,ref)){
        SetDlgItemTextW(p.dialog,603,L"Cannot change this transfer safely. Use Re-download for a new copy.");return false;
    }
    row(indexOf(&j));save();pump();
    EndDialog(p.dialog,IDOK);
    return true;
}
INT_PTR CALLBACK linkProc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    if(auto brush=dialogColors(msg,wp))return brush;
    auto p=reinterpret_cast<LinkPrompt*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if(msg==WM_INITDIALOG){
        desktopDialog(h);
        p=reinterpret_cast<LinkPrompt*>(lp);SetWindowLongPtrW(h,GWLP_USERDATA,lp);
        p->dialog=h;prompts.push_back(h);
        SetDlgItemTextW(h,601,p->path.c_str());
        EnableWindow(GetDlgItem(h,604),!p->page.empty());
        SendDlgItemMessageW(h,602,EM_SETLIMITTEXT,12000,0);
        if(p->page.empty())SetDlgItemTextW(h,603,L"No source page saved. Paste the new link for this file.");
        return TRUE;
    }
    if(msg==WM_NCDESTROY){
        prompts.erase(std::remove(prompts.begin(),prompts.end(),h),prompts.end());
        if(p)p->dialog=nullptr;
    }
    if(!p)return FALSE;
    if(msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL)){EndDialog(h,IDCANCEL);return TRUE;}
    if(msg!=WM_COMMAND || p->confirming)return FALSE;
    if(LOWORD(wp)==604 && validStreamUrl(p->page)){
        if((INT_PTR)ShellExecuteW(h,L"open",p->page.c_str(),nullptr,nullptr,SW_SHOWNORMAL)<=32)
            SetDlgItemTextW(h,603,L"Could not open the source. Open it in the browser manually.");
        return TRUE;
    }
    if(LOWORD(wp)!=IDOK)return FALSE;
    if(!waitingForLink(*p)){EndDialog(h,IDCANCEL);return TRUE;}
    wstring link=value(GetDlgItem(h,602));
    if(!validStreamUrl(link)){SetDlgItemTextW(h,603,L"Paste a new HTTP or HTTPS link.");return TRUE;}
    if(!sameAsset(p->job->url,link)){
        p->confirming=true;
        int answer=desktopNotice(h,L"The new link could not be matched automatically. Have you verified it points to the same file and quality?",
            L"Confirm replacement link",MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2);
        p->confirming=false;
        if(answer!=IDYES || !waitingForLink(*p))return TRUE;
    }
    useLink(*p,link,{},p->job->stream,p->job->referrer);return TRUE;
}
void refreshDownload(Job& job){
    if(linkPrompt){SetForegroundWindow(linkPrompt->dialog);return;}
    if(!canRelink(job)){
        desktopNotice(job.progressWindow,L"Existing data is being kept. Choose Re-download for a separate copy.",
                    L"Refresh download link",MB_ICONINFORMATION);return;
    }
    LinkPrompt prompt{&job,job.path,sourcePage(job)};
    linkPrompt=&prompt;
    HWND owner=job.progressWindow && !IsIconic(job.progressWindow)?job.progressWindow:window;
    auto result=DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(105),owner,linkProc,(LPARAM)&prompt);
    linkPrompt=nullptr;
    if(result==IDOK && !closing && indexOf(prompt.job)>=0 && prompt.job->path==prompt.path &&
       prompt.job->state!=State::complete)showTransfer(*prompt.job);
}
// Only an explicit new download from the browser can satisfy a waiting dialog.
// Unrelated clicks still go to the normal Save As prompt.
int offerLink(const wstring& url,const wstring& name,const Source& source,DWORD picked,bool stream,const wstring& ref){
    auto p=linkPrompt;
    if(!p || !p->dialog || p->confirming || !waitingForLink(*p))return 0;
    auto& j=*p->job;
    bool sameSource=!source.url.empty() && (source.url==p->page ||
        (source.redirect && j.source.redirect && source.url==j.source.url));
    if(!sameSource && !sameAsset(url,j.url))return 0;
    auto dot=name.find_last_of(L'.');
    auto saved=p->path.find_last_of(L'.');
    if(dot!=wstring::npos && saved!=wstring::npos && _wcsicmp(name.c_str()+dot,p->path.c_str()+saved))return 0;
    if((picked && picked!=j.resolution) || (j.resolution && !stream && instagramId(url).empty() && !youtubeWatch(url)))return 0;
    p->confirming=true;
    SetForegroundWindow(p->dialog);
    wstring question=L"Use this browser download to refresh the saved entry?\n\n"+nameOf(p->path)+L"\n\nBrowser item\n"+name;
    if(!sameAsset(url,j.url))question+=L"\n\nThe links differ. Confirm only if this is the same item and quality.";
    int answer=desktopNotice(p->dialog,question.c_str(),L"Refresh download link",MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION);
    p->confirming=false;
    if(answer!=IDYES || !p->dialog)return 0;
    return useLink(*p,url,source,stream,ref)?1:0;
}
wstring downloadsFolder(){
    const GUID downloads={0x374de290,0x123f,0x4565,{0x91,0x64,0x39,0xc4,0x92,0x5e,0x46,0x7b}};
    using Locate=HRESULT(WINAPI*)(const GUID&,DWORD,HANDLE,wchar_t**);
    auto locate=reinterpret_cast<Locate>(GetProcAddress(GetModuleHandleW(L"shell32.dll"),"SHGetKnownFolderPath"));
    wchar_t* folder=nullptr;if(!locate || FAILED(locate(downloads,0,nullptr,&folder)))return {};
    wstring result(folder);CoTaskMemFree(folder);return result;
}
int promptDownload(const wstring& url,const wstring& name,bool browserFile,const wstring& direct=L"",bool manual=false,DWORD picked=0,bool stream=false,const wstring& ref=L"",const wstring& title=L"",Source source={},const wstring& tracks=L"",const std::vector<DWORD>& levels={}){
    if(!manual && linkPrompt){
        bool useDirect=!picked && !direct.empty();
        if(offerLink(useDirect?direct:url,titledName(title,name),useDirect?Source{url,false}:source,picked,stream,ref))return 1;
    }
    const bool overlay=!manual && !browserFile;
    if(overlay){
        for(const auto& pair:overlayPrompts){
            const auto& pending=*pair.second;
            if(pending.url==url && pending.direct==direct && pending.selectedSize==picked &&
               pending.referrer==ref && pending.stream==stream){
                presentInfo(pair.first);return 1;
            }
        }
    }
    wstring folder=downloadsFolder();
    if(folder.empty())return false;
    DownloadInfo info{url,titledName(title,name),folder,browserFile,std::move(source)};
    info.useMetadata=title.empty();
    if(!manual && trayReady && IsWindowVisible(window) && !IsIconic(window))ShowWindow(window,SW_HIDE);
    info.direct=direct;
    info.browserTracks=tracks;
    info.playerLevels=levels;
    info.stream=stream;info.referrer=ref;
    info.selectedSize=picked;
    if(overlay){
        info.overlay=true;
        auto pending=std::make_shared<DownloadInfo>(std::move(info));
        HWND h=CreateDialogParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(101),nullptr,infoProc,(LPARAM)pending.get());
        if(!h)return 0;
        overlayPrompts.emplace(h,pending);
        presentInfo(h);
        return 1;
    }
    INT_PTR result=DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(101),nullptr,infoProc,(LPARAM)&info);
    if(result==IDOK)showTransfer(*jobs.back());
    if(result==IDCANCEL)return 2;
    return result==IDOK || result==208;
}
int captureFile(wstring payload,Source source){
    const wstring marker=L"\nOVERLAY";
    bool overlay=payload.size()>marker.size() && payload.compare(payload.size()-marker.size(),marker.size(),marker)==0;
    if(overlay)payload.resize(payload.size()-marker.size());
    auto split=payload.find(L'\n');
    if(split==wstring::npos || !split || split>200)return false;
    wstring name=payload.substr(0,split),url=payload.substr(split+1);
    if(name.find_first_of(L"<>:\"/\\|?*")!=wstring::npos || name==L"." || name==L".." ||
       std::any_of(name.begin(),name.end(),[](wchar_t c){return c<32;}) ||
       url.find_first_of(L"\r\n")!=wstring::npos ||
       (url.find(L"https://")!=0 && url.find(L"http://")!=0))return false;
    return promptDownload(url,name,!overlay,L"",false,0,false,L"",L"",std::move(source));
}
#include "planner.h"
#include "context_menu.h"
#include "browser_setup.h"
void dashboardMenu(int id){
    HWND button=GetDlgItem(window,moreId);
    RECT rc{};GetWindowRect(button,&rc);
    HMENU menu=CreatePopupMenu();
    int sel=selected();
    Job* j=sel>=0?jobs[sel].get():nullptr;
    std::deque<MenuEntry> entries;
    std::deque<wstring> labels;
    auto option=[&](int command,const wchar_t* label,bool enabled=true){
        HWND tool=GetDlgItem(window,command);
        bool ok=enabled && (!tool || IsWindowEnabled(tool));
        labels.emplace_back(label);
        auto& name=labels.back();
        name.erase(std::remove(name.begin(),name.end(),L'&'),name.end());
        auto split=name.find(L'\t');const wchar_t* key=nullptr;
        if(split!=wstring::npos){name[split]=0;key=name.c_str()+split+1;}
        entries.push_back({name.c_str(),key});
        AppendMenuW(menu,MF_OWNERDRAW|(ok?MF_ENABLED:MF_GRAYED),command,(LPCWSTR)&entries.back());
    };
    auto divider=[&](){
        entries.push_back({nullptr,nullptr});
        AppendMenuW(menu,MF_OWNERDRAW|MF_GRAYED,0,(LPCWSTR)&entries.back());
    };
    menuSurface(menu);
    switch(id){
    case moreId:
        option(batchId,L"Batch download...");option(schedulerId,L"Scheduler...");
        option(browserSetupId,L"Browser setup...");divider();
        option(tasksMenu,L"Tasks...");option(fileMenu,L"File...");option(downloadsMenu,L"Downloads...");
        option(viewMenu,L"View...");option(helpMenu,L"Help...");divider();
        option(folderId,L"Open folder");option(redownloadId,L"Re-download");option(clearDoneId,L"Clear completed...");
        break;
    case tasksMenu:
        option(addId,L"&Add URL...\tCtrl+N");option(batchId,L"&Batch download...");option(redownloadId,L"&Re-download");
        divider();option(removeId,L"&Delete...\tDel");option(clearDoneId,L"Clear completed entries...");
        break;
    case fileMenu:
        option(openId,L"&Open",j && j->state==State::complete);option(folderId,L"Open &folder");
        option(detailsId,L"Show &progress\tEnter");break;
    case downloadsMenu:
        option(priorityId,L"Priority...");
        option(settingsId,L"Settings...");option(schedulerId,L"Scheduler...");divider();
        option(resumeId,L"&Resume / Retry");option(pauseId,L"&Pause");
        option(cancelId,L"&Cancel download",j && !j->cancelling && j->state!=State::complete && j->state!=State::cancelled);
        divider();option(resumeAllId,L"Resume all paused");option(pauseAllId,L"Pause all downloads");break;
    case viewMenu:
        option(findId,L"&Search\tCtrl+F");option(themeId,isLight?L"Dark mode":L"Light mode");
        option(newestId,L"Newest first");
        CheckMenuItem(menu,newestId,MF_BYCOMMAND|(newestFirst?MF_CHECKED:MF_UNCHECKED));
        divider();
        for(int tab=allTab;tab<=failedTab;++tab)option(tab,value(GetDlgItem(window,tab)).c_str());
        if(currentTab<=failedTab)CheckMenuRadioItem(menu,allTab,failedTab,currentTab,MF_BYCOMMAND);
        divider();option(resetDeleteId,L"Reset delete choice",savedRemoval()!=Removal::ask);
        break;
    case priorityId:
        if(!j){DestroyMenu(menu);return;}
        for(int k=0;k<3;++k)option(priorityLowId+k,priorities[k]);
        option(priorityAutoId,L"Auto");
        CheckMenuRadioItem(menu,priorityLowId,priorityAutoId,j->automatic?priorityAutoId:priorityLowId+j->priority,MF_BYCOMMAND);break;
    case helpMenu:option(shortcutsId,L"Keyboard shortcuts");option(browserDisconnectId,L"Disconnect browsers...");break;
    }
    int cmd=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_LEFTALIGN,rc.left,rc.bottom,0,window,nullptr);
    DestroyMenu(menu);
    if(!cmd || closing)return;
    // The clicked transfer may have left the filtered view while the menu was open.
    if(cmd==openId || cmd==detailsId || cmd==redownloadId || cmd==removeId || cmd==folderId ||
       cmd==pauseId || cmd==resumeId || cmd==cancelId || (cmd>=priorityLowId && cmd<=priorityAutoId)){
        if(selected()<0 || jobs[selected()].get()!=j)return;
    }
    SendMessageW(window,WM_COMMAND,cmd,0);
}
bool changeGroupMember(Job& j,bool pause,unsigned batch){
    if(j.cancelling || (batch && j.batch!=batch))return false;
    if(pause && (activeTransfer(j.state) || (batch && j.state==State::waiting))){
        j.pauseByUser();
    }else if(!pause && j.state==State::paused){
        j.state=j.resumeToQueue?State::waiting:State::queued;
        j.resumeToQueue=false;
    }else return false;
    return true;
}
void changeAll(bool pause,unsigned batch=0){
    for(size_t i=0;i<jobs.size();++i){
        if(changeGroupMember(*jobs[i],pause,batch))row(i);
    }
    if(pause)pump(true);else tickSchedule(true);
}
void clearCompleted(){
    if(desktopNotice(window,L"Remove all completed entries from the entire history?\nFiles will stay on disk.",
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
    if(auto brush=dialogColors(msg,wp))return brush;
    if(msg==WM_INITDIALOG){
        desktopDialog(h);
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
wstring downloadName(const wstring& url){
    wstring ig=instagramId(url),path=url.substr(0,url.find_first_of(L"?#"));
    wstring name=path.find(L'/',path.find(L"://")+3)==wstring::npos?L"":safeTitle(nameOf(path));
    if(youtubeWatch(url))name=L"YouTube - "+url.substr(url.size()-11)+L".mp4";
    else if(!ig.empty())name=L"Instagram - "+ig+L".mp4";
    bool playlist=adaptive::manifestUrl(url);
    if(playlist)name=name.substr(0,name.find_last_of(L'.'))+L".mp4";
    return name.empty()?L"download":name;
}
#include "batch_dialog.h"
void addAddress(){
    wstring url;
    if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(104),window,addressProc,(LPARAM)&url)!=IDOK || closing)return;
    wstring name=downloadName(url);
    bool playlist=adaptive::manifestUrl(url);
    promptDownload(url,name.empty()?L"download":name,false,L"",true,0,playlist);
}
LRESULT CALLBACK proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    static bool flushPending=false;
    if(taskbarCreated && msg==taskbarCreated && !closing){installTray(hwnd);return 0;}
    switch(msg) {
    case WM_APP+20:
        if(!closing && IsWindowVisible(hwnd)){
            int start=ListView_GetTopIndex(list);
            int end=std::min(int(visibleJobs.size()),start+ListView_GetCountPerPage(list)+2);
            for(int k=std::max(0,start);k<end;++k){
                auto& art=visibleJobs[k]->artwork;
                if(art && !art->painted && art->ready.load()){
                    art->painted=true;
                    ListView_RedrawItems(list,k,k);
                }
            }
        }
        return 0;
    case WM_APP+19:return isLight?1:2;
    case WM_APP+6:return closing?0:0x444D5101;
    case WM_APP+7:return closing?0:0x444D4D01;
    case showManagerMsg:showManager(hwnd);return 0;
    case WM_TIMECHANGE:
        PostMessageW(hwnd,WM_TIMER,13,0);return 0;
    case WM_POWERBROADCAST:
        if(wp==PBT_APMRESUMEAUTOMATIC || wp==PBT_APMRESUMESUSPEND)PostMessageW(hwnd,WM_TIMER,13,0);
        return TRUE;
    case WM_TIMER:
        if(wp==17){
            KillTimer(hwnd,17);flushPending=false;
            for(size_t k=0;k<jobs.size();++k)if(jobs[k]->rowPending){
                jobs[k]->rowPending=false;
                if(!closing)row(int(k));
            }
            return 0;
        }
        if(wp==14){
            bool pending=false,released=false;
            for(auto& j:jobs)if(j->cleanupRetries){
                finishCancellation(*j);
                if(j->cleanupRetries)pending=true;else released=true;
            }
            if(!pending)KillTimer(hwnd,14);
            if(closing){if(!runningCount())DestroyWindow(hwnd);}
            else if(released)pump();
            return 0;
        }
        if(wp==10 && !closing)installTray(hwnd);
        if(wp==12)expirePreviews();
        if(wp==13 && !closing){
            tickSchedule();balanceBandwidth();updateTotalSpeed();
            for(auto& j:jobs)if(!j->running() && j->preparation &&
                GetTickCount()-j->preparation->created>=(j->preparation->resumeSnapshot?600000u:120000u))j->preparation.reset();
        }
        return 0;
    case trayMsg:
        if(!closing && wp==1){
            if(lp==WM_LBUTTONUP || lp==WM_LBUTTONDBLCLK)showManager(hwnd);
            if(lp==WM_RBUTTONUP)trayMenu(hwnd);
        }
        return 0;
    case WM_CREATE:{
        setLeapIcons(hwnd);
        window=hwnd;
        summary=ctl(L"Static",L"",SS_RIGHT);totalSpeed=ctl(L"Static",L"",SS_RIGHT);
        createDashboardTools();
        searchProc=reinterpret_cast<WNDPROC>(SetWindowLongPtrW(searchBox,GWLP_WNDPROC,(LONG_PTR)searchHint));
        list=ctl(WC_LISTVIEWW,L"",LVS_REPORT|LVS_SHOWSELALWAYS|LVS_OWNERDRAWFIXED|LVS_NOSORTHEADER|WS_TABSTOP);
        originalListProc=(WNDPROC)SetWindowLongPtrW(list,GWLP_WNDPROC,(LONG_PTR)selectionProc);
        ListView_SetExtendedListViewStyle(list,0x10000|LVS_EX_FULLROWSELECT|LVS_EX_LABELTIP);
        for(int i=0;i<columnCount;++i){LVCOLUMNW col{};col.mask=LVCF_TEXT|LVCF_WIDTH;col.cx=100;col.pszText=const_cast<wchar_t*>(headings[i]);ListView_InsertColumn(list,i,&col);}
        int order[]={0,4,1,2,3,5,7,6,8,rowActionsColumn};
        ListView_SetColumnOrderArray(list,columnCount,order);
        HWND header=ListView_GetHeader(list);
        if(header)headerProc=reinterpret_cast<WNDPROC>(SetWindowLongPtrW(header,GWLP_WNDPROC,(LONG_PTR)dashboardHeader));
        SetTimer(hwnd,13,1000,nullptr);
        emptyList=ctl(L"Static",L"",SS_CENTER);
        detail=ctl(L"Static",L"",SS_PATHELLIPSIS|SS_NOPREFIX);
        for(HWND control:{summary,detail,list,searchBox,emptyList})SendMessageW(control,WM_SETFONT,(WPARAM)uiText,FALSE);
        SendMessageW(totalSpeed,WM_SETFONT,(WPARAM)uiStrong,FALSE);
        applyTheme(isLight);
        newestFirst=!history.empty() && GetPrivateProfileIntW(L"Dashboard",L"NewestFirst",0,settingsPath().c_str())==1;
        load();loadSchedule();refreshView(allTab);PostMessageW(hwnd,WM_TIMER,13,0);SetFocus(list);return 0;
    }
    case WM_SIZE:
        if(wp!=SIZE_MINIMIZED)layout(LOWORD(lp),HIWORD(lp));
        return 0;
    case WM_GETMINMAXINFO:((MINMAXINFO*)lp)->ptMinTrackSize=POINT{944,535};return 0;
    case WM_ERASEBKGND:return TRUE;
    case WM_PAINT:paintDashboard(hwnd);return 0;
    case WM_MEASUREITEM:{
        auto measure=reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
        if(measure->CtlType==ODT_MENU && measure->itemData){
            auto e=reinterpret_cast<MenuEntry*>(measure->itemData);
            measure->itemWidth=283;measure->itemHeight=e->label?32:7;return TRUE;
        }
        if(measure->CtlType==ODT_LISTVIEW){measure->itemHeight=52;return TRUE;}
        break;
    }
    case WM_CTLCOLORSTATIC:case WM_CTLCOLOREDIT:{
        bool edit=msg==WM_CTLCOLOREDIT;HDC dc=(HDC)wp;
        SetTextColor(dc,(HWND)lp==totalSpeed?colors.blue:edit?colors.text:colors.subtle);
        bool surface=true;SetBkColor(dc,surface?colors.surface:colors.canvas);
        return (LRESULT)(surface?field:background);
    }
    case WM_DRAWITEM:{
        auto d=reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        if(d->CtlType==ODT_MENU && d->itemData){paintEntry(*d);return TRUE;}
        if(d->CtlType==ODT_BUTTON){dashboardButton(*d);return TRUE;}
        if(d->CtlType==ODT_LISTVIEW && d->hwndItem==list){dashboardRow(*d);return TRUE;}
        break;
    }
    case WM_CONTEXTMENU:{
        if((HWND)wp!=list || closing)break;
        POINT pt{short(LOWORD(lp)),short(HIWORD(lp))};
        int i=ListView_GetNextItem(list,-1,LVNI_SELECTED|LVNI_FOCUSED);
        if(i<0)i=ListView_GetNextItem(list,-1,LVNI_SELECTED);
        if(pt.x==-1 && pt.y==-1){
            RECT rc{};if(i<0 || !ListView_GetItemRect(list,i,&rc,LVIR_BOUNDS))return 0;
            pt={rc.left+24,rc.bottom};ClientToScreen(list,&pt);
        }else{
            LVHITTESTINFO hit{};hit.pt=pt;ScreenToClient(list,&hit.pt);
            i=ListView_SubItemHitTest(list,&hit);if(i<0)return 0;
            if(!ListView_GetItemState(list,i,LVIS_SELECTED))selectRange(i,i);
            else ListView_SetItemState(list,i,LVIS_FOCUSED,LVIS_FOCUSED);
        }
        if(size_t(i)>=visibleJobs.size())return 0;
        Job* target=visibleJobs[i];
        int cmd=contextCommand(hwnd,pt,*target);
        if(cmd && selected()>=0 && jobs[selected()].get()==target)SendMessageW(hwnd,WM_COMMAND,cmd,0);
        return 0;
    }
    case WM_NOTIFY:{
        auto notice=reinterpret_cast<NMHDR*>(lp);
        if(notice->hwndFrom!=list)break;
        if(notice->code==UINT(NM_DBLCLK)){
            int rowId=reinterpret_cast<NMITEMACTIVATE*>(lp)->iItem;
            if(rowId>=0 && size_t(rowId)<visibleJobs.size()){
                Job& target=*visibleJobs[rowId];
                if(!doubleOpens)showProperties(target);
                else if(target.state==State::complete)SendMessageW(hwnd,WM_APP+8,openId,(LPARAM)&target);
                else showTransfer(target);
            }
        }else if(notice->code==LVN_ITEMCHANGED)actions();
        return 0;
    }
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
            for(auto& job:jobs)if(job->progressWindow)SendMessageW(job->progressWindow,WM_THEMECHANGED,0,0);
            for(auto& p:overlayPrompts)RedrawWindow(p.first,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN);
            if(!history.empty() && !WritePrivateProfileStringW(L"Dashboard",L"Theme",isLight?L"1":L"0",settingsPath().c_str()))
                SetWindowTextW(detail,L"Could not save the theme preference.");
            return 0;
        }
        int id=LOWORD(wp),i=msg==WM_APP+8?indexOf(reinterpret_cast<Job*>(lp)):selected();
        if(msg==WM_COMMAND && (id==browserSetupId || id==browserDisconnectId)){
            browserSetup(hwnd,id==browserSetupId);return 0;
        }
        if(id==queueViewId){refreshView(queuedTab);InvalidateRect(hwnd,nullptr,FALSE);SetFocus(list);return 0;}
        if(id==schedulerId || id==settingsId){
            DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(id==settingsId?108:109),hwnd,plannerProc,id);
            return 0;
        }
        if(id==resetDeleteId){saveRemoval(Removal::ask);return 0;}
        if(id==newestId){
            newestFirst=!newestFirst;refreshView(currentTab);
            if(!history.empty() && !WritePrivateProfileStringW(L"Dashboard",L"NewestFirst",newestFirst?L"1":L"0",settingsPath().c_str()))
                SetWindowTextW(detail,L"Could not save sort preference.");
            return 0;
        }
        if(id==moreId || (id>=tasksMenu && id<=helpMenu) || id==priorityId){dashboardMenu(id);return 0;}
        if(id>=allTab && id<=programTab){refreshView(id);InvalidateRect(hwnd,nullptr,FALSE);SetFocus(list);return 0;}
        if(id==batchId){DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(111),hwnd,batchProc,0);return 0;}
        if(id==addId){addAddress();return 0;}
        if(id==findId){SetFocus(searchBox);SendMessageW(searchBox,EM_SETSEL,0,-1);return 0;}
        if(id==pauseAllId || id==resumeAllId){changeAll(id==pauseAllId);return 0;}
        if(id==clearDoneId){clearCompleted();return 0;}
        if(id==shortcutsId){
            desktopNotice(hwnd,L"Ctrl+N     Add URL\nCtrl+F      Search downloads\nCtrl+A     Select all visible downloads\nCtrl+M     Move or rename a completed file\nAlt+Enter     Download properties\nDrag or Shift+click     Select a range\nCtrl+click     Toggle a row\nEsc           Clear search\nEnter        Show progress for the focused file\nDelete      Remove selected downloads\nShift+Delete     Permanently delete files and entries",
                L"Keyboard shortcuts",MB_OK|MB_ICONINFORMATION);return 0;
        }
        if(i<0 || size_t(i)>=jobs.size())return 0;
        Job& j=*jobs[i];
        if(id==doubleOpenId || id==doublePropertiesId){
            doubleOpens=id==doubleOpenId;
            if(history.empty() || !WritePrivateProfileStringW(L"Dashboard",L"DoubleClickOpen",doubleOpens?L"1":L"0",settingsPath().c_str()))
                desktopNotice(hwnd,L"Double-click preference changed for this session only.",L"Flash Download Manager",MB_ICONWARNING);
            return 0;
        }
        if(id==propertiesId){showProperties(j);return 0;}
        if(id==pauseBatchId || id==resumeBatchId){
            if(j.batch)changeAll(id==pauseBatchId,j.batch);
            return 0;
        }
        if(id==openWithId){openWith(j);return 0;}
        if(id==moveFileId){if(ListView_GetSelectedCount(list)==1)moveDownload(j);return 0;}
        if(id==queueNowId || id==queueLaterId || id==unqueueId){queueSelection(id);return 0;}
        if(id==removeId){requestRemoval();return 0;}
        if(msg==WM_COMMAND && ListView_GetSelectedCount(list)>1 &&
           (id==pauseId || id==resumeId || (id>=priorityLowId && id<=priorityAutoId))){
            auto picked=selection();
            for(auto p:picked){
                int idx=indexOf(p);
                if(idx<0 || p->cancelling || p->state==State::complete)continue;
                if(id==pauseId){
                    if(activeTransfer(p->state))p->pauseByUser();
                }else if(id==resumeId){
                    if(p->state==State::cancelled){redownload(*p);continue;}
                    if(resumableState(p->state) || p->state==State::failed){p->resumeToQueue=false;p->state=State::queued;}
                }else{
                    p->automatic=id==priorityAutoId;
                    if(!p->automatic)p->priority=id-priorityLowId;
                    if(p->progressWindow)SendDlgItemMessageW(p->progressWindow,11,CB_SETCURSEL,id-priorityLowId,0);
                }
                row(idx);
            }
            balanceBandwidth();save();pump();return 0;
        }
        if(j.cancelling)return 0;
        if(id==redownloadId){redownload(j);return 0;}
        if(id==refreshId){refreshDownload(j);return 0;}
        if(id>=priorityLowId && id<=priorityAutoId){
            j.automatic=id==priorityAutoId;
            if(!j.automatic)j.priority=id-priorityLowId;
            if(j.progressWindow)SendDlgItemMessageW(j.progressWindow,11,CB_SETCURSEL,id-priorityLowId,0);
            balanceBandwidth();row(i);save();return 0;
        }
        if(id==cancelId){confirmCancel(j);return 0;}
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
        if(id==pauseId){pauseTransfer(j);return 0;}
        if(id==resumeId && j.state==State::cancelled){redownload(j);return 0;}
        if(id==resumeId && (resumableState(j.state) || j.state==State::failed)){j.resumeToQueue=false;j.state=State::queued;pump();}
        else return 0;
        row(i);actions();save();return 0;
    }
    case progressMsg:{
        auto active=reinterpret_cast<Job*>(wp);
        if(indexOf(active)<0 || !active->running())return 0;
        auto& j=*active;
        std::map<int,Connection> pending;
        Progress snapshot{};
        bool available;
        {
            TransferUpdates::Guard guard(j.updates);
            pending.swap(j.updates.connections);
            snapshot=j.updates.progress;available=j.updates.hasProgress;
            j.updates.posted=j.updates.hasProgress=false;
        }
        for(auto& entry:pending){
            if(entry.first<1)continue;
            size_t index=j.attemptBase+entry.first-1;
            if(index>=j.connections.size())j.connections.resize(index+1);
            j.connections[index]=std::move(entry.second);
        }
        if(!available)return 0;
        auto p=&snapshot;DWORD now=GetTickCount();
        if(j.samples.empty() || now-j.sampled>=200){
            if(!j.samples.empty() && p->network<j.samples.back().second)j.samples.clear();
            if(!j.samples.empty() && p->network>j.samples.back().second)j.lastData=now;
            j.samples.emplace_back(now,p->network);
            while(j.samples.size()>1 && now-j.samples[1].first>=4000)j.samples.pop_front();
            DWORD elapsed=now-j.samples.front().first;
            j.speed=elapsed>=800?1000.0*(p->network-j.samples.front().second)/elapsed:0;
            j.sampled=now;
        }
        if(j.reconnecting && !p->bytes && !p->finishing)return 0;
        const bool firstBytes=(!j.received || j.reconnecting) && p->bytes>0;
        j.reconnecting=false;
        bool retainTotal=mediaJob(j) && p->total<=0 && j.total>p->bytes;
        j.estimated=retainTotal || p->estimated;j.finishing=p->finishing;
        j.segmentsDone=p->segmentsDone;j.segmentsTotal=p->segmentsTotal;
        j.received=p->bytes;if(!retainTotal)j.total=p->total;
        if(firstBytes && j.progressWindow)PostMessageW(j.progressWindow,WM_TIMER,1,0);
        // Coalesce concurrent worker notifications into one short UI pass.
        j.rowPending=true;
        if(!flushPending)flushPending=SetTimer(hwnd,17,100,nullptr)!=0;
        if(!flushPending){j.rowPending=false;row(indexOf(active));}
        return 0;
    }
    case doneMsg:{
        auto finished=reinterpret_cast<Job*>(wp);
        if(indexOf(finished)<0 || !finished->running())return 0;
        // Completion is sent synchronously for job lifetime safety. It can
        // overtake posted progress, so drain the last snapshot first.
        SendMessageW(hwnd,progressMsg,wp,0);
        auto r=(Result*)lp;
        // The engine uses a shared stop signal. Cancel takes precedence over
        // its paused result, but never removes a file already finalized.
        if(finished->state==State::cancelling && r->state!=State::complete){
            finished->finishing=false;finished->speed=0;
            finishCancellation(*finished);
            if(closing){if(!runningCount())DestroyWindow(hwnd);}else pump();
            return 0;
        }
        finished->state=r->state;finished->error=r->error;finished->speed=0;
        if(finished->returnToQueue && r->state==State::paused)finished->state=State::waiting;
        finished->scheduled=finished->returnToQueue=false;
        for(auto& c:finished->connections)if(c.state==L"Receiving" || c.state==L"Connecting"){
            c.state=stateName(finished->state);
        }
        finished->finishing=false;finished->needsLink=r->needsLink;
        // Include durable out-of-order blocks when restoring paused progress.
        if(resumableState(finished->state) && !mediaJob(*finished))
            finished->received=savedDirectBytes(finished->path,fileSize(finished->path+L".part"));
        else if(resumableState(finished->state) && !finished->legacyMedia && youtubeWatch(finished->url)){
            auto saved=savedMediaBytes(*finished);
            if(saved && (finished->total<=0 || saved<=finished->total))finished->received=saved;
        }
        if(!r->replacement.empty() && !finished->stop.load() && finished->state==State::failed &&
           !finished->refreshed && sameAsset(finished->url,r->replacement))
            relink(*finished,r->replacement,finished->source,finished->stream,finished->referrer);
        if(finished->state==State::complete){finished->estimated=false;finished->total=finished->received=fileSize(finished->path);}
        if(finished->pendingRemoval!=Removal::ask)finishRemoval(*finished,finished->pendingRemoval);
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
        if(url.find(L'\0')!=wstring::npos)return FALSE;
        Source source;
        if(data->dwData==0x46494c31 || data->dwData==0x56494431 || data->dwData==0x4D454431){
            auto marker=url.rfind(L'\n');
            if(marker!=wstring::npos){
                bool redirect=url.compare(marker,10,L"\nREDIRECT=")==0;
                if(redirect || url.compare(marker,6,L"\nPAGE=")==0){
                    source={url.substr(marker+(redirect?10:6)),redirect};
                    if(!validStreamUrl(source.url) || source.url.size()>4096 ||
                       (redirect && (data->dwData!=0x46494c31 || source.url.find(L"https://")!=0)))return FALSE;
                    url.resize(marker);
                }
            }
        }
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
            return promptDownload(url,L"Video - "+host+L".mp4",false,L"",false,wp,true,ref,title,source);
        }
        if(data->dwData==0x51525931)return previewSize(url,wp);
        if(data->dwData==0x46494c31)return captureFile(url,source);
        auto pageEnd=url.find(L'\n');
        if(pageEnd!=wstring::npos && youtubeWatch(url.substr(0,pageEnd))){
            auto page=url.substr(0,pageEnd);
            std::vector<DWORD> levels;
            auto marker=url.find(L"\nLEVELS=",pageEnd);
            if(marker!=wstring::npos){
                std::wistringstream input(url.substr(marker+8));
                url.resize(marker);
                wstring value;
                while(std::getline(input,value,L',')){
                    if(value.empty() || value.size()>4 || value.find_first_not_of(L"0123456789")!=wstring::npos ||
                       levels.size()>=32 || _wtoi(value.c_str())<96)return FALSE;
                    DWORD level=_wtoi(value.c_str());
                    if(std::find(levels.begin(),levels.end(),level)==levels.end())levels.push_back(level);
                }
                if(levels.size()<2)return FALSE;
            }
            wstring tracks;
            if(url!=page){
                if(!wp || url.compare(pageEnd,8,L"\nTRACKS=")!=0)return FALSE;
                tracks=url.substr(pageEnd+8);
            }
            return promptDownload(page,L"Video - YouTube-"+page.substr(page.size()-11)+L".mp4",
                false,L"",false,wp,false,L"",title,{},tracks,levels);
        }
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
            return promptDownload(url,L"Photo - "+photo+ext,false,L"",false,0,false,L"",title,source);
        }
        if(_wcsicmp(ext.c_str(),L".mp4") && _wcsicmp(ext.c_str(),L".webm"))return FALSE;
        wstring stem=L"Video - "+base.substr(0,std::min<size_t>(dot,72));
        for(auto& c:stem)if(c<32 || wcschr(L"<>:\"/\\|?*",c))c=L'_';
        return promptDownload(url,stem+ext,false,L"",false,wp,false,L"",title,source);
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
        closeOverlayPrompts();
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
    doubleOpens=!history.empty() && GetPrivateProfileIntW(L"Dashboard",L"DoubleClickOpen",0,settingsPath().c_str())!=0;
    font=CreateFontW(-16,0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
    transferFont=CreateFontW(-14,0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
    dialogTitle=CreateFontW(-18,0,0,0,FW_SEMIBOLD,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
    largeTitle=CreateFontW(-24,0,0,0,FW_BOLD,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
    uiText=CreateFontW(-15,0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
    uiStrong=CreateFontW(-14,0,0,0,FW_SEMIBOLD,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe UI");
    uiIcon=CreateFontW(-17,0,0,0,FW_NORMAL,0,0,0,DEFAULT_CHARSET,0,0,CLEARTYPE_QUALITY,0,L"Segoe MDL2 Assets");
    isLight=history.empty() || GetPrivateProfileIntW(L"Dashboard",L"Theme",1,settingsPath().c_str())==1;
    WNDCLASSW wc{};wc.hInstance=instance;wc.lpfnWndProc=proc;wc.lpszClassName=L"DownloadManagerLibrary";wc.hCursor=LoadCursor(nullptr,IDC_ARROW);
    wc.hIcon=leapIcon(false);
    RegisterClassW(&wc);
    WNDCLASSW transfer=wc;transfer.lpfnWndProc=transferProc;transfer.lpszClassName=L"DownloadTransfer";transfer.hbrBackground=(HBRUSH)(COLOR_BTNFACE+1);RegisterClassW(&transfer);
    HWND h=CreateWindowW(wc.lpszClassName,L"Flash",WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN,CW_USEDEFAULT,CW_USEDEFAULT,1190,710,nullptr,nullptr,instance,nullptr);
    if(!h)return 1;
    installTray(h);
    // Consume STARTUPINFO's hidden first-show state on the tray window,
    // so the first file dialog cannot accidentally inherit SW_HIDE.
    ShowWindow(h,popup?SW_HIDE:show);MSG m;
    while(GetMessageW(&m,nullptr,0,0)>0){
        if(m.hwnd==list && IsWindowEnabled(h) &&
           ((m.message==WM_SYSKEYDOWN && m.wParam==VK_RETURN && (m.lParam&(1L<<29))) ||
            (m.message==WM_KEYDOWN && m.wParam=='M' && (GetKeyState(VK_CONTROL)&0x8000)))){
            if(!(m.lParam&(1L<<30)))SendMessageW(h,WM_COMMAND,m.wParam=='M'?moveFileId:propertiesId,0);
            continue;
        }
        if(m.message==WM_KEYDOWN && GetAncestor(m.hwnd,GA_ROOT)==h && IsWindowEnabled(h)){
            if(m.wParam=='A' && (GetKeyState(VK_CONTROL)&0x8000) && m.hwnd!=searchBox){
                if(!(m.lParam&(1L<<30)) && !visibleJobs.empty()){
                    SetFocus(list);selectRange(0,int(visibleJobs.size())-1);
                }
                continue;
            }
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
            // Ignore auto-repeat so a second selection is never removed.
            if(!(m.lParam&(1L<<30)) && IsWindowEnabled(h)){
                if(GetKeyState(VK_SHIFT)&0x8000)requestRemoval(true);
                else SendMessageW(h,WM_COMMAND,removeId,0);
            }
            continue;
        }
        HWND root=GetAncestor(m.hwnd,GA_ROOT);
        HWND dialog=root && (overlayPrompts.count(root) || GetPropW(root,L"DMCompletion") || GetPropW(root,L"DMTransfer"))?root:h;
        if(!IsDialogMessageW(dialog,&m)){TranslateMessage(&m);DispatchMessageW(&m);}
    }
    DeleteObject(dialogTitle);DeleteObject(largeTitle);DeleteObject(uiText);DeleteObject(uiStrong);DeleteObject(uiIcon);DeleteObject(transferFont);
    if(pdfLabel)DeleteObject(pdfLabel);
    for(auto& entry:icons)if(entry.second)DestroyIcon(entry.second);
    DeleteObject(font);DeleteObject(background);DeleteObject(field);CloseHandle(guard);return 0;
}
















