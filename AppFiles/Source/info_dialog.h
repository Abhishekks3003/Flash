#pragma once
// The optional quality row and messages share a stable footer. A late size
// or format result must not move the Start button out from under the mouse.
void infoStatus(HWND h,const wchar_t* message){
    bool quality=(GetWindowLongW(GetDlgItem(h,209),GWL_STYLE)&WS_VISIBLE)!=0;
    SetDlgItemTextW(h,207,message);
    if(GetPropW(h,L"LeapInfoSized"))return;
    SetPropW(h,L"LeapInfoSized",(HANDLE)1);
    auto place=[&](int id,int x,int top,int width,int height){
        SetWindowPos(GetDlgItem(h,id),nullptr,x,top,width,height,SWP_NOZORDER|SWP_NOACTIVATE);
    };
    constexpr int width=560;
    int footer=quality?336:296;
    fitPopup(h,width,footer+50);
    place(950,20,13,520,25);
    place(213,20,47,40,40);place(951,72,46,468,20);place(214,72,68,468,18);
    for(int i=0;i<4;i++)place(952+i,20,106+40*i+(i==3?27:0),92,22);
    place(201,116,98,424,30);
    place(202,116,138,286,210);place(211,410,138,32,30);place(215,450,138,90,30);
    place(203,116,178,326,210);place(204,450,178,90,30);
    place(205,116,213,424,22);
    ShowWindow(GetDlgItem(h,212),SW_HIDE);
    place(206,116,245,424,30);
    place(210,20,292,92,22);place(209,116,285,424,240);
    place(207,20,footer-18,520,18);
    place(208,20,footer+2,133,32);place(IDCANCEL,300,footer+2,94,32);place(IDOK,404,footer+2,136,32);
}
wstring infoFolder(const wstring& path){
    auto split=path.find_last_of(L"\\/");
    return split==wstring::npos?L"":path.substr(0,split+1);
}
void infoPath(HWND h,const wstring& path){
    auto folder=infoFolder(path);
    SetDlgItemTextW(h,212,folder.c_str());
    SendDlgItemMessageW(h,212,EM_SETSEL,0,0);
    auto name=nameOf(path);
    SetDlgItemTextW(h,951,name.c_str());
    auto pos=name.find_last_of(L'.');
    auto ext=pos==wstring::npos?L"":name.substr(pos);
    if(ext.size()>20)ext.clear();
    auto info=reinterpret_cast<DownloadInfo*>(GetWindowLongPtrW(h,GWLP_USERDATA));
    if(!info || (info->fileIcon && info->iconExt==ext))return;
    SHFILEINFOW shell{};
    if(SHGetFileInfoW((L"file"+ext).c_str(),FILE_ATTRIBUTE_NORMAL,&shell,sizeof(shell),
                      SHGFI_USEFILEATTRIBUTES|SHGFI_ICON|SHGFI_LARGEICON) && shell.hIcon){
        SendDlgItemMessageW(h,213,STM_SETICON,(WPARAM)shell.hIcon,0);
        if(info->fileIcon)DestroyIcon(info->fileIcon);
        info->fileIcon=shell.hIcon;info->iconExt=ext;
    }
}
void infoSetPath(HWND h,const wstring& path){
    SetDlgItemTextW(h,203,path.c_str());infoPath(h,path);
}
void recentPaths(HWND h){
    auto box=GetDlgItem(h,203);
    wstring current=value(box),name=nameOf(current);
    SendMessageW(box,CB_RESETCONTENT,0,0);
    auto add=[&](const wstring& path){
        if(!path.empty() && SendMessageW(box,CB_FINDSTRINGEXACT,-1,(LPARAM)path.c_str())==CB_ERR)
            SendMessageW(box,CB_ADDSTRING,0,(LPARAM)path.c_str());
    };
    add(current);
    for(auto i=jobs.rbegin();i!=jobs.rend() && SendMessageW(box,CB_GETCOUNT,0,0)<12;++i){
        auto folder=infoFolder((*i)->path);
        if(!folder.empty())add(folder+name);
    }
    SetWindowTextW(box,current.c_str());
}
INT_PTR CALLBACK categoryProc(HWND h,UINT msg,WPARAM wp,LPARAM){
    if(auto brush=dialogColors(msg,wp))return brush;
    if(msg==WM_INITDIALOG){
        desktopDialog(h);SendDlgItemMessageW(h,216,EM_SETLIMITTEXT,30,0);return TRUE;}
    if(msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL)){EndDialog(h,0);return TRUE;}
    if(msg!=WM_COMMAND || LOWORD(wp)!=IDOK)return FALSE;
    auto name=adaptive::trim(value(GetDlgItem(h,216)));
    if(name.empty() || name.find_first_of(L"[]=;#\"&\r\n")!=wstring::npos){
        desktopNotice(h,L"Enter a simple category name.",L"Add Category",MB_ICONWARNING);return TRUE;
    }
    HWND box=GetDlgItem(GetParent(h),202);
    int index=SendMessageW(box,CB_FINDSTRINGEXACT,-1,(LPARAM)name.c_str());
    if(index==CB_ERR){
        if(!WritePrivateProfileStringW(L"Categories",name.c_str(),L"1",settingsPath().c_str())){
            desktopNotice(h,L"Could not save this category.",L"Add Category",MB_ICONWARNING);return TRUE;
        }
        index=SendMessageW(box,CB_ADDSTRING,0,(LPARAM)name.c_str());
    }
    if(index>=0){SendMessageW(box,CB_SETCURSEL,index,0);EndDialog(h,1);}
    return TRUE;
}
// Probe just the headers. The worker owns no HWND and cannot post to a
// recycled dialog if Start or Cancel is pressed while the request is pending.
long long infoLength(const wstring& url){
    if(!validStreamUrl(url))return -1;
    URL_COMPONENTSW u{};u.dwStructSize=sizeof(u);
    u.dwHostNameLength=u.dwUrlPathLength=u.dwExtraInfoLength=1;
    if(!InternetCrackUrlW(url.c_str(),0,0,&u))return -1;
    wstring host(u.lpszHostName,u.dwHostNameLength);
    wstring path=u.dwUrlPathLength?wstring(u.lpszUrlPath,u.dwUrlPathLength):L"/";
    if(u.dwExtraInfoLength)path.append(u.lpszExtraInfo,u.dwExtraInfoLength);
    path=path.substr(0,path.find(L'#'));
    engine::Session session;
    adaptive::Request server,request;
    server.h=InternetConnectW(session.h,host.c_str(),u.nPort,nullptr,nullptr,INTERNET_SERVICE_HTTP,0,0);
    if(!server.h)return -1;
    DWORD flags=INTERNET_FLAG_NO_COOKIES|INTERNET_FLAG_NO_AUTH|INTERNET_FLAG_NO_UI|
                INTERNET_FLAG_RELOAD|INTERNET_FLAG_NO_CACHE_WRITE;
    if(u.nScheme==INTERNET_SCHEME_HTTPS)flags|=INTERNET_FLAG_SECURE;
    request.h=HttpOpenRequestW(server.h,L"HEAD",path.c_str(),nullptr,nullptr,nullptr,flags,0);
    const wchar_t headers[]=L"Accept-Encoding: identity\r\n";
    if(!request.h || !HttpSendRequestW(request.h,headers,lstrlenW(headers),nullptr,0))return -1;
    DWORD code=0,len=sizeof(code);
    if(!HttpQueryInfoW(request.h,HTTP_QUERY_STATUS_CODE|HTTP_QUERY_FLAG_NUMBER,&code,&len,nullptr) ||
       code!=200 || lowerCase(request.header(L"Content-Type")).find(L"text/html")==0)return -1;
    return adaptive::integer(request.header(L"Content-Length"),-1);
}
unsigned __stdcall sizeWorker(void* ptr){
    std::unique_ptr<std::pair<wstring,std::shared_ptr<std::atomic<long long>>>> work(
        static_cast<std::pair<wstring,std::shared_ptr<std::atomic<long long>>>*>(ptr));
    long long result=-1;
    try{result=infoLength(work->first);}catch(...){}
    work->second->store(result);return 0;
}
void startSize(HWND h,DownloadInfo& info,const wstring& url){
    info.sizeResult=std::make_shared<std::atomic<long long>>(-2);
    auto work=new std::pair<wstring,std::shared_ptr<std::atomic<long long>>>(url,info.sizeResult);
    auto thread=(HANDLE)_beginthreadex(nullptr,0,sizeWorker,work,0,nullptr);
    if(!thread){delete work;return;}
    CloseHandle(thread);
    SetDlgItemTextW(h,214,L"Checking...");
    SetTimer(h,15,150,nullptr);
}
void showInfoSize(HWND h,DownloadInfo& info){
    int choice=SendDlgItemMessageW(h,209,CB_GETCURSEL,0,0);
    long long bytes=info.sizeResult?info.sizeResult->load():-1;
    if(bytes!=-2)KillTimer(h,15);
    if(choice>0 || bytes==-1){SetDlgItemTextW(h,214,L"Size unavailable");return;}
    if(bytes==-2){SetDlgItemTextW(h,214,L"Checking...");return;}
    double n=double(bytes);int i=0;
    const wchar_t* suffix[]={L"B",L"KB",L"MB",L"GB",L"TB"};
    while(n>=1024 && i<4){n/=1024;++i;}
    std::wostringstream text;text<<std::fixed<<std::setprecision(i?2:0)<<n<<L" "<<suffix[i];
    SetDlgItemTextW(h,214,text.str().c_str());
}
