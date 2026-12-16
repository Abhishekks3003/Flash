#pragma once
// A modeless, independently resizable progress window for one transfer.
// Only the window thread reads or updates the controls.
namespace transfer {
enum Control {
    pause=5, caption=6, table=7, cancel=9, priority=11, refresh=12, dismiss=13,
    tabs=20, panel, overall, toggle, strip, percentLabel, fileBadge,
    address=30, statusLabel, status, sizeLabel, sizeText, downloadedLabel, downloaded,
    speedLabel, speed, timeLabel, remaining, resumeLabel, resume,
    limited=50, limitLabel, limitValue, limitUnits, priorityLabel, limitNote,
    completion=60, notifyOnDone, folderOnDone, silentOnDone, destinationLabel, destination
};
constexpr int minWidth=500, defaultWidth=544, defaultHeight=478, smallHeight=286, minHeight=424;
constexpr DWORD windowStyle=WS_OVERLAPPEDWINDOW|WS_CLIPCHILDREN;
struct View {
    Job& job;
    HWND h;
    bool expanded=false,error=false,initializing=true;
    int shownFill=0,fromFill=0;
    DWORD motionStart=0;
    void frame(){
        double t=std::min(1.,(GetTickCount()-motionStart)/180.);
        shownFill=fromFill+int((lastFill-fromFill)*t*(2.-t));
        if(t>=1 || IsIconic(h)){KillTimer(h,2);shownFill=lastFill;}
        InvalidateRect(control(overall),nullptr,FALSE);
    }
    int savedHeight=defaultHeight,lastFill=-1;
    std::vector<size_t> rows;
    std::vector<size_t> live;
    explicit View(Job& j,HWND handle):job(j),h(handle){}
    HWND control(int id)const{return GetDlgItem(h,id);}
    void set(int id,const wstring& s){
        HWND child=control(id);
        if(value(child)!=s)SetWindowTextW(child,s.c_str());
    }
    void show(int id,bool visible){
        HWND child=control(id);
        if(bool(GetWindowLongPtrW(child,GWL_STYLE)&WS_VISIBLE)!=visible)
            ShowWindow(child,visible?SW_SHOWNA:SW_HIDE);
    }
    void init();
    void arrange();
    void selectTab();
    void update();
    void setDetails(bool open);
    void resizeDetails();
    void applyLimit();
    void drawBar(const DRAWITEMSTRUCT& item);
    void paintBar(HDC dc,RECT r,bool main);
    LRESULT listEvent(NMHDR* event);
};
SIZE outerSize(int w,int h){
    RECT r{0,0,w,h};
    AdjustWindowRect(&r,windowStyle,FALSE);
    return {r.right-r.left,r.bottom-r.top};
}
wstring number(long long n){
    std::wostringstream s;s<<n;return s.str();
}
wstring displaySource(const Job& j){
    // Show the publisher URL when available. Do not display signed parameters.
    const wstring& link=j.source.url.empty()?j.url:j.source.url;
    if(youtubeWatch(link))return link;
    return link.substr(0,link.find_first_of(L"?#"));
}
// Keep keyboard/mouse handling native while painting the complete tab strip
// and connection header in one pass, including their unused right margin.
LRESULT CALLBACK stripe(HWND h,UINT m,WPARAM w,LPARAM l,UINT_PTR kind,DWORD_PTR){
    if(m==WM_ERASEBKGND)return TRUE;
    if(m==WM_PAINT){
        PAINTSTRUCT ps{};auto target=BeginPaint(h,&ps);
        RECT bounds{};GetClientRect(h,&bounds);
        {
            PaintLayer layer(target,bounds);auto dc=layer.dc;
            fillBox(dc,bounds,kind?colors.surface:colors.header);
            const wchar_t* pages[]={L"Overview",L"Speed limit",L"On completion"};
            const wchar_t* cols[]={L"#",L"Received",L"Status",L"Progress"};
            for(int i=0;i<(kind?3:4);i++){
                RECT r{};
                if(kind){if(!TabCtrl_GetItemRect(h,i,&r))continue;}
                else {if(!Header_GetItemRect(h,i,&r))continue;r.left+=5;}
                bool active=kind && TabCtrl_GetCurSel(h)==i;
                if(active)fillBox(dc,r,colors.accent,7);
                drawLabel(dc,kind?pages[i]:cols[i],r,active?uiStrong:uiText,active?colors.onAccent:colors.subtle,kind?DT_CENTER:DT_LEFT);
                if(active && GetFocus()==h && !(SendMessageW(h,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS)){InflateRect(&r,-3,-3);DrawFocusRect(dc,&r);}
            }
        }
        EndPaint(h,&ps);return 0;
    }
    return DefSubclassProc(h,m,w,l);
}
void View::init(){
    auto make=[&](int id,const wchar_t* cls,const wchar_t* label,DWORD style=0,DWORD ex=0){
        HWND c=CreateWindowExW(ex,cls,label,WS_CHILD|WS_VISIBLE|WS_CLIPSIBLINGS|style,0,0,1,1,
                               h,(HMENU)(INT_PTR)id,GetModuleHandleW(nullptr),nullptr);
        SendMessageW(c,WM_SETFONT,(WPARAM)transferFont,FALSE);
        return c;
    };
    auto label=[&](int id,const wchar_t* s,DWORD style=SS_ENDELLIPSIS){
        make(id,L"Static",s,SS_NOPREFIX|style);
    };
    HWND tab=make(tabs,WC_TABCONTROLW,L"",WS_TABSTOP|TCS_SINGLELINE|TCS_FIXEDWIDTH|TCS_OWNERDRAWFIXED|TCS_BUTTONS);
    TabCtrl_SetItemSize(tab,148,36);
    int index=0;
    for(auto name:{L"Overview",L"Speed limit",L"On completion"}){
        TCITEMW item{};item.mask=TCIF_TEXT;item.pszText=const_cast<wchar_t*>(name);
        TabCtrl_InsertItem(tab,index++,&item);
    }
    make(panel,L"Static",L"",SS_LEFT);
    label(percentLabel,L"",SS_RIGHT);
    make(fileBadge,L"Static",L"",SS_OWNERDRAW);
    label(address,L"");label(statusLabel,L"Status");label(status,L"",SS_ENDELLIPSIS);
    label(sizeLabel,L"File size");label(sizeText,L"");
    label(downloadedLabel,L"Downloaded");label(downloaded,L"");
    label(speedLabel,L"Transfer rate");label(speed,L"");
    label(timeLabel,L"Time left");label(remaining,L"");
    label(resumeLabel,L"Resume support");label(resume,L"");

    make(limited,L"Button",L"Limit download speed for this file",BS_AUTOCHECKBOX|WS_TABSTOP);
    label(limitLabel,L"Maximum speed");
    make(limitValue,L"Edit",L"",WS_TABSTOP|ES_NUMBER|ES_AUTOHSCROLL,WS_EX_CLIENTEDGE);
    SendDlgItemMessageW(h,limitValue,EM_SETLIMITTEXT,7,0);
    label(limitUnits,L"KiB/s");
    label(priorityLabel,L"Priority");
    make(priority,L"ComboBox",L"",CBS_DROPDOWNLIST|WS_VSCROLL|WS_TABSTOP);
    for(auto p:priorities)SendDlgItemMessageW(h,priority,CB_ADDSTRING,0,(LPARAM)p);
    SendDlgItemMessageW(h,priority,CB_ADDSTRING,0,(LPARAM)L"Auto");
    SendDlgItemMessageW(h,priority,CB_SETCURSEL,job.automatic?3:job.priority,0);
    label(limitNote,L"");
    label(completion,L"When this download finishes");
    make(notifyOnDone,L"Button",L"Show the Download complete dialog",WS_GROUP|WS_TABSTOP|BS_AUTORADIOBUTTON);
    make(folderOnDone,L"Button",L"Open the containing folder",BS_AUTORADIOBUTTON);
    make(silentOnDone,L"Button",L"Close the progress window silently",BS_AUTORADIOBUTTON);
    CheckRadioButton(h,notifyOnDone,silentOnDone,notifyOnDone+int(job.onComplete));
    label(destinationLabel,L"Save as",SS_LEFT|WS_GROUP);
    make(destination,L"Edit",job.path.c_str(),ES_READONLY|ES_AUTOHSCROLL|WS_TABSTOP,WS_EX_CLIENTEDGE);

    make(overall,L"Static",L"",SS_OWNERDRAW);
    make(toggle,L"Button",L"Show details",WS_TABSTOP);
    make(refresh,L"Button",L"Refresh link",WS_TABSTOP);
    make(dismiss,L"Button",L"Close",WS_TABSTOP);
    make(pause,L"Button",L"Pause",WS_TABSTOP);
    make(cancel,L"Button",L"Cancel",WS_TABSTOP);
    label(caption,L"",SS_LEFT|SS_CENTERIMAGE);
    make(strip,L"Static",L"",SS_OWNERDRAW);
    HWND list=make(table,WC_LISTVIEWW,L"",LVS_REPORT|LVS_SHOWSELALWAYS|LVS_SINGLESEL|
                   LVS_NOSORTHEADER|LVS_OWNERDATA|WS_TABSTOP,0);
    ListView_SetExtendedListViewStyle(list,0x10000|LVS_EX_FULLROWSELECT|LVS_EX_LABELTIP);
    const COLORREF tint=colors.surface;ListView_SetTextColor(list,colors.text);
    ListView_SetBkColor(list,tint);ListView_SetTextBkColor(list,tint);
    index=0;
    for(auto title:{L"#",L"Received",L"Status",L"Progress"}){
        LVCOLUMNW col{};col.mask=LVCF_TEXT|LVCF_WIDTH;col.cx=100;
        col.pszText=const_cast<wchar_t*>(title);ListView_InsertColumn(list,index++,&col);
    }
    // The native tab control and its white page sit behind their sibling fields.
    for(HWND back:{control(panel),tab})
        SetWindowPos(back,HWND_BOTTOM,0,0,0,0,SWP_NOSIZE|SWP_NOMOVE|SWP_NOACTIVATE);
    SetDlgItemInt(h,limitValue,job.limit?job.limit/1024:1024,FALSE);
    CheckDlgButton(h,limited,job.limit?BST_CHECKED:BST_UNCHECKED);
    EnableWindow(control(limitValue),job.limit!=0);
    show(refresh,false);
    for(int id:{caption,strip,table})show(id,expanded);
    desktopDialog(h,pause);
    SetWindowSubclass(tab,stripe,1,0);
    SetWindowSubclass(ListView_GetHeader(list),stripe,0,0);
    SendMessageW(control(address),WM_SETFONT,(WPARAM)dialogTitle,FALSE);
    SendMessageW(control(percentLabel),WM_SETFONT,(WPARAM)font,FALSE);
    SendMessageW(control(downloaded),WM_SETFONT,(WPARAM)uiStrong,FALSE);
    SendMessageW(control(caption),WM_SETFONT,(WPARAM)uiStrong,FALSE);
    initializing=false;applyLimit();selectTab();
}
void View::selectTab(){
    int page=TabCtrl_GetCurSel(control(tabs));
    for(int id=sizeLabel;id<=resume;++id)show(id,page==0);
    for(int id=limited;id<=limitNote;++id)show(id,page==1);
    show(priority,page==1);
    for(int id=completion;id<=destination;++id)show(id,page==2);
    InvalidateRect(control(tabs),nullptr,TRUE);
}
void View::arrange(){
    if(!control(table) || IsIconic(h))return;
    RECT client{};GetClientRect(h,&client);
    int w=client.right,height=client.bottom;
    if(w<minWidth-1 || height<smallHeight-1)return;
    const int x=14,width=w-2*x;
    const int extra=expanded?(error?22:0):std::max(0,height-smallHeight);
    auto place=[&](int id,int left,int top,int cx,int cy){
        SetWindowPos(control(id),nullptr,left,top,cx,cy,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOCOPYBITS|SWP_NOREDRAW);
    };
    TabCtrl_SetItemSize(control(tabs),(width-12)/3,32);
    place(tabs,x,7,width,38);
    show(panel,false);
    int left=x+6,right=w-left,inner=right-left;
    int y=51;
    place(fileBadge,left,y,46,47);
    place(address,left+56,y,inner-56,26);
    show(statusLabel,false);
    place(status,left+56,y+25,inner-56,error?42:20);
    int bar=108+(error?22:0);
    place(overall,left,bar,inner-58,10);
    place(percentLabel,right-62,bar-6,62,24);
    int top=bar+21;
    int widths[]={inner/5,inner*33/100,inner*26/100};
    int at=left;
    for(int i=0;i<4;++i){
        int size=i<3?widths[i]:right-at;
        place(sizeLabel+i*2,at,top,size-4,19);
        place(sizeText+i*2,at,top+22,size-4,23);
        at+=size;
    }
    place(resumeLabel,left,top+61,115,20);place(resume,left+116,top+61,inner-116,20);
    place(limited,left,top,inner,20);
    place(limitLabel,left,top+30,115,20);place(limitValue,left+122,top+26,108,25);
    place(limitUnits,left+240,top+30,70,20);
    place(priorityLabel,left,top+60,115,20);place(priority,left+122,top+56,158,140);
    place(limitNote,left,top+87,inner,22);
    place(completion,left,top,inner,18);
    for(int i=0;i<3;++i)place(notifyOnDone+i,left+6,top+19+i*21,inner-6,20);
    place(destinationLabel,left,top+89,60,18);place(destination,left+62,top+84,inner-62,25);
    int actions=height-49;
    place(toggle,left,actions,120,34);
    place(refresh,right-316,actions,112,34);
    place(dismiss,right-316,actions,112,34);
    place(pause,right-198,actions,100,34);
    place(cancel,right-90,actions,90,34);
    place(caption,left,243+extra,inner,23);place(strip,left,270+extra,inner,7);
    place(table,x,288+extra,width,std::max(1,actions-300-extra));
    int bytes=std::min(148,96+(width-424)/8);
    int progressWidth=std::min(230,width/4);
    int cols[]={37,bytes,width-37-bytes-GetSystemMetrics(SM_CXVSCROLL)-5-progressWidth,progressWidth};
    for(int i=0;i<4;++i)if(ListView_GetColumnWidth(control(table),i)!=cols[i])
        ListView_SetColumnWidth(control(table),i,cols[i]);
    RedrawWindow(h,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN);
}
void View::resizeDetails(){
    if(IsZoomed(h) || IsIconic(h))return;
    RECT r{},client{};GetWindowRect(h,&r);GetClientRect(h,&client);
    int height=(expanded?savedHeight:smallHeight+(error?22:0))+r.bottom-r.top-client.bottom;
    int y=r.top;
    MONITORINFO mi{sizeof(mi)};
    if(GetMonitorInfoW(MonitorFromWindow(h,MONITOR_DEFAULTTONEAREST),&mi)){
        auto work=mi.rcWork;
        height=std::min(height,int(work.bottom-work.top));
        y=std::max(int(work.top),std::min(y,int(work.bottom)-height));
    }
    SetWindowPos(h,nullptr,r.left,y,r.right-r.left,height,SWP_NOZORDER|SWP_NOACTIVATE);
}
void View::setDetails(bool open){
    if(open==expanded)return;
    if(!open && IsZoomed(h))ShowWindow(h,SW_RESTORE);
    if(!open){
        RECT client{};GetClientRect(h,&client);
        if(client.bottom>=minHeight)savedHeight=client.bottom;
    }
    expanded=open;
    if(!expanded)for(int id:{caption,strip,table})show(id,false);
    set(toggle,expanded?L"Hide details":L"Show details");
    resizeDetails();
    arrange();
    if(expanded)for(int id:{caption,strip,table})show(id,true);
    update();
}
void View::applyLimit(){
    BOOL valid=FALSE;
    UINT n=GetDlgItemInt(h,limitValue,&valid,FALSE);
    bool enabled=IsDlgButtonChecked(h,limited)==BST_CHECKED;
    EnableWindow(control(limitValue),enabled);
    if(enabled && (!valid || n==0 || n>2000000)){
        set(limitNote,L"Enter 1 to 2,000,000 KiB/s. The previous setting is still active.");
        return;
    }
    job.limit=enabled?LONG(n*1024):0;
    job.setShare(job.share);
    set(limitNote,enabled?L"Speed limit applies to all connections for this download.":L"No speed limit set for this download.");
}

bool active(const Connection& c){return c.state==L"Receiving" || c.state==L"Connecting";}
wstring connectionInfo(const Connection& c){
    if(c.state==L"Connecting")return L"Send GET...";
    if(c.state==L"Receiving")return L"Receiving data...";
    if(c.state==L"Closed" && c.assigned>0 && c.bytes==c.assigned)return L"Finished";
    return c.state;
}
void View::update(){
    int pct=percentOf(job);
    bool known=job.total>0 || job.segmentsTotal || job.state==State::complete;
    wstring percent=known?number(pct)+L"%":L"";
    wstring title=(known?percent+L" ":L"")+L"Flash Download Manager  ";
    if(job.resolution)title+=qualityText(job.resolution)+L"  ";
    title+=nameOf(job.path);
    if(!job.description.empty())title+=L" - "+job.description;
    if(value(h)!=title)SetWindowTextW(h,title.c_str());
    if(IsIconic(h))return;
    const bool hasError=!job.error.empty();
    if(error!=hasError){
        error=hasError;
        if(!expanded)resizeDetails();
        arrange();
    }
    set(address,nameOf(job.path));
    set(percentLabel,known?percent:L"\u2014");
    wstring state=stateName(job.state);
    if(job.cancelling)state=L"Cancelling...";
    else if(error)state=job.error;
    else if(job.resolving.load())state=L"Looking for a fresh link...";
    else if(job.finishing)state=L"Finalizing...";
    else if(job.state==State::downloading && job.reconnecting)state=L"Resuming...";
    else if(job.state==State::downloading)
        state=job.received || job.connections.size()>job.attemptBase?L"Receiving data...":L"Connecting...";
    if(job.segmentsTotal && !error && !job.cancelling && !job.finishing)
        state+=L"  ("+number(job.segmentsDone)+L" / "+number(job.segmentsTotal)+L" segments)";
    if(!error && job.resolution)state+=L"   \u00B7   "+qualityText(job.resolution);
    set(status,state);
    set(sizeText,job.total>0?totalText(job):L"Unknown");
    set(downloaded,units(job.received));
    set(speed,job.state==State::downloading && !job.finishing && job.speed>0?units(job.speed)+L"/s":L"\u2014");
    set(remaining,timeLeft(job));
    int capability=job.resumable.load();
    set(resume,job.state==State::complete?L"\u2014":capability==1?L"Yes":capability==0?L"No":
        mediaJob(job)?L"Depends on stream":L"Unknown");
    set(pause,job.state==State::complete?L"Open folder":retryable(job.state)?L"Retry":
        resumableState(job.state)?L"Resume":L"Pause");
    set(cancel,job.state==State::complete || job.state==State::cancelled?L"Close":L"Cancel");
    show(dismiss,job.state==State::paused && !job.cancelling);
    show(refresh,job.state==State::failed && job.needsLink && !job.received);
    EnableWindow(control(pause),job.state!=State::pausing && !job.cancelling);
    EnableWindow(control(cancel),!job.cancelling);
    int fill=job.state==State::complete?10000:job.total>0?int(std::min(9999.,10000.0*job.received/job.total)):pct*100;
    if(fill!=lastFill){
        BOOL animate=TRUE;
        SystemParametersInfoW(0x1042,0,&animate,0); // SPI_GETCLIENTAREAANIMATION
        fromFill=shownFill;motionStart=GetTickCount();
        if(!animate || lastFill<0 || fill<=shownFill || job.state!=State::downloading || !SetTimer(h,2,16,nullptr)){
            KillTimer(h,2);shownFill=fill;InvalidateRect(control(overall),nullptr,FALSE);
        }
        lastFill=fill;
    }
    if(!expanded)return;

    // Keep active requests visible even after hundreds of short fragments.
    // The virtual list asks only for cells currently in view.
    rows.clear();live.clear();
    for(size_t i=job.attemptBase;i<job.connections.size();++i)
        if(active(job.connections[i]))live.push_back(i);
    rows=live;
    for(size_t i=job.attemptBase;i<job.connections.size();++i)
        if(!job.connections[i].state.empty() && !active(job.connections[i]))rows.push_back(i);
    HWND list=control(table);
    if(ListView_GetItemCount(list)!=int(rows.size()))
        ListView_SetItemCountEx(list,rows.size(),LVSICF_NOSCROLL|LVSICF_NOINVALIDATEALL);
    int top=ListView_GetTopIndex(list);
    if(top<int(rows.size()))ListView_RedrawItems(list,top,std::min(int(rows.size())-1,top+ListView_GetCountPerPage(list)+1));
    set(caption,L"Connections"
        +wstring(L"   (")+number(live.size())+L" active)");
    InvalidateRect(control(strip),nullptr,FALSE);
}
LRESULT View::listEvent(NMHDR* event){
    if(event->code==LVN_GETDISPINFOW){
        auto& item=reinterpret_cast<NMLVDISPINFOW*>(event)->item;
        if(!(item.mask&LVIF_TEXT) || size_t(item.iItem)>=rows.size())return 0;
        auto index=rows[item.iItem];
        if(index>=job.connections.size())return 0;
        auto& c=job.connections[index];
        wstring s=item.iSubItem==0?number(index-job.attemptBase+1):item.iSubItem==1?units(c.bytes):
            item.iSubItem==2?connectionInfo(c):c.assigned>0?L"":L"\u2014";
        lstrcpynW(item.pszText,s.c_str(),item.cchTextMax);
    }
    if(event->code==static_cast<UINT>(NM_CUSTOMDRAW)){
        auto d=reinterpret_cast<NMLVCUSTOMDRAW*>(event);
        if(d->nmcd.dwDrawStage==CDDS_PREPAINT)return CDRF_NOTIFYITEMDRAW;
        if(d->nmcd.dwDrawStage==CDDS_ITEMPREPAINT)return CDRF_NOTIFYPOSTPAINT;
        if(d->nmcd.dwDrawStage==CDDS_ITEMPOSTPAINT && d->nmcd.dwItemSpec<rows.size()){
            auto i=rows[d->nmcd.dwItemSpec];
            if(i>=job.connections.size())return CDRF_DODEFAULT;
            auto& c=job.connections[i];
            RECT r{};
            ListView_GetSubItemRect(event->hwndFrom,d->nmcd.dwItemSpec,3,LVIR_BOUNDS,&r);
            if(c.assigned>0 && r.right-r.left>=24){
                int mid=(r.top+r.bottom)/2;
                RECT bar{r.left+6,mid-3,r.right-9,mid+3};
                fillBox(d->nmcd.hdc,bar,colors.track,3);
                bar.right=bar.left+int((bar.right-bar.left)*std::min(1.0,double(c.bytes)/c.assigned));
                if(bar.right>bar.left)fillBox(d->nmcd.hdc,bar,active(c)?colors.accent:colors.disabled,3);
            }
        }
        return CDRF_DODEFAULT;
    }
    return 0;
}
void View::drawBar(const DRAWITEMSTRUCT& item){
    RECT r=item.rcItem;
    if(r.right<=0 || r.bottom<=0)return;
    HDC dc=CreateCompatibleDC(item.hDC);
    HBITMAP image=CreateCompatibleBitmap(item.hDC,r.right,r.bottom);
    if(dc && image){
        auto old=SelectObject(dc,image);
        paintBar(dc,r,item.CtlID==overall);
        BitBlt(item.hDC,0,0,r.right,r.bottom,dc,0,0,SRCCOPY);
        SelectObject(dc,old);
    }else paintBar(item.hDC,r,item.CtlID==overall);
    if(image)DeleteObject(image);
    if(dc)DeleteDC(dc);
}
void View::paintBar(HDC dc,RECT r,bool main){
    fillBox(dc,r,colors.surface);
    int width=r.right-r.left;
    if(width<=0)return;
    if(main){
        fillBox(dc,r,colors.track,5);
        r.right=r.left+MulDiv(width,shownFill,10000);
        if(r.right>r.left)fillBox(dc,r,job.state==State::paused||error?colors.disabled:colors.accent,5);
        return;
    }
    // The map has one scale for byte ranges. For fragmented media each
    // active request has its own scale because files can be muxed later.
    fillBox(dc,r,colors.track);
    auto segment=[&](int x,int end){
        if(x>=r.right)return;
        if(end>x){
            end=std::min<int>(r.right,end);
            fillBox(dc,{x,r.top,end,r.bottom},colors.accent);
        }
        if(x>r.left)fillBox(dc,{x,r.top,x+2,r.bottom},colors.surface);
    };
    if(job.state==State::complete){segment(r.left,r.right);return;}
    if(!mediaJob(job) && job.total>0){
        auto pos=[&](long long offset){return int(r.left+width*std::min(1.,double(offset)/job.total));};
        long long prefix=-1;
        for(auto i:rows)if(i<job.connections.size())prefix=std::max(prefix,job.connections[i].span.committed);
        segment(r.left,pos(prefix<0?job.received:prefix));
        for(auto i:rows)if(i<job.connections.size()){
            auto& span=job.connections[i].span;
            if(span.start>=prefix && span.start>=0)segment(pos(span.start),pos(span.start+span.received));
        }
    }else if(!live.empty()){
        for(size_t k=0;k<live.size();++k){
            if(live[k]>=job.connections.size())continue;
            auto& c=job.connections[live[k]];
            int x=r.left+width*k/live.size(),end=r.left+width*(k+1)/live.size();
            segment(x,x+(c.assigned>0?int((end-x)*std::min(1.,double(c.bytes)/c.assigned)):0));
        }
    }else if(job.total>0 || job.segmentsTotal)segment(r.left,r.left+MulDiv(width,percentOf(job),100));
}
} // namespace transfer

LRESULT CALLBACK transferProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    using namespace transfer;
    auto view=reinterpret_cast<View*>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(msg==WM_CREATE){
        setLeapIcons(hwnd);
        auto job=static_cast<Job*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        view=new View(*job,hwnd);
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,(LONG_PTR)view);
        SetPropW(hwnd,L"DMTransfer",(HANDLE)1);
        view->init();view->arrange();view->update();
        SetTimer(hwnd,1,300,nullptr);
        return 0;
    }
    if(msg==WM_GETMINMAXINFO){
        auto bounds=reinterpret_cast<MINMAXINFO*>(lp);
        bool collapsed=!view || !view->expanded;
        SIZE minimum=outerSize(minWidth,collapsed?smallHeight+(view && view->error?22:0):minHeight);
        bounds->ptMinTrackSize={minimum.cx,minimum.cy};
        if(collapsed)bounds->ptMaxTrackSize.y=minimum.cy;
        return 0;
    }
    if(!view)return DefWindowProcW(hwnd,msg,wp,lp);
    auto job=&view->job;
    if(msg==WM_SIZE){
        if(wp==SIZE_MAXIMIZED && !view->expanded)view->setDetails(true);
        else if(wp==SIZE_RESTORED && view->expanded && HIWORD(lp)<minHeight && !view->initializing)
            view->resizeDetails();
        else if(wp!=SIZE_MINIMIZED){view->arrange();view->update();}
        return 0;
    }
    if(msg==WM_TIMER){
        if(wp==2)view->frame();
        else if(!IsIconic(hwnd))view->update();
        return 0;
    }
    if(msg==WM_NOTIFY){
        auto event=reinterpret_cast<NMHDR*>(lp);
        if(event->idFrom==tabs && event->code==TCN_SELCHANGE){view->selectTab();return 0;}
        if(event->idFrom==table)return view->listEvent(event);
    }
    if(msg==WM_ERASEBKGND){RECT r{};GetClientRect(hwnd,&r);FillRect((HDC)wp,&r,field);return 1;}
    if(msg==WM_THEMECHANGED){
        HWND box=view->control(table);
        ListView_SetBkColor(box,colors.surface);ListView_SetTextBkColor(box,colors.surface);ListView_SetTextColor(box,colors.text);
        RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN);return 0;
    }
    if(auto brush=dialogColors(msg,wp)){
        int id=GetDlgCtrlID((HWND)lp);
        if(msg==WM_CTLCOLORSTATIC && id>=sizeLabel && id<=resumeLabel && (id-sizeLabel)%2==0)
            SetTextColor((HDC)wp,colors.subtle);
        if(msg==WM_CTLCOLORSTATIC && id==status)
            SetTextColor((HDC)wp,view->error?colors.red:colors.blue);
        return brush;
    }
    if(msg==WM_DRAWITEM){
        auto item=reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        if(item->CtlID==fileBadge){
            PaintLayer layer(item->hDC,item->rcItem);
            fillBox(layer.dc,item->rcItem,colors.surface);
            fillBox(layer.dc,{0,2,46,45},colors.header,8);
            auto pos=job->path.find_last_of(L'.');
            auto ext=pos==wstring::npos?L"":lowerCase(job->path.substr(pos));
            drawFileIcon(layer.dc,*job,ext,13,23);
            return TRUE;
        }
        if(item->CtlID==tabs && item->itemID<3){
            const wchar_t* names[]={L"Overview",L"Speed limit",L"On completion"};
            bool chosen=TabCtrl_GetCurSel(item->hwndItem)==int(item->itemID);
            auto r=item->rcItem;auto dc=item->hDC;
            fillBox(dc,r,colors.surface);
            drawLabel(dc,names[item->itemID],r,chosen?uiStrong:uiText,chosen?colors.accent:colors.subtle,DT_CENTER);
            if(chosen)fillBox(dc,{r.left+5,r.bottom-3,r.right-5,r.bottom},colors.accent);
            if((item->itemState&ODS_FOCUS) && !(SendMessageW(item->hwndItem,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS))DrawFocusRect(dc,&r);
            return TRUE;
        }
        if(item->CtlID==overall || item->CtlID==strip){view->drawBar(*item);return TRUE;}
    }
    if(msg==WM_COMMAND && !view->initializing && !closing){
        int id=LOWORD(wp);
        if(id==toggle && HIWORD(wp)==BN_CLICKED && (HWND)lp==view->control(toggle)){
            view->setDetails(!view->expanded);return 0;
        }
        if(id==limited || (id==limitValue && HIWORD(wp)==EN_CHANGE)){
            view->applyLimit();return 0;
        }
        if(id==priority && HIWORD(wp)==CBN_SELCHANGE){
            int choice=SendDlgItemMessageW(hwnd,priority,CB_GETCURSEL,0,0);
            if(choice>=0 && choice<4 && indexOf(job)>=0){
                job->automatic=choice==3;if(!job->automatic)job->priority=choice;balanceBandwidth();row(indexOf(job));save();
            }
            return 0;
        }
        if(id>=notifyOnDone && id<=silentOnDone && HIWORD(wp)==BN_CLICKED){
            job->onComplete=CompletionAction(id-notifyOnDone);return 0;
        }
        if(id==refresh){SendMessageW(window,WM_APP+8,refreshId,(LPARAM)job);return 0;}
        if(id==pause){
            UINT action=job->state==State::complete?folderId:
                (resumableState(job->state) || retryable(job->state))?resumeId:pauseId;
            if(indexOf(job)>=0)SendMessageW(window,WM_APP+8,action,(LPARAM)job);
            return 0;
        }
    }
    // Title-bar close, Alt+F4 and Escape dismiss the view, never discard the job.
    if(msg==WM_CLOSE || (msg==WM_SYSCOMMAND && (wp&0xfff0)==SC_CLOSE) ||
       (msg==WM_COMMAND && (LOWORD(wp)==IDCANCEL || LOWORD(wp)==dismiss))){
        if(!closing)pauseTransfer(*job);
        if(IsWindow(hwnd))DestroyWindow(hwnd);
        return 0;
    }
    if(msg==WM_COMMAND && LOWORD(wp)==cancel && HIWORD(wp)==BN_CLICKED){
        if(job->state==State::complete || job->state==State::cancelled)DestroyWindow(hwnd);
        else if(!closing && !job->cancelling && (HWND)lp==view->control(cancel))
            confirmCancel(*job);
        return 0;
    }
    if(msg==WM_NCDESTROY){
        KillTimer(hwnd,1);RemovePropW(hwnd,L"DMTransfer");
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,0);
        job->progressWindow=nullptr;delete view;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}
void showTransfer(Job& job){
    if(!job.progressWindow){
        SIZE size=transfer::outerSize(transfer::defaultWidth,transfer::smallHeight);
        // Center once on the initiating screen. Restoring an existing popup
        // keeps the position chosen by the user.
        HWND active=GetForegroundWindow();
        POINT cursor{};
        GetCursorPos(&cursor);
        HMONITOR monitor=active && !IsIconic(active) && IsWindowVisible(active)
            ? MonitorFromWindow(active,MONITOR_DEFAULTTONEAREST)
            : MonitorFromPoint(cursor,MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        RECT work{};
        if(GetMonitorInfoW(monitor,&mi))work=mi.rcWork;
        else SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
        int x=work.left+std::max(0L,(work.right-work.left-size.cx)/2);
        int y=work.top+std::max(0L,(work.bottom-work.top-size.cy)/2);
        job.progressWindow=CreateWindowW(L"DownloadTransfer",L"Flash - Download progress",transfer::windowStyle,
            x,y,size.cx,size.cy,nullptr,nullptr,GetModuleHandleW(nullptr),&job);
    }
    if(job.progressWindow){
        ShowWindow(job.progressWindow,IsIconic(job.progressWindow)?SW_RESTORE:SW_SHOW);
        SetForegroundWindow(job.progressWindow);
    }
}
