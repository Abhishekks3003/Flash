#pragma once
#ifndef UISF_HIDEFOCUS
#define UISF_HIDEFOCUS 1
#endif
// Main window presentation. The native ListView owns selection, keyboard
// navigation, text for accessibility and column sizing in both themes.
struct DashboardColors {
    COLORREF canvas,surface,header,border,text,subtle,disabled,accent,onAccent,
        selected,track,blue,amber,red;
};
const DashboardColors night={
    RGB(31,45,65),RGB(24,25,27),RGB(47,50,55),RGB(56,59,63),
    RGB(247,248,250),RGB(193,201,213),RGB(133,143,156),RGB(0,119,250),RGB(255,255,255),
    RGB(25,51,80),RGB(63,72,84),RGB(108,181,255),RGB(255,198,105),RGB(255,122,117)
};
const DashboardColors day={
    RGB(234,239,247),RGB(255,255,255),RGB(242,245,249),RGB(224,228,234),
    RGB(21,24,29),RGB(79,89,105),RGB(140,149,161),RGB(0,107,238),RGB(255,255,255),
    RGB(219,235,255),RGB(223,228,235),RGB(0,88,196),RGB(157,88,0),RGB(186,43,38)
};
int rail=222,navStep=40;
DashboardColors colors=day;
bool isLight=true;
const wchar_t* const headings[]={L"Name",L"Status",L"Progress",L"Received",L"Size",L"Speed",L"Priority",L"Time left",L"Description",L""};
constexpr int columnCount=sizeof(headings)/sizeof(*headings);
RECT searchFrame{};
struct DashboardAction {int id;const wchar_t* label;int width;};
const DashboardAction menus[]={
    {tasksMenu,L"Tasks",64},{fileMenu,L"File",50},{downloadsMenu,L"Downloads",102},
    {viewMenu,L"View",60},{helpMenu,L"Help",58}
};
const DashboardAction tools[]={
    {addId,L"Add URL",100},{pauseAllId,L"Pause all",99},{resumeAllId,L"Resume all",112},
    {queueViewId,L"Queue",91},{schedulerId,L"Scheduler",111},{folderId,L"Open folder",123},
    {removeId,L"Remove",101},{settingsId,L"Settings",98},
    // These commands stay in the menus and keep the same enablement rules.
    {resumeId,L"Resume",0},{pauseId,L"Pause",0},{redownloadId,L"Re-download",0},
    {priorityId,L"Priority",0},{clearDoneId,L"Clear done",0},{detailsId,L"Details",0}
};
WNDPROC headerProc=nullptr;

// Draw each surface once per paint, including when live resizing.
struct PaintLayer {
    HDC out,dc; RECT rect; HBITMAP bitmap; HGDIOBJ old;
    PaintLayer(HDC target,RECT area):out(target),dc(target),rect(area),bitmap(nullptr),old(nullptr){
        if(area.right<=area.left || area.bottom<=area.top)return;
        bitmap=CreateCompatibleBitmap(out,area.right-area.left,area.bottom-area.top);
        if(!bitmap)return;
        HDC mem=CreateCompatibleDC(out);
        if(!mem){DeleteObject(bitmap);bitmap=nullptr;return;}
        dc=mem;old=SelectObject(dc,bitmap);SetViewportOrgEx(dc,-area.left,-area.top,nullptr);
    }
    ~PaintLayer(){
        if(!bitmap)return;
        BitBlt(out,rect.left,rect.top,rect.right-rect.left,rect.bottom-rect.top,dc,rect.left,rect.top,SRCCOPY);
        SelectObject(dc,old);DeleteDC(dc);DeleteObject(bitmap);
    }
};
void styleFrame(HWND h){
    using SetAttr=HRESULT(WINAPI*)(HWND,DWORD,LPCVOID,DWORD);
    static auto set=(SetAttr)GetProcAddress(LoadLibraryW(L"dwmapi.dll"),"DwmSetWindowAttribute");
    if(!set)return;
    BOOL dark=!isLight;
    if(FAILED(set(h,20,&dark,sizeof(dark))))set(h,19,&dark,sizeof(dark));
    DWORD roundCorners=2;
    set(h,33,&roundCorners,sizeof(roundCorners));
    set(h,35,&colors.canvas,sizeof(COLORREF));set(h,36,&colors.text,sizeof(COLORREF));
}
void skinControl(HWND h){
    using Theme=HRESULT(WINAPI*)(HWND,LPCWSTR,LPCWSTR);
    static auto theme=(Theme)GetProcAddress(LoadLibraryW(L"uxtheme.dll"),"SetWindowTheme");
    if(theme)theme(h,isLight?L"Explorer":L"DarkMode_Explorer",nullptr);
}
BOOL CALLBACK refreshFrame(HWND h,LPARAM){
    if(GetPropW(h,L"LeapFrame")){
        styleFrame(h);
        for(HWND c=GetWindow(h,GW_CHILD);c;c=GetWindow(c,GW_HWNDNEXT))skinControl(c);
        RedrawWindow(h,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_FRAME|RDW_ALLCHILDREN);
    }
    return TRUE;
}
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
    case addId:line(5,18,31,18);line(18,5,18,31);break;
    case queueViewId:for(int top:{8,18,28}){line(4,top,6,top);line(12,top,32,top);}break;
    case settingsId:for(int top:{8,18,28}){int t=top==18?22:10;line(3,top,t,top);rect(t,top-3,t+6,top+3);line(t+6,top,33,top);}break;
    case resumeId:case pauseId:
        Ellipse(buffer,14,14,130,130);
        if(id==resumeId)play(19);else pause(18);
        break;
    case resumeAllId:case pauseAllId:
        rect(8,8,32,32);line(4,25,4,6);line(4,6,6,4);line(6,4,25,4);
        if(id==resumeAllId)play(21);else pause(20);
        break;
    case redownloadId:
        for(int a=0;a<=322;++a){
            double rad=(a+40)*3.14159265/180.;
            int px=int(72+56*cos(rad)),py=int(72+56*sin(rad));
            if(!a)MoveToEx(buffer,px,py,nullptr);else LineTo(buffer,px,py);
        }
        line(32,17,26,12);line(32,17,34,10);
        line(18,11,18,24);line(13,19,18,24);line(18,24,23,19);break;
    case schedulerId:
        Ellipse(buffer,16,16,128,128);line(18,8,18,18);line(18,18,25,22);break;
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
    StretchBlt(dc,x,y,18,18,buffer,0,0,144,144,SRCCOPY);
    SelectObject(buffer,oldPen);DeleteObject(pen);SelectObject(buffer,old);DeleteObject(bmp);DeleteDC(buffer);
}
HWND hotButton=nullptr;
WNDPROC buttonProc=nullptr;
constexpr UINT hoverTick=91;
void hoverTransition(HWND h){
    BOOL enabled=TRUE;
    SystemParametersInfoW(0x1042,0,&enabled,0);
    if(!enabled || !SetTimer(h,hoverTick,16,nullptr)){
        if(h==hotButton)SetPropW(h,L"LeapFade",(HANDLE)6);else RemovePropW(h,L"LeapFade");
        InvalidateRect(h,nullptr,FALSE);
    }
}
COLORREF blendInk(COLORREF a,COLORREF b,int step){
    auto mix=[&](int x,int y){return x+((y-x)*step)/6;};
    return RGB(mix(GetRValue(a),GetRValue(b)),mix(GetGValue(a),GetGValue(b)),mix(GetBValue(a),GetBValue(b)));
}
LRESULT CALLBACK hoverProc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==WM_MOUSEMOVE && hotButton!=h){
        HWND previous=hotButton;
        hotButton=h;if(previous)hoverTransition(previous);hoverTransition(h);
        TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,h,0};
        TrackMouseEvent(&track);InvalidateRect(h,nullptr,FALSE);
    }
    if((msg==WM_MOUSELEAVE || msg==WM_ENABLE) && hotButton==h){
        hotButton=nullptr;hoverTransition(h);
    }
    if(msg==WM_TIMER && wp==hoverTick){
        int step=(int)(INT_PTR)GetPropW(h,L"LeapFade");
        step=std::max(0,std::min(6,step+(h==hotButton?1:-1)));
        if(step)SetPropW(h,L"LeapFade",(HANDLE)(INT_PTR)step);else RemovePropW(h,L"LeapFade");
        if(step==0 || step==6)KillTimer(h,hoverTick);
        InvalidateRect(h,nullptr,FALSE);return 0;
    }
    if(msg==WM_NCDESTROY){if(h==hotButton)hotButton=nullptr;RemovePropW(h,L"LeapFade");}
    return CallWindowProcW(buttonProc,h,msg,wp,lp);
}
void createDashboardTools(){
    auto button=[](int id,const wchar_t* name){
        HWND h=ctl(L"Button",name,BS_OWNERDRAW|WS_TABSTOP,id);
        auto prev=reinterpret_cast<WNDPROC>(SetWindowLongPtrW(h,GWLP_WNDPROC,(LONG_PTR)hoverProc));
        if(!buttonProc)buttonProc=prev;
        return h;
    };
    for(auto& m:menus)ShowWindow(button(m.id,m.label),SW_HIDE);
    themeButton=button(themeId,L"Light mode");
    for(auto& tool:tools){HWND item=button(tool.id,tool.label);if(!tool.width)ShowWindow(item,SW_HIDE);}
    for(int id=allTab;id<=failedTab;++id)button(id,L"");
    const wchar_t* categories[]={L"Videos",L"Documents",L"Archives",L"Programs"};
    for(int id=videoTab;id<=programTab;++id)button(id,categories[id-videoTab]);
    button(moreId,L"More actions");
    for(int id:{queueViewId,folderId})ShowWindow(GetDlgItem(window,id),SW_HIDE);
    HWND tips=CreateWindowExW(WS_EX_TOPMOST,TOOLTIPS_CLASSW,nullptr,WS_POPUP|TTS_ALWAYSTIP|TTS_NOPREFIX,
        CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,window,nullptr,GetModuleHandleW(nullptr),nullptr);
    for(auto& t:tools)if(t.width){
        TOOLINFOW ti{};ti.cbSize=sizeof(ti);ti.uFlags=TTF_IDISHWND|TTF_SUBCLASS;
        ti.hwnd=window;ti.uId=(UINT_PTR)GetDlgItem(window,t.id);ti.lpszText=const_cast<wchar_t*>(t.label);
        SendMessageW(tips,TTM_ADDTOOLW,0,(LPARAM)&ti);
    }
    searchBox=ctl(L"Edit",L"",WS_TABSTOP|ES_AUTOHSCROLL,findId);
    SendMessageW(searchBox,EM_SETLIMITTEXT,200,0);
}
void paintDashboard(HWND h){
    PAINTSTRUCT ps{};HDC dc=BeginPaint(h,&ps);
    {PaintLayer layer(dc,ps.rcPaint);dc=layer.dc;
    FillRect(dc,&ps.rcPaint,background);
    RECT bounds{};GetClientRect(h,&bounds);
    fillBox(dc,{rail,0,bounds.right,bounds.bottom},colors.surface);
    for(int y:{68,int(bounds.bottom-39)})fillBox(dc,{rail,y,bounds.right,y+1},colors.border);
    int divider=16+6*navStep;
    fillBox(dc,{20,divider,rail-20,divider+1},isLight?RGB(202,211,224):RGB(73,89,109));
    drawLabel(dc,L"Categories",{22,divider+2,rail-12,divider+33},uiStrong,colors.subtle);
    auto name=value(GetDlgItem(h,currentTab));
    if(currentTab==allTab)name=L"Downloads";
    else if(currentTab<=failedTab)name.resize(name.find(L"  ")==wstring::npos?name.size():name.find(L"  "));
    drawLabel(dc,name.c_str(),{rail+20,0,searchFrame.left-331,68},largeTitle,colors.text);
    RECT r=searchFrame;
    fillBox(dc,r,GetFocus()==searchBox?colors.accent:colors.border,7);
    InflateRect(&r,-1,-1);fillBox(dc,r,colors.surface,6);
    drawLabel(dc,L"\uE721",{r.left+4,r.top,r.left+30,r.bottom},uiIcon,colors.subtle,DT_CENTER);
    }
    EndPaint(h,&ps);
}
void dashboardButton(const DRAWITEMSTRUCT& d){
    PaintLayer layer(d.hDC,d.rcItem);HDC dc=layer.dc;int saved=SaveDC(dc);RECT r=d.rcItem;
    int id=d.CtlID;
    bool tab=id>=allTab && id<=programTab,active=id==currentTab;
    bool side=tab || id==settingsId || id==themeId;
    bool disabled=d.itemState&ODS_DISABLED,pressed=d.itemState&ODS_SELECTED;
    int hover=disabled?0:(int)(INT_PTR)GetPropW(d.hwndItem,L"LeapFade");
    COLORREF base=side?colors.canvas:colors.surface;
    COLORREF selection=side?(isLight?RGB(197,220,252):RGB(35,71,116)):colors.selected;
    COLORREF paper=pressed||active?selection:blendInk(base,side?colors.selected:colors.header,hover);
    COLORREF fg=disabled?colors.disabled:colors.text;
    fillBox(dc,r,base);
    if(id==addId){paper=pressed?RGB(0,89,199):blendInk(colors.accent,RGB(18,136,255),hover);fg=colors.onAccent;}
    if(paper!=base)fillBox(dc,r,paper,8);
    if(pressed)OffsetRect(&r,0,1);
    if(side){
        const wchar_t* symbols[]={L"\uE896",L"\uE768",L"\uE8FD",L"\uE769",L"\uE73E",L"\uE7BA",
            L"\uE8B2",L"\uE8A5",L"\uE8B7",L"\uE71D"};
        auto icon=tab?symbols[id-allTab]:id==settingsId?L"\uE713":isLight?L"\uE708":L"\uE706";
        drawLabel(dc,icon,{6,0,42,r.bottom},uiIcon,fg,DT_CENTER);
        auto label=value(d.hwndItem);auto sep=label.find(L"  ");
        r.left=45;r.right-=12;
        if(sep!=wstring::npos){
            drawLabel(dc,label.c_str()+sep+2,r,uiText,active?fg:colors.subtle,DT_RIGHT);
            label.resize(sep);r.right-=36;
        }
        drawLabel(dc,label.c_str(),r,active?uiStrong:uiText,fg);
    }else if(id==addId){
        toolIcon(dc,id,13,(r.bottom-18)/2,fg,paper);
        r.left=38;drawLabel(dc,L"Add URL",r,uiStrong,fg);
    }else{
        auto icon=id==pauseAllId?L"\uE769":id==resumeAllId?L"\uE768":id==schedulerId?L"\uE823":id==removeId?L"\uE74D":L"\uE712";
        drawLabel(dc,icon,r,uiIcon,fg,DT_CENTER);
    }
    if((d.itemState&ODS_FOCUS) && !(d.itemState&0x0200 /* ODS_NOFOCUSRECT */)){r=d.rcItem;InflateRect(&r,-3,-3);DrawFocusRect(dc,&r);}
    RestoreDC(dc,saved);
}
// Preserve native button behavior, tab order and accessibility. Only paint the face.
LRESULT CALLBACK desktopControl(HWND h,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR kind,DWORD_PTR primary){
    if(msg==WM_NCDESTROY){
        RemovePropW(h,L"LeapHover");RemoveWindowSubclass(h,desktopControl,kind);
        return DefSubclassProc(h,msg,wp,lp);
    }
    if(kind==5 && msg==WM_PAINT){
        PAINTSTRUCT ps{};auto dc=BeginPaint(h,&ps);
        RECT r{};GetClientRect(h,&r);fillBox(dc,r,colors.surface);
        int id=GetDlgCtrlID(h);
        auto ink=id==301?(isLight?RGB(22,146,69):RGB(91,210,105)):id==406?colors.red:colors.blue;
        drawLabel(dc,id==301?L"\u2713":id==406?L"\u00D7":L"\u24D8",r,largeTitle,ink,DT_CENTER);
        EndPaint(h,&ps);return 0;
    }
    if(kind==6 && (msg==WM_CTLCOLORSTATIC || msg==WM_CTLCOLOREDIT || msg==WM_CTLCOLORLISTBOX)){
        SetTextColor((HDC)wp,colors.text);SetBkColor((HDC)wp,colors.header);
        static HBRUSH comboFill[2]={CreateSolidBrush(night.header),CreateSolidBrush(day.header)};
        return (LRESULT)comboFill[isLight?1:0];
    }
    if(kind==3 || kind==4 || kind==6){
        if(msg==WM_ERASEBKGND)return 1;
        if(msg==WM_PAINT || msg==WM_PRINTCLIENT){
            PAINTSTRUCT ps{};HDC target=msg==WM_PAINT?BeginPaint(h,&ps):(HDC)wp;
            RECT r{};GetClientRect(h,&r);
            {
                PaintLayer layer(target,r);auto dc=layer.dc;
                fillBox(dc,r,colors.surface);
                auto face=(HFONT)SendMessageW(h,WM_GETFONT,0,0);
                COLORREF ink=IsWindowEnabled(h)?colors.text:colors.disabled;
                if(kind==3){
                    bool checked=SendMessageW(h,BM_GETCHECK,0,0)==BST_CHECKED;
                    bool radio=(GetWindowLongW(h,GWL_STYLE)&15)==BS_AUTORADIOBUTTON;
                    int mid=r.bottom/2;
                    RECT box{1,mid-7,15,mid+7};
                    fillBox(dc,box,checked||GetFocus()==h?colors.accent:colors.disabled,radio?7:3);
                    InflateRect(&box,-1,-1);
                    if(!checked)fillBox(dc,box,colors.surface,radio?6:2);
                    else if(radio)fillBox(dc,{5,mid-3,11,mid+3},colors.onAccent,3);
                    else drawLabel(dc,L"\u2713",{0,0,17,r.bottom},uiStrong,colors.onAccent,DT_CENTER);
                    r.left=21;
                    auto label=value(h);
                    label.erase(std::remove(label.begin(),label.end(),L'&'),label.end());
                    drawLabel(dc,label.c_str(),r,face,ink);
                    if(GetFocus()==h)DrawFocusRect(dc,&r);
                }else{
                    fillBox(dc,r,GetFocus()==h?colors.accent:colors.disabled,5);
                    InflateRect(&r,-1,-1);fillBox(dc,r,colors.header,4);
                    drawLabel(dc,L"\uE70D",{r.right-24,0,r.right-3,r.bottom},uiIcon,ink,DT_CENTER);
                    r.left+=7;r.right-=25;
                    if(kind==4)drawLabel(dc,value(h).c_str(),r,face,ink);
                }
            }
            if(msg==WM_PAINT)EndPaint(h,&ps);
            return 0;
        }
        if(msg==BM_SETCHECK || msg==WM_SETFOCUS || msg==WM_KILLFOCUS || msg==WM_ENABLE ||
           msg==CB_SETCURSEL || msg==WM_KEYUP || msg==WM_LBUTTONUP || msg==CB_SHOWDROPDOWN){
            auto result=DefSubclassProc(h,msg,wp,lp);
            if(IsWindow(h))InvalidateRect(h,nullptr,FALSE);
            return result;
        }
    }
    if(kind==1){
        if(msg==WM_MOUSEMOVE && !GetPropW(h,L"LeapHover")){
            TRACKMOUSEEVENT track{sizeof(track),TME_LEAVE,h,0};
            if(TrackMouseEvent(&track))SetPropW(h,L"LeapHover",(HANDLE)1);
            InvalidateRect(h,nullptr,FALSE);
        }
        if(msg==WM_MOUSELEAVE)RemovePropW(h,L"LeapHover");
        if(msg==WM_ERASEBKGND)return 1;
        if(msg==WM_PAINT || msg==WM_PRINTCLIENT){
            PAINTSTRUCT ps{};HDC dc=msg==WM_PAINT?BeginPaint(h,&ps):(HDC)wp;
            RECT r{};GetClientRect(h,&r);
            {PaintLayer layer(dc,r);dc=layer.dc;int save=SaveDC(dc);
            bool enabled=IsWindowEnabled(h),pushed=SendMessageW(h,BM_GETSTATE,0,0)&BST_PUSHED;
            bool hot=enabled && GetPropW(h,L"LeapHover"),strong=enabled && primary;
            fillBox(dc,r,colors.surface);
            auto label=value(h);
            label.erase(std::remove(label.begin(),label.end(),L'&'),label.end());
            bool danger=enabled && (label==L"Cancel download" || label==L"Delete permanently");
            auto color=danger?RGB(211,48,47):strong?(pushed?RGB(0,80,190):hot?RGB(19,136,252):colors.accent):
                pushed?colors.selected:hot?colors.selected:colors.header;
            fillBox(dc,r,strong||danger?color:GetFocus()==h && !(SendMessageW(h,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS)?colors.blue:colors.border,7);
            InflateRect(&r,-1,-1);fillBox(dc,r,color,6);
            if(pushed)OffsetRect(&r,0,1);
            HFONT face=(HFONT)SendMessageW(h,WM_GETFONT,0,0);
            drawLabel(dc,label.c_str(),r,face?face:uiText,!enabled?colors.disabled:(strong||danger)?colors.onAccent:colors.text,DT_CENTER);
            if(GetFocus()==h && !(SendMessageW(h,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS)){
                InflateRect(&r,-3,-3);DrawFocusRect(dc,&r);
            }
            RestoreDC(dc,save);}if(msg==WM_PAINT)EndPaint(h,&ps);return 0;
        }
        if(msg==WM_MOUSELEAVE || msg==WM_ENABLE || msg==WM_SETFOCUS || msg==WM_KILLFOCUS ||
           msg==BM_SETSTATE || msg==BM_SETSTYLE || msg==WM_SETTEXT || msg==WM_UPDATEUISTATE){
            auto result=DefSubclassProc(h,msg,wp,lp);
            if(IsWindow(h))InvalidateRect(h,nullptr,FALSE);
            return result;
        }
    }
    if(kind==2 && msg==WM_NCCALCSIZE){
        LRESULT result=DefSubclassProc(h,msg,wp,lp);
        auto r=(RECT*)lp;
        if(r && r->bottom-r->top>20 && !(GetWindowLongW(h,GWL_STYLE)&ES_MULTILINE)){
            int inset=(r->bottom-r->top-19)/2;r->top+=inset;r->bottom-=inset;
        }
        return result;
    }
    if(kind==2 && (msg==WM_NCPAINT || msg==WM_SETFOCUS || msg==WM_KILLFOCUS)){
        auto result=DefSubclassProc(h,msg,wp,lp);
        if(!IsWindow(h))return result;
        RECT r{};GetWindowRect(h,&r);OffsetRect(&r,-r.left,-r.top);
        HDC dc=GetWindowDC(h);
        if(dc){
            RECT client{};GetClientRect(h,&client);
            POINT origin{};ClientToScreen(h,&origin);RECT win{};GetWindowRect(h,&win);
            OffsetRect(&client,origin.x-win.left,origin.y-win.top);
            ExcludeClipRect(dc,client.left,client.top,client.right,client.bottom);
            FillRect(dc,&r,field);
            FrameRect(dc,&r,field);
            InflateRect(&r,-1,-1);
            auto pen=CreateSolidBrush(GetFocus()==h?colors.accent:colors.border);
            FrameRect(dc,&r,pen);DeleteObject(pen);ReleaseDC(h,dc);
        }
        return result;
    }
    return DefSubclassProc(h,msg,wp,lp);
}
// Dialog resources use font-derived units. Map their edges once to the
// same compact pixel grid as the programmatic dashboard and transfer view.
void fitPopup(HWND h,int width,int height){
    RECT outer{},client{};GetWindowRect(h,&outer);GetClientRect(h,&client);
    int w=width+outer.right-outer.left-client.right;
    int ht=height+outer.bottom-outer.top-client.bottom;
    MONITORINFO mi{sizeof(mi)};
    if(!GetMonitorInfoW(MonitorFromWindow(h,MONITOR_DEFAULTTONEAREST),&mi))return;
    auto work=mi.rcWork;
    int cx=(outer.left+outer.right)/2,cy=(outer.top+outer.bottom)/2;
    int x=std::max(work.left,std::min(work.right-w,LONG(cx-w/2)));
    int y=std::max(work.top,std::min(work.bottom-ht,LONG(cy-ht/2)));
    SetWindowPos(h,nullptr,x,y,w,ht,SWP_NOZORDER|SWP_NOACTIVATE);
}
void compactDialog(HWND h){
    RECT base{0,0,4,8},area{};
    if(!MapDialogRect(h,&base) || !base.right || !base.bottom)return;
    GetClientRect(h,&area);
    auto x=[&](int n){return MulDiv(n,7,base.right);};
    auto y=[&](int n){return MulDiv(n,16,base.bottom);};
    for(HWND c=GetWindow(h,GW_CHILD);c;c=GetWindow(c,GW_HWNDNEXT)){
        RECT r{};GetWindowRect(c,&r);MapWindowPoints(nullptr,h,(POINT*)&r,2);
        wchar_t cls[32]{};GetClassNameW(c,cls,32);
        bool combo=!lstrcmpiW(cls,L"ComboBox");
        bool btn=!lstrcmpiW(cls,L"Button") && (GetWindowLongW(c,GWL_STYLE)&15)<=BS_DEFPUSHBUTTON;
        SendMessageW(c,WM_SETFONT,(WPARAM)transferFont,FALSE);
        int top=y(r.top),height=y(r.bottom)-top;
        if(btn && height>32){top+=(height-32)/2;height=32;}
        if(combo){SendMessageW(c,CB_SETITEMHEIGHT,-1,24);height=210;}
        SetWindowPos(c,nullptr,x(r.left),top,x(r.right)-x(r.left),height,SWP_NOZORDER|SWP_NOACTIVATE|SWP_NOREDRAW);
    }
    fitPopup(h,x(area.right),y(area.bottom));
}
void desktopDialog(HWND h,int primary=IDOK){
    setLeapIcons(h);
    if(GetDlgItem(h,950))compactDialog(h);
    SetPropW(h,L"LeapFrame",(HANDLE)1);styleFrame(h);
    SetWindowLongW(h,GWL_STYLE,GetWindowLongW(h,GWL_STYLE)|WS_CLIPCHILDREN);
    for(HWND child=GetWindow(h,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT)){
        wchar_t cls[40]={};GetClassNameW(child,cls,40);
        skinControl(child);
        const int id=GetDlgCtrlID(child);
        if((id==301 || id==406 || id==701) && !lstrcmpiW(cls,L"Static"))SetWindowSubclass(child,desktopControl,5,0);
        if(id==950 || id==951 || id==702 || id==407 || id==302)
            SendMessageW(child,WM_SETFONT,(WPARAM)(id==950?dialogTitle:uiStrong),FALSE);
        auto type=GetWindowLongW(child,GWL_STYLE)&0x0f; // BS_TYPEMASK on older MinGW
        if(!lstrcmpiW(cls,L"Button") && (type==BS_PUSHBUTTON || type==BS_DEFPUSHBUTTON))
            SetWindowSubclass(child,desktopControl,1,GetDlgCtrlID(child)==primary);
        if(!lstrcmpiW(cls,L"Button") && (type==BS_AUTOCHECKBOX || type==BS_AUTORADIOBUTTON))
            SetWindowSubclass(child,desktopControl,3,0);
        if(!lstrcmpiW(cls,L"ComboBox") && (type&3)==CBS_DROPDOWN){
            SetWindowLongW(child,GWL_STYLE,GetWindowLongW(child,GWL_STYLE)|WS_CLIPCHILDREN);
            SetWindowSubclass(child,desktopControl,6,0);
            auto edit=FindWindowExW(child,nullptr,L"Edit",nullptr);
            if(edit)SendMessageW(edit,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,MAKELPARAM(5,4));
        }
        if(!lstrcmpiW(cls,L"ComboBox") && (type&3)==CBS_DROPDOWNLIST)
            SetWindowSubclass(child,desktopControl,4,0);
        if(!lstrcmpiW(cls,L"Edit") && (GetWindowLongW(child,GWL_EXSTYLE)&WS_EX_CLIENTEDGE)){
            SendMessageW(child,EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,MAKELPARAM(5,5));
            SetWindowSubclass(child,desktopControl,2,0);
            SetWindowPos(child,nullptr,0,0,0,0,SWP_FRAMECHANGED|SWP_NOACTIVATE|SWP_NOZORDER|SWP_NOMOVE|SWP_NOSIZE);
        }
    }
}
INT_PTR dialogColors(UINT msg,WPARAM wp){
    if(msg==WM_CTLCOLORDLG)return (INT_PTR)field;
    if(msg!=WM_CTLCOLORSTATIC && msg!=WM_CTLCOLOREDIT && msg!=WM_CTLCOLORLISTBOX && msg!=WM_CTLCOLORBTN)return 0;

    SetTextColor((HDC)wp,colors.text);
    SetBkColor((HDC)wp,colors.surface);
    return (INT_PTR)field;
}
LRESULT CALLBACK dashboardHeader(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    if(msg==HDM_LAYOUT){
        LRESULT result=CallWindowProcW(headerProc,hwnd,msg,wp,lp);
        auto layout=reinterpret_cast<LPHDLAYOUT>(lp);
        if(result){layout->prc->top+=40-layout->pwpos->cy;layout->pwpos->cy=40;}
        return result;
    }
    if(msg==WM_ERASEBKGND)return TRUE;
    if(msg==WM_PAINT){
        PAINTSTRUCT ps{};HDC dc=BeginPaint(hwnd,&ps);
        RECT area{};GetClientRect(hwnd,&area);
        fillBox(dc,area,colors.surface);
        fillBox(dc,{0,area.bottom-1,area.right,area.bottom},colors.border);
        for(int i=0;i<columnCount;++i){
            RECT cell{};if(!Header_GetItemRect(hwnd,i,&cell))continue;
            if(cell.right<=cell.left)continue;
            cell.left+=i==0?12:9;cell.right-=6;
            drawLabel(dc,headings[i],cell,uiText,colors.subtle);
        }
        EndPaint(hwnd,&ps);return 0;
    }
    return CallWindowProcW(headerProc,hwnd,msg,wp,lp);
}
COLORREF statusColor(const Job& j){
    if(j.cancelling || j.state==State::failed)return colors.red;
    if(j.state==State::complete)return isLight?RGB(40,117,72):RGB(135,200,157);
    if(j.state==State::downloading)return colors.blue;
    if(j.state==State::queued || j.state==State::waiting || j.state==State::cancelled)return colors.subtle;
    return colors.amber;
}
std::map<wstring,HICON> icons;
HFONT pdfLabel=nullptr;
// The legacy MinGW SDK predates IShellItemImageFactory. Resolve it dynamically.
// Use the C ABI. An abstract C++ interface with internal linkage lets
// MinGW -O2 replace the COM call with __cxa_pure_virtual.
struct LeapImageFactory;
struct LeapImageVtable {
    HRESULT (STDMETHODCALLTYPE *query)(LeapImageFactory*,REFIID,void**);
    ULONG (STDMETHODCALLTYPE *addRef)(LeapImageFactory*);
    ULONG (STDMETHODCALLTYPE *release)(LeapImageFactory*);
    HRESULT (STDMETHODCALLTYPE *getImage)(LeapImageFactory*,SIZE,DWORD,HBITMAP*);
};
struct LeapImageFactory { const LeapImageVtable* methods; };
DWORD WINAPI readArtwork(void* raw){
    std::unique_ptr<std::shared_ptr<Artwork>> hold(static_cast<std::shared_ptr<Artwork>*>(raw));
    auto& a=**hold;
    if(GetDriveTypeW(a.path.substr(0,3).c_str())==DRIVE_FIXED){
        if(lowerCase(a.path.substr(a.path.size()-4))==L".exe"){
            ExtractIconExW(a.path.c_str(),0,&a.icon,nullptr,1);
        }else if(SUCCEEDED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))){
            using Create=HRESULT(WINAPI*)(LPCWSTR,IBindCtx*,REFIID,void**);
            auto create=(Create)GetProcAddress(GetModuleHandleW(L"shell32.dll"),"SHCreateItemFromParsingName");
            const GUID iid={0xbcc18b79,0xba16,0x442f,{0x80,0xc4,0x8a,0x59,0xc3,0x0c,0x46,0x3b}};
            void* object=nullptr;
            if(create && SUCCEEDED(create(a.path.c_str(),nullptr,iid,&object)) && object){
                auto factory=static_cast<LeapImageFactory*>(object);
                factory->methods->getImage(factory,{96,64},8,&a.image); // SIIGBF_THUMBNAILONLY
                factory->methods->release(factory);
            }
            CoUninitialize();
        }
    }
    a.ready.store(true);
    PostMessageW(a.owner,WM_APP+20,0,0);
    return 0;
}
void requestArtwork(Job& j,const wstring& ext){
    if(j.state!=State::complete || j.path.size()<5 || j.path[1]!=L':' || j.path[2]!=L'\\' ||
       (j.artwork && j.artwork->path==j.path))return;
    if(ext!=L".exe" && fileGroup(j.path)!=videoTab && ext!=L".jpg" && ext!=L".png" && ext!=L".webp" && ext!=L".jpeg")return;
    j.artwork=std::make_shared<Artwork>();j.artwork->path=j.path;j.artwork->owner=window;
    auto pending=new std::shared_ptr<Artwork>(j.artwork);
    if(!QueueUserWorkItem(readArtwork,pending,WT_EXECUTEDEFAULT)){delete pending;j.artwork.reset();}
}
void drawFileIcon(HDC dc,Job& j,const wstring& ext,int x,int y){
    // A browser can be the default PDF reader. Keep PDFs recognizable
    // even when the associated shell icon is just the browser logo.
    if(ext==L".pdf"){
        if(!pdfLabel)pdfLabel=CreateFontW(-10,0,0,0,FW_BOLD,0,0,0,DEFAULT_CHARSET,
            0,0,ANTIALIASED_QUALITY,0,L"Arial");
        fillBox(dc,{x+2,y-10,x+18,y+10},RGB(199,206,216),2);
        fillBox(dc,{x+3,y-9,x+17,y+9},RGB(255,255,255),1);
        fillBox(dc,{x+12,y-9,x+17,y-5},RGB(220,226,234));
        fillBox(dc,{x-1,y-4,x+21,y+8},RGB(211,28,42),2);
        drawLabel(dc,L"PDF",{x-1,y-4,x+22,y+9},pdfLabel,RGB(255,255,255),DT_CENTER);
        return;
    }
    HICON icon=nullptr;
    requestArtwork(j,ext);
    if(j.artwork && j.artwork->path==j.path && j.artwork->ready.load()){
        icon=j.artwork->icon;
        BITMAP bm{};
        if(j.artwork->image && GetObjectW(j.artwork->image,sizeof(bm),&bm) && bm.bmWidth>0 && bm.bmHeight>0){
            HDC source=CreateCompatibleDC(dc);
            if(source){
                auto old=SelectObject(source,j.artwork->image);
                int edge=std::min(bm.bmWidth,bm.bmHeight);
                SetStretchBltMode(dc,HALFTONE);SetBrushOrgEx(dc,0,0,nullptr);
                StretchBlt(dc,x-3,y-14,28,28,source,(bm.bmWidth-edge)/2,(bm.bmHeight-edge)/2,edge,edge,SRCCOPY);
                SelectObject(source,old);DeleteDC(source);return;
            }
        }
    }
    if(fileGroup(j.path)==archiveTab){
        fillBox(dc,{x-2,y-12,x+22,y+12},RGB(255,197,55),5);
        for(int i=0;i<7;i++)fillBox(dc,{x+8+(i%2)*2,y-12+3*i,x+11+(i%2)*2,y-10+3*i},RGB(78,61,41));
        return;
    }
    if(fileGroup(j.path)==videoTab){
        fillBox(dc,{x-3,y-10,x+23,y+10},RGB(32,107,182),5);
        drawLabel(dc,L"\u25B6",{x-2,y-12,x+22,y+12},uiStrong,colors.onAccent,DT_CENTER);return;
    }
    if(!icon){
        auto it=icons.find(ext);
        if(it==icons.end()){
            if(icons.size()>=128){
                auto old=icons.begin();
                if(old->second)DestroyIcon(old->second);
                icons.erase(old);
            }
            SHFILEINFOW info{};
            SHGetFileInfoW((L"file"+ext).c_str(),FILE_ATTRIBUTE_NORMAL,&info,sizeof(info),
                SHGFI_ICON|SHGFI_SMALLICON|SHGFI_USEFILEATTRIBUTES);
            it=icons.emplace(ext,info.hIcon).first;
        }
        icon=it->second;
    }
    if(icon)DrawIconEx(dc,x-2,y-12,icon,24,24,0,nullptr,DI_NORMAL);
    else drawLabel(dc,L"\uE8A5",{x,y-10,x+20,y+10},uiIcon,colors.subtle,DT_CENTER);
}
void dashboardRow(const DRAWITEMSTRUCT& d){
    if(d.itemID>=visibleJobs.size())return;
    const Job& j=*visibleJobs[d.itemID];
    PaintLayer layer(d.hDC,d.rcItem);HDC dc=layer.dc;const int saved=SaveDC(dc);
    RECT rowRect=d.rcItem;
    const bool chosen=d.itemState&ODS_SELECTED;
    const COLORREF status=statusColor(j);
    int cy=(rowRect.top+rowRect.bottom)/2;
    fillBox(dc,rowRect,colors.surface);
    if(chosen)fillBox(dc,rowRect,colors.selected,7);
    fillBox(dc,{rowRect.left,rowRect.bottom-1,rowRect.right,rowRect.bottom},colors.border);
    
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
            r.left+=5;
            auto dot=j.path.find_last_of(L'.');
            wstring ext=dot==wstring::npos?L"":j.path.substr(dot);
            if(!ext.empty())CharLowerBuffW(&ext[0],ext.size());
            if(ext.size()>16 || ext.find_first_of(L"\\/")!=wstring::npos)ext.clear();
            drawFileIcon(dc,*visibleJobs[d.itemID],ext,r.left,cy);
            r.left+=35;
        }else if(i==rowActionsColumn){
            int action=rowAction(j);
            toolIcon(dc,action,r.left,cy-9,colors.subtle,chosen?colors.selected:colors.surface);
            for(int x:{-6,0,6})fillBox(dc,{r.right-13+x,cy-1,r.right-10+x,cy+2},colors.subtle,1);
            continue;
        }else if(i==1){
            color=status;
            if(j.state==State::complete){
                drawLabel(dc,L"\uE73E",{r.left,r.top,r.left+18,r.bottom},uiIcon,status);
                r.left+=21;color=colors.text;
            }
        }else if(i==2 && r.right-r.left>77 && (j.state==State::complete || j.total>0 || j.segmentsTotal)){
            RECT track{r.left,cy-5,r.right-46,cy+5};
            fillBox(dc,track,colors.track,5);
            track.right=track.left+MulDiv(track.right-track.left,percentOf(j),100);
            if(track.right>track.left)fillBox(dc,track,j.state==State::paused?colors.disabled:j.state==State::failed?colors.red:colors.accent,5);
            r.left=r.right-44;
        }else if(i==5)color=j.state==State::downloading?colors.blue:colors.subtle;
        else if(i==6)color=j.priority==2?colors.amber:colors.subtle;
        else if(i>=7)color=colors.subtle;
        drawLabel(dc,buf,r,uiText,color,i==2?DT_RIGHT:DT_LEFT);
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
    styleFrame(window);skinControl(list);skinControl(searchBox);
    EnumThreadWindows(GetCurrentThreadId(),refreshFrame,0);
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
    rail=std::max(198,std::min(260,w/5));
    navStep=std::max(29,std::min(46,(h-50)/12));
    int y=10;
    for(int id=allTab;id<=programTab;++id){
        if(id==videoTab)y+=40;
        place(GetDlgItem(window,id),9,y,rail-18,navStep-2);y+=navStep;
    }
    place(themeButton,9,h-2*navStep,rail-18,navStep-2);
    place(GetDlgItem(window,settingsId),9,h-navStep,rail-18,navStep-2);
    int available=w-rail;
    int left=w-18-std::min(300,available/4);
    searchFrame={left,16,w-18,52};
    place(searchBox,left+31,24,w-left-58,20);
    int x=left-320;
    place(GetDlgItem(window,addId),x,16,112,36);x+=121;
    for(int id:{pauseAllId,resumeAllId,schedulerId,removeId,moreId}){
        place(GetDlgItem(window,id),x,16,37,36);x+=39;
    }
    place(list,rail+8,69,available-16,h-108);
    int area=available-GetSystemMetrics(SM_CXVSCROLL)-18;
    int widths[]={0,123,std::min(206,area/5),area>=1250?100:0,94,105,area>=1140?111:0,90,area>=1450?180:0,area>=900?68:0};
    widths[0]=area;
    for(int i=1;i<columnCount;++i)widths[0]-=widths[i];
    for(int i=0;i<columnCount;++i)
        if(ListView_GetColumnWidth(list,i)!=widths[i])ListView_SetColumnWidth(list,i,widths[i]);
    place(emptyList,rail+18,69+(h-108)/2,available-36,26);
    place(detail,rail+18,h-29,available-456,22);
    place(summary,w-432,h-29,248,22);
    place(totalSpeed,w-181,h-29,163,22);
    RedrawWindow(window,nullptr,nullptr,RDW_INVALIDATE|RDW_FRAME|RDW_ERASE|RDW_ALLCHILDREN);
}

WNDPROC searchProc=nullptr;
LRESULT CALLBACK searchHint(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    LRESULT result=CallWindowProcW(searchProc,h,msg,wp,lp);
    if(msg==WM_PAINT && GetFocus()!=h && !GetWindowTextLengthW(h)){
        RECT r{};GetClientRect(h,&r);HDC dc=GetDC(h);
        drawLabel(dc,L"Search",r,uiText,colors.subtle);
        ReleaseDC(h,dc);
    }
    return result;
}
