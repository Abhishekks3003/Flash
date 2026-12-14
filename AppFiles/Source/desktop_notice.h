#pragma once
// Standard notices and confirmations share the same layout. Never make
// a destructive action the default when Enter or Escape is pressed.
struct DesktopNotice {
    wstring text,title;
    UINT flags;
    bool cancelDownload;
};
INT_PTR CALLBACK noticeProc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    if(auto brush=dialogColors(msg,wp))return brush;
    if(msg==WM_INITDIALOG){
        auto& notice=*reinterpret_cast<DesktopNotice*>(lp);
        bool question=(notice.flags&0x0f)==MB_YESNO;
        desktopDialog(h,notice.cancelDownload?IDRETRY:question?IDCANCEL:IDOK);
        SetDlgItemTextW(h,950,notice.title.find(L"Flash - ")==0?notice.title.c_str()+8:notice.title.c_str());
        auto edit=GetDlgItem(h,901);
        wstring text;
        for(auto ch:notice.text){
            if(ch==L'\n' && !text.empty() && text.back()!=L'\r')text+=L'\r';
            text+=ch;
        }
        SetWindowTextW(edit,text.c_str());
        SendMessageW(edit,EM_SETSEL,0,0);
        ShowWindow(GetDlgItem(h,IDRETRY),notice.cancelDownload?SW_SHOWNA:SW_HIDE);
        if(question){
            SetDlgItemTextW(h,IDOK,notice.cancelDownload?L"Cancel download":notice.title==L"Permanently delete downloads"?L"Delete permanently":L"Yes");
            SetDlgItemTextW(h,IDCANCEL,notice.cancelDownload?L"Keep download":L"No");
        }else{
            ShowWindow(GetDlgItem(h,IDCANCEL),SW_HIDE);
            SetDlgItemTextW(h,IDOK,L"OK");
        }
        RECT client{},outer{},area{};
        GetClientRect(h,&client);GetWindowRect(h,&outer);GetClientRect(edit,&area);
        HDC dc=GetDC(edit);auto old=SelectObject(dc,(HFONT)SendMessageW(edit,WM_GETFONT,0,0));
        TEXTMETRICW metrics{};GetTextMetricsW(dc,&metrics);
        SelectObject(dc,old);ReleaseDC(edit,dc);
        int lines=SendMessageW(edit,EM_GETLINECOUNT,0,0);
        int wanted=std::max(3,std::min(15,lines+1))*int(metrics.tmHeight)+4;
        int delta=wanted-area.bottom;
        SetWindowPos(edit,nullptr,0,0,area.right,wanted,SWP_NOZORDER|SWP_NOMOVE);
        for(int id:{IDOK,IDCANCEL,IDRETRY}){
            HWND child=GetDlgItem(h,id);RECT r{};GetWindowRect(child,&r);
            MapWindowPoints(nullptr,h,(POINT*)&r,2);
            SetWindowPos(child,nullptr,r.left,r.top+delta,0,0,SWP_NOZORDER|SWP_NOSIZE);
        }
        SetWindowPos(h,nullptr,outer.left,outer.top-delta/2,outer.right-outer.left,outer.bottom-outer.top+delta,SWP_NOZORDER);
        int def=question?IDCANCEL:IDOK;
        SendMessageW(h,DM_SETDEFID,def,0);SetFocus(GetDlgItem(h,def));return FALSE;
    }
    if(msg==WM_CLOSE){EndDialog(h,IDCANCEL);return TRUE;}
    if(msg==WM_COMMAND && (LOWORD(wp)==IDOK || LOWORD(wp)==IDCANCEL || LOWORD(wp)==IDRETRY)){
        EndDialog(h,LOWORD(wp));return TRUE;
    }
    return FALSE;
}
int desktopNotice(HWND owner,const wchar_t* text,const wchar_t* title,UINT flags,bool cancelDownload=false){
    DesktopNotice notice{text,title,flags,cancelDownload};
    auto result=DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(110),owner,noticeProc,(LPARAM)&notice);
    if(result==-1)return cancelDownload?IDNO:MessageBoxW(owner,text,title,flags);
    if(result==IDRETRY && cancelDownload)return IDRETRY;
    if((flags&0x0f)==MB_YESNO)return result==IDOK?IDYES:IDNO;
    return IDOK;
}
void confirmCancel(Job& job){
    Job* target=&job;
    auto path=job.path;
    auto text=nameOf(path)+L"\n\nCancelling deletes the partial file and keeps a Cancelled entry in your history. Pause to keep the downloaded data.";
    int answer=desktopNotice(job.progressWindow?job.progressWindow:window,text.c_str(),L"Flash - Cancel download?",MB_YESNO|MB_DEFBUTTON2,true);
    if(closing || indexOf(target)<0 || target->path!=path || target->state==State::complete)return;
    if(answer==IDYES)cancelTransfer(*target);
    else if(answer==IDRETRY)pauseTransfer(*target);
}
