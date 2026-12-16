#pragma once
// Only scheme and host are case insensitive. Preserve signed queries,
// path case and parameter order. Fragments are not sent to HTTP servers.
wstring batchLinkKey(const wstring& url){
    wstring key=url.substr(0,url.find(L'#'));
    auto scheme=key.find(L"://");
    if(scheme==wstring::npos)return key;
    auto end=key.find_first_of(L"/?",scheme+3);
    wstring base=lowerCase(key.substr(0,end));
    if(end==wstring::npos)return base+L"/";
    return base+(key[end]==L'?'?L"/":L"")+key.substr(end);
}
bool skipExisting(const Job& j){
    return !j.cancelling && !retryable(j.state) && (j.state!=State::complete || existingDownload(j));
}
bool batchCollision(const std::set<wstring>& paths,const wstring& key){
    if(paths.count(key))return true;
    for(auto suffix:transferSuffixes){
        auto n=wcslen(suffix);
        if(paths.count(key+suffix) || (key.size()>=n && !key.compare(key.size()-n,n,suffix) &&
           paths.count(key.substr(0,key.size()-n))))return true;
    }
    return false;
}
wstring prepareBatch(std::wistream& input,const wstring& folder,bool manual,bool skip,
                     std::vector<std::unique_ptr<Job>>& batch,int& duplicates){
    std::set<wstring> urls,paths;
    std::set<unsigned> used;
    std::map<wstring,int> copies;
    std::multimap<wstring,const Job*> existing;
    for(const auto& j:jobs){
        paths.insert(lowerCase(j->path));
        used.insert(j->batch);
        if(skip)existing.emplace(batchLinkKey(j->url),j.get());
    }
    unsigned group=1;
    while(used.count(group))++group;
    if(group>65535)return L"Too many batches. Clear some completed entries.";
    wstring line;
    int lineNumber=0;
    while(std::getline(input,line)){
        ++lineNumber;
        wstring url=adaptive::trim(line);
        if(url.empty())continue;
        auto scheme=url.find(L"://");
        if(scheme!=wstring::npos)url.replace(0,scheme,lowerCase(url.substr(0,scheme)));
        if(!validStreamUrl(url)){
            return L"Check the HTTP or HTTPS link on line "+decimal(lineNumber);
        }
        auto key=batchLinkKey(url);
        auto matches=existing.equal_range(key);
        if(!urls.insert(key).second || std::any_of(matches.first,matches.second,
                [](const auto& match){return skipExisting(*match.second);})){
            ++duplicates;continue;
        }
        wstring name=downloadName(url),path=folder+name;
        int& copy=copies[lowerCase(name)];
        auto dot=name.find_last_of(L'.');
        wstring stem=name.substr(0,dot),ext=dot==wstring::npos?L"":name.substr(dot);
        for(;;){
            if(path.size()+20>=MAX_PATH)return L"Choose a shorter destination folder.";
            if(!batchCollision(paths,lowerCase(path))){
                if(absentOnDisk(path)){
                    if(!hasTransferData(path))break;
                }else if(GetFileAttributesW(path.c_str())==INVALID_FILE_ATTRIBUTES)return L"Cannot access the destination.";
            }
            path=folder+stem+L" ("+decimal(++copy)+L")"+ext;
        }
        paths.insert(lowerCase(path));
        std::unique_ptr<Job> j(new Job);
        j->batch=group;j->url=url;j->path=path;j->stream=adaptive::manifestUrl(url);
        j->state=manual?State::waiting:State::queued;
        batch.push_back(std::move(j));
    }
    if(batch.empty())return duplicates?L"All links are already in Downloads. Uncheck Skip to add copies.":L"Paste at least one download link.";
    return {};
}
INT_PTR CALLBACK batchProc(HWND h,UINT msg,WPARAM wp,LPARAM){
    if(auto brush=dialogColors(msg,wp))return brush;
    if(msg==WM_INITDIALOG){
        desktopDialog(h);
        SetDlgItemTextW(h,822,downloadsFolder().c_str());
        CheckDlgButton(h,826,BST_CHECKED);
        SendDlgItemMessageW(h,821,EM_SETLIMITTEXT,1024*1024,0);
        return TRUE;
    }
    if(msg==WM_CLOSE || (msg==WM_COMMAND && LOWORD(wp)==IDCANCEL)){EndDialog(h,IDCANCEL);return TRUE;}
    if(msg!=WM_COMMAND)return FALSE;
    if(LOWORD(wp)==823){
        BROWSEINFOW browse{};browse.hwndOwner=h;browse.lpszTitle=L"Choose download folder";
        browse.ulFlags=BIF_RETURNONLYFSDIRS|BIF_NEWDIALOGSTYLE;
        auto item=SHBrowseForFolderW(&browse);
        if(item){wchar_t path[MAX_PATH];if(SHGetPathFromIDListW(item,path))SetDlgItemTextW(h,822,path);CoTaskMemFree(item);}
        return TRUE;
    }
    if(LOWORD(wp)!=IDOK && LOWORD(wp)!=824)return FALSE;
    wchar_t full[MAX_PATH];
    wstring folder=adaptive::trim(value(GetDlgItem(h,822)));
    DWORD length=GetFullPathNameW(folder.c_str(),MAX_PATH,full,nullptr);
    DWORD attrs=length && length<MAX_PATH?GetFileAttributesW(full):INVALID_FILE_ATTRIBUTES;
    if(folder.empty() || attrs==INVALID_FILE_ATTRIBUTES || !(attrs&FILE_ATTRIBUTE_DIRECTORY)){
        SetDlgItemTextW(h,825,L"Choose an existing download folder.");return TRUE;
    }
    folder=full;if(folder.back()!=L'\\')folder+=L'\\';
    std::wistringstream input(value(GetDlgItem(h,821)));
    std::vector<std::unique_ptr<Job>> batch;
    int duplicates=0;
    bool manual=LOWORD(wp)==824;
    auto error=prepareBatch(input,folder,manual,IsDlgButtonChecked(h,826)==BST_CHECKED,batch,duplicates);
    if(!error.empty()){SetDlgItemTextW(h,825,error.c_str());return TRUE;}
    unsigned group=batch.front()->batch;
    size_t before=jobs.size();
    jobs.reserve(before+batch.size());
    for(auto& j:batch)jobs.push_back(std::move(j));
    if(!save()){
        jobs.resize(before);
        SetDlgItemTextW(h,825,L"Could not save the batch. No downloads were added.");return TRUE;
    }
    refreshView(allTab);
    if(manual)tickSchedule();else pump();
    wstring summary=L"Batch "+decimal(group)+L"    Added "+decimal(batch.size())+L"    Duplicates skipped "+decimal(duplicates);
    SetWindowTextW(detail,summary.c_str());
    EndDialog(h,IDOK);return TRUE;
}
