// Per-user registration. Only touch Flash's native messaging default value.
bool setBrowserHost(HKEY root,const wstring& browser,const wstring& manifest,bool connect){
    auto key=L"Software\\"+browser+L"\\NativeMessagingHosts\\local.download_manager.video";
    HKEY host=nullptr;
    LONG rc=connect?RegCreateKeyExW(root,key.c_str(),0,nullptr,0,KEY_SET_VALUE,nullptr,&host,nullptr):
        RegOpenKeyExW(root,key.c_str(),0,KEY_QUERY_VALUE|KEY_SET_VALUE,&host);
    if(rc!=ERROR_SUCCESS)return !connect && rc==ERROR_FILE_NOT_FOUND;
    if(connect){
        rc=RegSetValueExW(host,nullptr,0,REG_SZ,reinterpret_cast<const BYTE*>(manifest.c_str()),
                          DWORD((manifest.size()+1)*sizeof(wchar_t)));
    }else{
        // A different installation may have taken over since this copy ran.
        wchar_t value[MAX_PATH+1]={};
        DWORD type=0,len=MAX_PATH*sizeof(wchar_t);
        rc=RegQueryValueExW(host,nullptr,nullptr,&type,reinterpret_cast<BYTE*>(value),&len);
        if(rc==ERROR_SUCCESS && type==REG_SZ && lstrcmpiW(value,manifest.c_str())==0)
            rc=RegDeleteValueW(host,nullptr);
        if(rc==ERROR_FILE_NOT_FOUND)rc=ERROR_SUCCESS;
    }
    RegCloseKey(host);
    return rc==ERROR_SUCCESS;
}
void browserSetup(HWND h,bool connect){
    wstring root;
    try{root=programDirectory();}catch(...){}
    auto manifest=root+L"AppFiles\\Browser\\video-host.json";
    auto extension=root+L"extension";
    if(root.empty() || manifest.size()>=MAX_PATH ||
       (connect && (!regularFile(manifest) || !regularFile(root+L"AppFiles\\Browser\\VideoBridge.exe") ||
                    !regularFile(extension+L"\\manifest.json")))){
        desktopNotice(h,L"Extract the entire Flash ZIP to a short folder path, then try again.",
                      L"Browser setup",MB_ICONWARNING);return;
    }
    if(desktopNotice(h,connect?
        L"Connect Chrome, Brave and Edge to this copy of Flash for your Windows account? This replaces any previous Flash connection. Install the extension separately.":
        L"Disconnect this copy of Flash from Chrome, Brave and Edge? Remove the extension separately in your browser.",
        L"Browser setup",MB_YESNO|MB_DEFBUTTON2)!=IDYES)return;
    wstring failed;
    for(auto browser:{L"Google\\Chrome",L"Microsoft\\Edge",L"BraveSoftware\\Brave-Browser"}){
        if(!setBrowserHost(HKEY_CURRENT_USER,browser,manifest,connect))failed+=wstring(L"\n")+browser;
    }
    if(!failed.empty()){
        desktopNotice(h,(L"Could not update browser settings for"+failed).c_str(),L"Browser setup",MB_ICONWARNING);
        return;
    }
    if(connect){
        ShellExecuteW(h,L"open",extension.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
        desktopNotice(h,L"In your browser, open Manage extensions and enable Developer mode. Choose Load unpacked and select the extension folder inside Flash. Refresh open tabs.",
                      L"Browser connection ready",MB_ICONINFORMATION);
    }else desktopNotice(h,L"Flash has disconnected this folder. You can now remove the browser extension.",
                       L"Browser setup",MB_ICONINFORMATION);
}
