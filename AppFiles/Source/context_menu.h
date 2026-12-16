#pragma once
enum { openWithId=2201,moveFileId,queueNowId,queueLaterId,unqueueId,doubleOpenId,doublePropertiesId,propertiesId,
       pauseBatchId,resumeBatchId };
bool doubleOpens=false;
bool existingDownload(const Job& j){
    if(j.state!=State::complete || j.cancelling)return false;
    DWORD a=GetFileAttributesW(j.path.c_str());
    return a!=INVALID_FILE_ATTRIBUTES && !(a&FILE_ATTRIBUTE_DIRECTORY);
}
void openWith(const Job& j){
    if(!existingDownload(j))return;
    // Use the Windows application picker. Never pass a filename through a shell command.
    struct Picker {LPCWSTR file,category;DWORD flags;};
    using Pick=HRESULT(WINAPI*)(HWND,const Picker*);
    auto pick=reinterpret_cast<Pick>(GetProcAddress(GetModuleHandleW(L"shell32.dll"),"SHOpenWithDialog"));
    wstring path=j.path;
    Picker options{path.c_str(),nullptr,4}; // OAIF_EXEC
    HRESULT hr=pick?pick(window,&options):E_NOTIMPL;
    if(FAILED(hr) && hr!=HRESULT_FROM_WIN32(ERROR_CANCELLED))
        desktopNotice(window,L"Windows could not open the application picker.",L"Open with",MB_ICONWARNING);
}
void moveDownload(Job& j){
    if(!existingDownload(j)){
        desktopNotice(window,L"Select an existing completed file to move or rename.",L"Move/Rename",MB_ICONINFORMATION);return;
    }
    const wstring old=j.path;
    wchar_t path[MAX_PATH]={};lstrcpynW(path,old.c_str(),MAX_PATH);
    OPENFILENAMEW dlg{};dlg.lStructSize=sizeof(dlg);dlg.hwndOwner=window;
    dlg.lpstrTitle=L"Move/Rename";dlg.lpstrFile=path;dlg.nMaxFile=MAX_PATH;
    dlg.lpstrFilter=L"All files\0*.*\0";dlg.Flags=OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_NOREADONLYRETURN;
    if(!GetSaveFileNameW(&dlg) || closing || indexOf(&j)<0 || old!=j.path || !existingDownload(j))return;
    wstring dest=path;
    if(dest==old)return;
    auto from=nameOf(old),to=nameOf(dest);
    auto dot=from.find_last_of(L'.');
    if(dot!=wstring::npos && to.find(L'.')==wstring::npos)dest+=from.substr(dot);
    if(dest==old)return;
    bool same=!_wcsicmp(old.c_str(),dest.c_str());
    if(dest.size()>=MAX_PATH || dest.find(L':',2)!=wstring::npos ||
       (!same && (occupied(dest) || hasTransferData(dest)))){
        desktopNotice(window,L"Choose an unused file name and location.",L"Move/Rename",MB_ICONWARNING);return;
    }
    // Never replace an existing destination, including a race after the picker.
    if(!MoveFileExW(old.c_str(),dest.c_str(),MOVEFILE_COPY_ALLOWED|MOVEFILE_WRITE_THROUGH)){
        desktopNotice(window,L"Windows could not move this file. Check the destination and close any app using it.",L"Move/Rename",MB_ICONWARNING);return;
    }
    j.path=dest;
    if(j.progressWindow)SetDlgItemTextW(j.progressWindow,transfer::destination,dest.c_str());
    row(indexOf(&j));actions();save();
}
struct FileDetails { Job* job;wstring path; };
INT_PTR CALLBACK propertiesProc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    if(auto brush=dialogColors(msg,wp))return brush;
    auto d=reinterpret_cast<FileDetails*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if(msg==WM_INITDIALOG){
        desktopDialog(h);
        d=reinterpret_cast<FileDetails*>(lp);SetWindowLongPtrW(h,GWLP_USERDATA,lp);
        auto& j=*d->job;

        SendDlgItemMessageW(h,701,STM_SETICON,(WPARAM)LoadIconW(nullptr,IDI_INFORMATION),0);
        SetDlgItemTextW(h,702,nameOf(j.path).c_str());
        wstring status=wstring(stateName(j.state))+L"    /    "+categories[categoryFor(j.path)];
        if(j.resolution)status+=L"    /    "+qualityText(j.resolution);
        SetDlgItemTextW(h,703,status.c_str());
        SetDlgItemTextW(h,704,transfer::displaySource(j).c_str());
        SetDlgItemTextW(h,705,j.path.c_str());
        auto bytes=units(j.received)+(j.total>0?L"  /  "+totalText(j):L"");
        SetDlgItemTextW(h,706,bytes.c_str());
        SetDlgItemTextW(h,707,j.automatic?L"Auto":priorities[j.priority]);
        SetDlgItemTextW(h,708,j.description.c_str());
        SetDlgItemTextW(h,709,j.error.empty()?L"Address parameters are hidden for privacy.":j.error.c_str());
        SetFocus(GetDlgItem(h,IDOK));return FALSE;
    }
    if(msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL)){EndDialog(h,IDCANCEL);return TRUE;}
    if(msg==WM_COMMAND && LOWORD(wp)==IDOK && d){
        int i=indexOf(d->job);
        if(i>=0 && !closing && d->job->path==d->path && !d->job->cancelling){
            d->job->description=value(GetDlgItem(h,708));row(i);actions();save();
        }
        EndDialog(h,IDOK);return TRUE;
    }
    return FALSE;
}
void showProperties(Job& j){
    FileDetails details{&j,j.path};
    DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(107),window,propertiesProc,(LPARAM)&details);
}
bool queueable(const Job& j){return !j.cancelling && !j.running() && !j.url.empty();}
void queueSelection(int id){
    auto snapshot=selection();
    for(auto p:snapshot){
        int i=indexOf(p);
        if(i<0 || closing || !queueable(*p))continue;
        if(id==unqueueId){
            if(p->state!=State::queued && p->state!=State::waiting)continue;
            p->state=State::paused;
        }else if(p->state==State::complete || p->state==State::cancelled){
            redownload(*p,id==queueLaterId);continue;
        }else{
            p->state=id==queueLaterId?State::waiting:State::queued;
            p->error.clear();
        }
        p->scheduled=p->resumeToQueue=false;
        row(i);
    }
    save();pump();
}
void paintEntry(const DRAWITEMSTRUCT& d){
    auto& e=*reinterpret_cast<MenuEntry*>(d.itemData);
    bool disabled=d.itemState&(ODS_GRAYED|ODS_DISABLED);
    bool hot=!disabled && (d.itemState&ODS_SELECTED);
    RECT r=d.rcItem;
    fillBox(d.hDC,r,colors.surface);
    if(hot){InflateRect(&r,-2,-1);fillBox(d.hDC,r,colors.accent,6);}
    if(!e.label){
        r.left+=27;r.right-=5;r.top+=3;r.bottom=r.top+1;
        fillBox(d.hDC,r,colors.border);return;
    }
    auto ink=disabled?colors.disabled:hot?colors.onAccent:colors.text;
    auto symbol=[&]()->const wchar_t*{
        if(d.itemState&ODS_CHECKED)return L"\uE73E";
        switch(d.itemID){
        case openId:return L"\uE8E5";case openWithId:return L"\uE8A7";case folderId:return L"\uE8B7";
        case moveFileId:return L"\uE8AC";case redownloadId:return L"\uE72C";
        case pauseId:case pauseAllId:case pauseBatchId:return L"\uE769";
        case resumeId:case resumeAllId:case resumeBatchId:return L"\uE768";
        case cancelId:case 2:return L"\uE711";case refreshId:return L"\uE71B";
        case removeId:case clearDoneId:return L"\uE74D";case detailsId:return L"\uE9D9";
        case propertiesId:return L"\uE946";case schedulerId:return L"\uE823";case settingsId:return L"\uE713";
        case addId:return L"\uE710";case queueNowId:return L"\uE768";case queueLaterId:return L"\uE787";
        case findId:return L"\uE721";case 1:return L"\uE8A7";default:return L"";
        }
    };
    drawLabel(d.hDC,symbol(),{r.left+3,r.top,r.left+29,r.bottom},uiIcon,ink,DT_CENTER);
    r.left+=35;r.right-=23;
    if(e.key){drawLabel(d.hDC,e.key,r,uiText,disabled?colors.disabled:hot?colors.onAccent:colors.subtle,DT_RIGHT);r.right-=53;}
    drawLabel(d.hDC,e.label,r,uiText,ink);
}
int contextCommand(HWND h,POINT pt,Job& target){
    auto picked=selection();
    bool many=picked.size()>1,canAdd=false,canUnqueue=false,canPriority=false;
    for(auto p:picked){
        canAdd|=queueable(*p);
        canUnqueue|=!p->cancelling && (p->state==State::queued || p->state==State::waiting);
        canPriority|=!p->cancelling && p->state!=State::complete;
    }
    auto menu=CreatePopupMenu();
    std::deque<MenuEntry> entries;
    auto add=[&](HMENU parent,UINT_PTR id,const wchar_t* label,bool enabled=true,const wchar_t* key=nullptr,UINT flags=0){
        entries.push_back({label,key});
        AppendMenuW(parent,MF_OWNERDRAW|flags|(enabled?0:MF_GRAYED),id,(LPCWSTR)&entries.back());
    };
    auto divider=[&](){add(menu,0,nullptr,false);};
    auto sub=[&](const wchar_t* label,bool enabled=true){
        HMENU child=CreatePopupMenu();add(menu,(UINT_PTR)child,label,enabled,nullptr,MF_POPUP);return child;
    };
    bool exists=existingDownload(target);
    add(menu,openId,L"Open",exists);
    add(menu,openWithId,L"Open with...",exists);
    add(menu,folderId,L"Open folder");
    divider();
    add(menu,moveFileId,L"Move/Rename...",exists && !many,L"Ctrl+M");
    add(menu,redownloadId,L"Redownload",!target.cancelling && !target.url.empty() && !many);
    divider();
    add(menu,resumeId,many?L"Resume selected":retryable(target.state)?L"Retry download":L"Resume download",IsWindowEnabled(GetDlgItem(h,resumeId)));
    add(menu,pauseId,many?L"Stop selected":L"Stop download",IsWindowEnabled(GetDlgItem(h,pauseId)));
    if(target.batch && std::all_of(picked.begin(),picked.end(),[&](Job* j){return j->batch==target.batch;})){
        bool pause=false,resume=false,pausing=false;
        for(auto& j:jobs)if(j->batch==target.batch && !j->cancelling){
            pause|=activeTransfer(j->state) || j->state==State::waiting;
            resume|=j->state==State::paused;
            pausing|=j->state==State::pausing;
        }
        add(menu,pauseBatchId,L"Pause batch",pause);
        add(menu,resumeBatchId,L"Resume batch",resume && !pausing);
    }
    add(menu,cancelId,L"Cancel download",!many && !target.cancelling && target.state!=State::complete && target.state!=State::cancelled);
    add(menu,refreshId,L"Refresh download address...",!many && canRelink(target));
    divider();
    add(menu,removeId,many?L"Remove selected...":L"Remove...",IsWindowEnabled(GetDlgItem(h,removeId)),L"Del");
    if(savedRemoval()!=Removal::ask)add(menu,resetDeleteId,L"Reset delete choice");
    divider();
    auto queue=sub(L"Add to queue",canAdd);
    add(queue,queueNowId,L"Main queue (auto start)");
    add(queue,queueLaterId,L"Manual queue / Scheduler");
    add(menu,unqueueId,L"Delete from queue",canUnqueue);
    auto priority=sub(L"Priority",canPriority);
    for(int k=0;k<3;++k)add(priority,priorityLowId+k,priorities[k],true,nullptr,!many && !target.automatic && target.priority==k?MF_CHECKED:0);
    divider();
    add(priority,priorityAutoId,L"Auto",true,nullptr,!many && target.automatic?MF_CHECKED:0);
    auto dbl=sub(L"On double click");
    add(dbl,doubleOpenId,L"Open",true,nullptr,doubleOpens?MF_CHECKED:0);
    add(dbl,doublePropertiesId,L"Properties",true,nullptr,doubleOpens?0:MF_CHECKED);
    add(menu,detailsId,L"Show progress",true,L"Enter");
    add(menu,propertiesId,L"Properties",true,L"Alt+Enter");
    MENUINFO mi{};mi.cbSize=sizeof(mi);mi.fMask=MIM_BACKGROUND|MIM_APPLYTOSUBMENUS;mi.hbrBack=field;
    SetMenuInfo(menu,&mi);
    int id=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_RIGHTBUTTON,pt.x,pt.y,0,h,nullptr);
    DestroyMenu(menu);
    return id;
}
