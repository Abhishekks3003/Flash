#pragma once
// Main window presentation. The native ListView owns selection, keyboard
// navigation, text for accessibility and column sizing in both themes.
struct DashboardColors {
    COLORREF canvas,surface,header,border,text,subtle,disabled,accent,onAccent,
        selected,track,blue,amber,red;
};
const DashboardColors night={
    RGB(16,21,29),RGB(24,31,42),RGB(32,41,54),RGB(48,60,77),
    RGB(239,244,250),RGB(169,185,204),RGB(104,121,141),RGB(99,226,191),RGB(10,41,37),
    RGB(28,63,68),RGB(55,68,87),RGB(129,190,255),RGB(255,198,110),RGB(255,136,145)
};
const DashboardColors day={
    RGB(244,247,250),RGB(255,255,255),RGB(233,239,245),RGB(209,219,230),
    RGB(25,40,59),RGB(78,97,118),RGB(141,155,170),RGB(0,119,98),RGB(255,255,255),
    RGB(219,244,238),RGB(218,228,237),RGB(28,94,177),RGB(148,90,4),RGB(177,40,58)
};
DashboardColors colors=night;
bool isLight=false;
const wchar_t* const headings[]={L"File name",L"Status",L"Progress",L"Received",L"Size",L"Speed",L"Priority",L"Time left",L"Description"};
constexpr int columnCount=sizeof(headings)/sizeof(*headings);
RECT searchFrame{};
struct DashboardAction {int id;const wchar_t* label;int width;};
const DashboardAction menus[]={
    {tasksMenu,L"Tasks",64},{fileMenu,L"File",50},{downloadsMenu,L"Downloads",102},
    {viewMenu,L"View",60},{helpMenu,L"Help",58}
};
const DashboardAction tools[]={
    {addId,L"Add URL",78},{resumeId,L"Resume",76},{pauseId,L"Pause",66},
    {resumeAllId,L"Resume all",86},{pauseAllId,L"Pause all",78},
    {redownloadId,L"Re-download",102},{priorityId,L"Priority",70},
    {removeId,L"Delete",66},{clearDoneId,L"Clear done",88},
    {folderId,L"Folder",68},{detailsId,L"Details",66}
};
int separators[4]={};
WNDPROC headerProc=nullptr;

void fillBox(HDC dc,RECT r,COLORREF color,int radius=0){
    HBRUSH brush=CreateSolidBrush(color);
    if(radius){
        auto old=SelectObject(dc,brush),pen=SelectObject(dc,GetStockObject(NULL_PEN));
        RoundRect(dc,r.left,r.top,r.right+1,r.bottom+1,radius*2,radius*2);
        SelectObject(dc,pen);SelectObject(dc,old);
    }else FillRect(dc,&r,brush);
    DeleteObject(brush);
}
void drawLabel(HDC dc,const wchar_t* text,RECT r,HFONT face,COLORREF color,UINT align=DT_LEFT){
    if(r.right<=r.left)return;
    auto old=SelectObject(dc,face);
    SetBkMode(dc,TRANSPARENT);SetTextColor(dc,color);
    DrawTextW(dc,text,-1,&r,align|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
    SelectObject(dc,old);
}

// Draw the toolbar at 4x and downsample so the icons don't depend on
// optional Windows symbol fonts. Coordinates use a 36px square.
void toolIcon(HDC dc,int id,int x,int y,COLORREF ink,COLORREF paper){
    HDC buffer=CreateCompatibleDC(dc);
    HBITMAP bmp=CreateCompatibleBitmap(dc,144,144);
    auto old=SelectObject(buffer,bmp);
    fillBox(buffer,{0,0,144,144},paper);
    HPEN pen=CreatePen(PS_SOLID,9,ink);
    auto oldPen=SelectObject(buffer,pen);
    SelectObject(buffer,GetStockObject(NULL_BRUSH));
    auto line=[&](int a,int b,int c,int d){MoveToEx(buffer,a*4,b*4,nullptr);LineTo(buffer,c*4,d*4);};
    auto rect=[&](int a,int b,int c,int d){RoundRect(buffer,a*4,b*4,c*4,d*4,20,20);};
    auto play=[&](int cx){line(cx-4,12,cx+5,18);line(cx+5,18,cx-4,24);line(cx-4,24,cx-4,12);};
    auto pause=[&](int cx){line(cx-3,12,cx-3,24);line(cx+3,12,cx+3,24);};
    switch(id){
    case addId:rect(4,4,32,32);line(11,18,25,18);line(18,11,18,25);break;
    case resumeId:case pauseId:
        Ellipse(buffer,14,14,130,130);
        if(id==resumeId)play(19);else pause(18);
        break;
    case resumeAllId:case pauseAllId:
        rect(8,8,32,32);line(4,25,4,6);line(4,6,6,4);line(6,4,25,4);
        if(id==resumeAllId)play(21);else pause(20);
        break;
    case redownloadId:
        Arc(buffer,16,16,128,128,120,94,126,68);
        line(32,17,26,12);line(32,17,34,10);
        line(18,11,18,24);line(13,19,18,24);line(18,24,23,19);break;
    case priorityId:
        for(int top:{6,15,24}){line(7,top+6,18,top);line(18,top,29,top+6);}break;
    case removeId:case clearDoneId:
        line(4,9,32,9);rect(13,4,23,9);
        line(7,10,9,31);line(9,31,27,31);line(27,31,29,10);
        if(id==removeId){line(15,15,15,25);line(21,15,21,25);}
        else{line(12,20,17,24);line(17,24,24,16);}break;
    case folderId:
        line(4,29,4,7);line(4,7,14,7);line(14,7,18,11);line(18,11,29,11);
        line(29,11,29,15);line(9,15,33,15);line(33,15,28,29);line(28,29,4,29);line(4,29,9,15);break;
    case detailsId:
        rect(3,6,33,30);line(10,23,10,19);line(17,23,17,12);line(24,23,24,16);break;
    }
    SetStretchBltMode(dc,HALFTONE);SetBrushOrgEx(dc,0,0,nullptr);
    StretchBlt(dc,x,y,36,36,buffer,0,0,144,144,SRCCOPY);
    SelectObject(buffer,oldPen);DeleteObject(pen);SelectObject(buffer,old);DeleteObject(bmp);DeleteDC(buffer);
}
COLORREF toolColor(int id){
    switch(id){
    case removeId:return colors.red;
    case pauseId:case pauseAllId:case folderId:return colors.amber;
    case priorityId:case clearDoneId:return isLight?RGB(111,66,186):RGB(191,161,255);
    case resumeId:case resumeAllId:case detailsId:return colors.blue;
    default:return colors.accent;
    }
}
HWND hotButton=nullptr;
WNDPROC buttonProc=nullptr;
LRESULT CALLBACK hoverProc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==WM_MOUSEMOVE && hotButton!=h){
        if(hotButton)InvalidateRect(hotButton,nullptr,FALSE);
        hotButton=h;
        TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,h,0};
        TrackMouseEvent(&track);InvalidateRect(h,nullptr,FALSE);
    }
    if((msg==WM_MOUSELEAVE || msg==WM_ENABLE) && hotButton==h){
        hotButton=nullptr;InvalidateRect(h,nullptr,FALSE);
    }
    return CallWindowProcW(buttonProc,h,msg,wp,lp);
}
void createDashboardTools(){
    auto button=[](int id,const wchar_t* name){
        HWND h=ctl(L"Button",name,BS_OWNERDRAW|WS_TABSTOP,id);
        auto prev=reinterpret_cast<WNDPROC>(SetWindowLongPtrW(h,GWLP_WNDPROC,(LONG_PTR)hoverProc));
        if(!buttonProc)buttonProc=prev;
        return h;
    };
    for(auto& m:menus)button(m.id,m.label);
    themeButton=button(themeId,L"Light mode");
    for(auto& tool:tools)button(tool.id,tool.label);
    for(int id=allTab;id<=failedTab;++id)button(id,L"");
    searchBox=ctl(L"Edit",L"",WS_TABSTOP|ES_AUTOHSCROLL,findId);
    SendMessageW(searchBox,EM_SETLIMITTEXT,200,0);
}
void paintDashboard(HWND h){
    PAINTSTRUCT ps{};HDC dc=BeginPaint(h,&ps);
    FillRect(dc,&ps.rcPaint,background);
    RECT bounds{};GetClientRect(h,&bounds);
    fillBox(dc,{0,32,bounds.right,112},colors.surface);
    for(int y:{31,112,int(bounds.bottom-34)})fillBox(dc,{0,y,bounds.right,y+1},colors.border);
    for(int x:separators)fillBox(dc,{x,48,x+1,96},colors.border);
    RECT r=searchFrame;
    fillBox(dc,r,GetFocus()==searchBox?colors.accent:colors.border,7);
    InflateRect(&r,-1,-1);fillBox(dc,r,colors.surface,6);
    drawLabel(dc,L"\uE721",{r.left+4,r.top,r.left+30,r.bottom},uiIcon,colors.subtle,DT_CENTER);
    EndPaint(h,&ps);
}
void dashboardButton(const DRAWITEMSTRUCT& d){
    HDC dc=d.hDC;int saved=SaveDC(dc);RECT r=d.rcItem;
    int id=d.CtlID;
    const bool tab=id>=allTab && id<=failedTab,active=id==currentTab;
    const bool tool=!tab && id<tasksMenu && id!=themeId;
    const bool disabled=d.itemState&ODS_DISABLED,pressed=d.itemState&ODS_SELECTED;
    const bool hover=!disabled && hotButton==d.hwndItem;
    COLORREF base=tool?colors.surface:colors.canvas;
    COLORREF paper=pressed?colors.selected:hover?colors.header:base;
    fillBox(dc,r,base);
    if(hover || pressed)fillBox(dc,r,paper,7);
    if(pressed)OffsetRect(&r,0,1);
    COLORREF fg=disabled?colors.disabled:active?colors.accent:tab?colors.subtle:colors.text;
    if(tool){
        toolIcon(dc,id,(r.right-36)/2,5+(pressed?1:0),disabled?colors.disabled:toolColor(id),paper);
        r.top+=41;r.bottom-=2;
    }else if(active){
        fillBox(dc,{8,r.bottom-3,r.right-8,r.bottom},colors.accent,1);
    }else if(id==themeId)fg=colors.blue;
    drawLabel(dc,value(d.hwndItem).c_str(),r,tool || tab?uiStrong:uiText,fg,DT_CENTER);
    if(d.itemState&ODS_FOCUS){
        r=d.rcItem;InflateRect(&r,-3,-3);DrawFocusRect(dc,&r);
    }
    RestoreDC(dc,saved);
}
LRESULT CALLBACK dashboardHeader(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==HDM_LAYOUT){
        LRESULT result=CallWindowProcW(headerProc,hwnd,msg,wp,lp);
        auto layout=reinterpret_cast<LPHDLAYOUT>(lp);
        if(result){layout->prc->top+=34-layout->pwpos->cy;layout->pwpos->cy=34;}
        return result;
    }
    if(msg==WM_ERASEBKGND)return TRUE;
    if(msg==WM_PAINT){
        PAINTSTRUCT ps{};HDC dc=BeginPaint(hwnd,&ps);
        RECT area{};GetClientRect(hwnd,&area);
        fillBox(dc,area,colors.header);
        for(int i=0;i<columnCount;++i){
            RECT cell{};if(!Header_GetItemRect(hwnd,i,&cell))continue;
            fillBox(dc,{cell.right-1,9,cell.right,area.bottom-9},colors.border);
            cell.left+=i==0?14:9;cell.right-=6;
            drawLabel(dc,headings[i],cell,uiStrong,colors.subtle);
        }
        EndPaint(hwnd,&ps);return 0;
    }
    return CallWindowProcW(headerProc,hwnd,msg,wp,lp);
}
COLORREF statusColor(const Job& j){
    if(j.cancelling || j.state==State::failed)return colors.red;
    if(j.state==State::complete)return colors.accent;
    if(j.state==State::downloading)return colors.blue;
    if(j.state==State::queued)return colors.subtle;
    return colors.amber;
}
std::map<wstring,HICON> icons;
void dashboardRow(const DRAWITEMSTRUCT& d){
    if(d.itemID>=visibleJobs.size())return;
    const Job& j=*visibleJobs[d.itemID];
    HDC dc=d.hDC;const int saved=SaveDC(dc);
    RECT rowRect=d.rcItem;
    const bool chosen=d.itemState&ODS_SELECTED;
    const COLORREF status=statusColor(j);
    int cy=(rowRect.top+rowRect.bottom)/2;
    fillBox(dc,rowRect,chosen?colors.selected:colors.surface);
    fillBox(dc,{rowRect.left,rowRect.bottom-1,rowRect.right,rowRect.bottom},colors.border);
    if(chosen)fillBox(dc,{rowRect.left,rowRect.top,rowRect.left+3,rowRect.bottom},colors.accent);
    HWND header=ListView_GetHeader(list);
    for(int i=0;i<columnCount;++i){
        RECT r{};if(!Header_GetItemRect(header,i,&r))continue;
        MapWindowPoints(header,list,reinterpret_cast<POINT*>(&r),2);
        r.top=rowRect.top;r.bottom=rowRect.bottom;
        r.left+=9;r.right-=6;
        if(r.right<=r.left)continue;
        wchar_t buf[MAX_PATH+1]={};
        ListView_GetItemText(list,d.itemID,i,buf,MAX_PATH+1);
        COLORREF color=colors.text;
        if(i==0 && r.right-r.left>48){
            auto dot=j.path.find_last_of(L'.');
            wstring ext=dot==wstring::npos?L"":j.path.substr(dot);
            if(!ext.empty())CharLowerBuffW(&ext[0],ext.size());
            if(ext.size()>16 || ext.find_first_of(L"\\/")!=wstring::npos)ext.clear();
            if(!icons.count(ext) && icons.size()<128){
                SHFILEINFOW fileInfo{};
                SHGetFileInfoW((L"file"+ext).c_str(),FILE_ATTRIBUTE_NORMAL,&fileInfo,sizeof(fileInfo),
                    SHGFI_ICON|SHGFI_SMALLICON|SHGFI_USEFILEATTRIBUTES);
                icons[ext]=fileInfo.hIcon;
            }
            auto it=icons.find(ext);
            if(it!=icons.end() && it->second)DrawIconEx(dc,r.left+2,cy-8,it->second,16,16,0,nullptr,DI_NORMAL);
            else drawLabel(dc,L"\uE8A5",{r.left,r.top,r.left+20,r.bottom},uiIcon,colors.subtle,DT_CENTER);
            r.left+=27;
        }else if(i==1){
            color=status;
            if(r.right-r.left>30){fillBox(dc,{r.left,cy-3,r.left+6,cy+3},color,3);r.left+=12;}
        }else if(i==2 && r.right-r.left>77 && (j.total>0 || j.state==State::complete)){
            RECT track{r.left,cy-3,r.right-46,cy+3};
            fillBox(dc,track,colors.track,3);
            track.right=track.left+MulDiv(track.right-track.left,percentOf(j),100);
            if(track.right>track.left)fillBox(dc,track,status,3);
            r.left=r.right-44;
        }else if(i==5)color=j.state==State::downloading?colors.blue:colors.subtle;
        else if(i==6)color=j.priority==2?colors.amber:colors.subtle;
        else if(i>=7)color=colors.subtle;
        drawLabel(dc,buf,r,i==1?uiStrong:uiText,color,i==2?DT_RIGHT:DT_LEFT);
    }
    if((d.itemState&ODS_FOCUS) && GetFocus()==list){
        InflateRect(&rowRect,-2,-2);DrawFocusRect(dc,&rowRect);
    }
    RestoreDC(dc,saved);
}

void applyTheme(bool light){
    isLight=light;colors=isLight?day:night;
    HBRUSH oldBg=background,oldField=field;
    background=CreateSolidBrush(colors.canvas);field=CreateSolidBrush(colors.surface);
    if(oldBg)DeleteObject(oldBg);
    if(oldField)DeleteObject(oldField);
    if(!list)return;
    SetWindowTextW(themeButton,isLight?L"Dark mode":L"Light mode");
    ListView_SetBkColor(list,colors.surface);
    ListView_SetTextBkColor(list,colors.surface);
    ListView_SetTextColor(list,colors.text);
    RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN);
}
void updateTotalSpeed(){
    if(!IsWindowVisible(window) || IsIconic(window))return;
    double speed=0;
    for(const auto& job:jobs)if(job->state==State::downloading && !job->finishing)speed+=job->speed;
    auto text=speed>0?L"\u2193  "+units(speed)+L"/s  total":L"";
    if(value(totalSpeed)!=text)SetWindowTextW(totalSpeed,text.c_str());
}
void layout(int w,int h){
    if(!list || w<400 || h<300)return;
    // Moving controls one at a time with repaint enabled can copy pixels from
    // the old layout over their neighbours, especially on maximize/restore.
    auto place=[](HWND control,int x,int y,int width,int height){
        SetWindowPos(control,nullptr,x,y,width,height,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOCOPYBITS|SWP_NOREDRAW);
    };
    int x=8;
    for(auto& m:menus){place(GetDlgItem(window,m.id),x,1,m.width,29);x+=m.width;}
    place(totalSpeed,w-325,6,206,22);
    place(themeButton,w-109,1,100,29);
    x=10;
    int divider=0;
    const int extra=std::min(18,std::max(0,(w-920)/11));
    for(auto& t:tools){
        if(t.id==resumeId || t.id==redownloadId || t.id==removeId || t.id==folderId){
            separators[divider++]=x+6;x+=13;
        }
        place(GetDlgItem(window,t.id),x,37,t.width+extra,70);
        x+=t.width+extra;
    }
    x=10;
    int tabs[]={76,94,100,98,116,90};
    for(int id=allTab;id<=failedTab;++id){
        int width=tabs[id-allTab];
        place(GetDlgItem(window,id),x,118,width,39);x+=width;
    }
    int left=w-std::min(354,w-616);
    searchFrame={left,120,w-12,151};
    place(searchBox,left+31,125,w-left-54,21);
    int available=w-24;
    place(list,12,157,available,h-191);
    int area=available-GetSystemMetrics(SM_CXVSCROLL)-2;
    bool compact=area<985;
    int widths[]={0,compact?108:120,compact?104:142,compact?85:101,compact?85:100,
        compact?98:110,compact?76:87,compact?88:102,area>1130?std::min(270,area/7):0};
    widths[0]=area;
    for(int i=1;i<columnCount;++i)widths[0]-=widths[i];
    for(int i=0;i<columnCount;++i)
        if(ListView_GetColumnWidth(list,i)!=widths[i])ListView_SetColumnWidth(list,i,widths[i]);
    place(emptyList,24,191+(h-225)/2-12,w-48,26);
    place(detail,14,h-27,w-308,23);
    place(summary,w-285,h-27,270,23);
    RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_FRAME|RDW_ERASE|RDW_ALLCHILDREN);
}

WNDPROC searchProc=nullptr;
LRESULT CALLBACK searchHint(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    LRESULT result=CallWindowProcW(searchProc,h,msg,wp,lp);
    if(msg==WM_PAINT && GetFocus()!=h && !GetWindowTextLengthW(h)){
        RECT r{};GetClientRect(h,&r);HDC dc=GetDC(h);
        drawLabel(dc,L"Search downloads   (Ctrl+F)",r,uiText,colors.subtle);
        ReleaseDC(h,dc);
    }
    return result;
}
