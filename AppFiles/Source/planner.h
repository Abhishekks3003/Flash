#pragma once
// The schedule only owns jobs explicitly sent to the manual queue.
struct Schedule {
    bool enabled=false;
    int start=540,stop=1020;
    int days=127;
    bool inside(int minute)const{
        return enabled && (start<stop?minute>=start && minute<stop:minute>=start || minute<stop);
    }
    bool runsOn(int minute,int weekday)const{
        int startDay=(start>stop && minute<stop)?(weekday+6)%7:weekday;
        return inside(minute) && (days & (1<<startDay));
    }
} schedule;
constexpr int connectionChoices[]={0,1,2,4,8,16,32};
void loadSchedule(){
    auto path=settingsPath();
    int selected=GetPrivateProfileIntW(L"Network",L"Connections",0,path.c_str());
    engine::preference()=0;
    for(int n:connectionChoices)if(n==selected)engine::preference()=n;
    wchar_t text[80]={};
    Schedule saved;
    int enabled=0;
    if(GetPrivateProfileStringW(L"Schedule",L"Window",L"",text,80,path.c_str())){
        std::wistringstream fields(text);
        wstring extra;
        if(!(fields>>enabled>>saved.days>>saved.start>>saved.stop) || (fields>>extra)){
            schedule=Schedule{};return;
        }
    }else{
        saved.start=GetPrivateProfileIntW(L"Schedule",L"Start",540,path.c_str());
        saved.stop=GetPrivateProfileIntW(L"Schedule",L"Stop",1020,path.c_str());
        saved.days=GetPrivateProfileIntW(L"Schedule",L"Days",127,path.c_str());
        enabled=GetPrivateProfileIntW(L"Schedule",L"Enabled",0,path.c_str());
    }
    saved.enabled=enabled==1 && saved.days!=0;
    schedule=saved.start>=0 && saved.start<1440 && saved.stop>=0 && saved.stop<1440 &&
        saved.start!=saved.stop && saved.days>=0 && saved.days<=127 ? saved : Schedule{};
}
bool scheduleActive(){
    SYSTEMTIME t{};GetLocalTime(&t);
    return schedule.runsOn(t.wHour*60+t.wMinute,t.wDayOfWeek);
}
void tickSchedule(bool queueChanged=false){
    if(closing)return;
    bool active=scheduleActive(),changed=false;
    for(size_t i=0;i<jobs.size();++i){
        auto& j=*jobs[i];
        if(j.cancelling)continue;
        if(active && j.state==State::waiting){
            j.scheduled=true;j.state=State::queued;
        }else if(!active && j.scheduled){
            if(j.state==State::downloading){j.requestPause();j.returnToQueue=true;}
            else if(j.state==State::queued)j.state=State::waiting;
            j.scheduled=false;
        }else continue;
        row(i);changed=true;
    }
    if(changed || queueChanged)pump(true);
}
wstring clockText(int minute){
    std::wostringstream out;out<<std::setfill(L'0')<<std::setw(2)<<minute/60<<L":"<<std::setw(2)<<minute%60;return out.str();
}
int clockValue(const wstring& s){
    if(s.size()!=5 || s[2]!=L':' || s.find_first_not_of(L"0123456789:")!=wstring::npos ||
       s.find(L':')!=2 || s.rfind(L':')!=2)return -1;
    int h=_wtoi(s.c_str()),m=_wtoi(s.c_str()+3);
    return h<24 && m<60?h*60+m:-1;
}
INT_PTR CALLBACK plannerProc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    if(auto brush=dialogColors(msg,wp))return brush;
    if(msg==WM_INITDIALOG){
        desktopDialog(h);
        SetWindowLongPtrW(h,GWLP_USERDATA,lp);
        if(lp==settingsId){
            for(auto label:{L"Always ask",L"Only delete entry",L"Also delete file"})
                SendDlgItemMessageW(h,801,CB_ADDSTRING,0,(LPARAM)label);
            SendDlgItemMessageW(h,801,CB_SETCURSEL,int(savedRemoval()),0);
            for(int n:connectionChoices){
                wstring label=n?adaptive::num(n):L"Auto (up to 32)";
                int index=SendDlgItemMessageW(h,805,CB_ADDSTRING,0,(LPARAM)label.c_str());
                if(n==engine::preference().load())SendDlgItemMessageW(h,805,CB_SETCURSEL,index,0);
            }
        }else{
            for(int i=0;i<7;++i)CheckDlgButton(h,810+i,(schedule.days & (1<<i))?BST_CHECKED:BST_UNCHECKED);
            CheckDlgButton(h,802,schedule.enabled?BST_CHECKED:BST_UNCHECKED);
            SetDlgItemTextW(h,803,clockText(schedule.start).c_str());
            SetDlgItemTextW(h,804,clockText(schedule.stop).c_str());
        }
        return TRUE;
    }
    if(msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL)){EndDialog(h,IDCANCEL);return TRUE;}
    if(msg!=WM_COMMAND || LOWORD(wp)!=IDOK)return FALSE;
    if(GetWindowLongPtrW(h,GWLP_USERDATA)==settingsId){
        int choice=SendDlgItemMessageW(h,801,CB_GETCURSEL,0,0);
        if(choice<0 || choice>2)return TRUE;
        int index=SendDlgItemMessageW(h,805,CB_GETCURSEL,0,0);
        if(index<0 || index>=int(sizeof(connectionChoices)/sizeof(int)))return TRUE;
        int cap=connectionChoices[index];
        if(history.empty() || !WritePrivateProfileStringW(L"Network",L"Connections",adaptive::num(cap).c_str(),settingsPath().c_str())){
            desktopNotice(h,L"Could not save connection settings.",L"Settings",MB_ICONWARNING);return TRUE;
        }
        engine::preference()=cap;
        saveRemoval(Removal(choice));
    }else{
        int a=clockValue(value(GetDlgItem(h,803))),b=clockValue(value(GetDlgItem(h,804)));
        if(a<0 || b<0 || a==b){
            desktopNotice(h,L"Enter two different times in 24-hour HH:MM format.",L"Scheduler",MB_ICONWARNING);return TRUE;
        }
        auto file=settingsPath();
        bool on=IsDlgButtonChecked(h,802)==BST_CHECKED;
        int days=0;
        for(int i=0;i<7;++i)if(IsDlgButtonChecked(h,810+i)==BST_CHECKED)days|=1<<i;
        if(on && !days){desktopNotice(h,L"Select at least one start day.",L"Scheduler",MB_ICONWARNING);return TRUE;}
        std::wostringstream record;
        record<<int(on)<<L' '<<days<<L' '<<a<<L' '<<b;
        if(history.empty() || !WritePrivateProfileStringW(L"Schedule",L"Window",record.str().c_str(),file.c_str())){
            desktopNotice(h,L"Could not save schedule.",L"Scheduler",MB_ICONERROR);return TRUE;
        }
        loadSchedule();tickSchedule();
    }
    EndDialog(h,IDOK);return TRUE;
}
