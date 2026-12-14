#define UNICODE
#include "download.h"
#include <windows.h>
#include <wininet.h>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>
#include <stdexcept>
#include <iostream>
#include <limits>
#include <cerrno>
#include <sstream>
#include <atomic>
#include <process.h>
#include <algorithm>

using std::wstring;
struct Internet {
    HINTERNET h;
    ~Internet() { if (h) InternetCloseHandle(h); }
};
struct File {
    HANDLE h;
    ~File() { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    void close() { CloseHandle(h); h = INVALID_HANDLE_VALUE; }
};
void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
wstring header(HINTERNET request, const wchar_t* name) {
    wchar_t buffer[8192] = {};
    wcscpy(buffer, name);
    DWORD size = sizeof(buffer);
    if (!HttpQueryInfoW(request, HTTP_QUERY_CUSTOM, buffer, &size, nullptr)) {
        check(GetLastError() == ERROR_HTTP_HEADER_NOT_FOUND, "Cannot read response headers.");
        return L"";
    }
    return wstring(buffer, size / sizeof(wchar_t));
}
long long number(const wstring& s) {
    check(!s.empty() && s.find_first_not_of(L"0123456789") == wstring::npos, "Invalid byte count.");
    errno = 0;
    long long n = wcstoll(s.c_str(), nullptr, 10);
    check(errno != ERANGE, "Byte count is too large.");
    return n;
}
wstring decimal(long long value) {
    std::wostringstream stream;
    stream << value;
    return stream.str();
}
bool strong(const wstring& tag) {
    return tag.size() >= 2 && tag.front() == L'"' && tag.back() == L'"' &&
           tag.substr(1,tag.size()-2).find_first_of(L"\"\r\n") == wstring::npos;
}
#include "range_engine.h"
// A new signature may change. Keep the origin, full path and every other
// query parameter (including item, language and rendition) in the identity.
static wstring assetKey(const wstring& url){
    auto query=url.find(L'?');
    if(query==wstring::npos)return url;
    wstring key=url.substr(0,query);
    auto slash=key.find(L'/',key.find(L"://")+3);
    if(slash==wstring::npos || slash+1==key.size())return url;
    while(query!=wstring::npos){
        auto next=url.find(L'&',query+1);
        auto pair=url.substr(query+1,next-query-1);
        auto name=pair.substr(0,pair.find(L'='));
        if(!name.empty())CharLowerBuffW(&name[0],name.size());
        bool temporary=name==L"expires" || name==L"expire" || name==L"exp" ||
            name==L"signature" || name==L"sig" || name==L"token" || name==L"policy" ||
            name==L"key-pair-id" || name==L"hdnea" || name==L"hdnts" ||
            name==L"x-amz-signature" || name==L"x-amz-date" || name==L"x-amz-expires" ||
            name==L"x-amz-credential" || name==L"x-amz-security-token" ||
            name==L"x-goog-signature" || name==L"x-goog-date" || name==L"x-goog-expires" ||
            name==L"oh" || name==L"oe";
        if(!temporary)key+=L"&"+pair;
        query=next;
    }
    return key;
}
bool sameAsset(const wstring& saved,const wstring& candidate){
    if(saved==candidate)return true;
    if(saved.find(L"https://")!=0 && saved.find(L"http://")!=0)return false;
    auto path=saved.substr(0,saved.find(L'?'));
    if(path!=candidate.substr(0,candidate.find(L'?')))return false;
    auto key=assetKey(saved);
    // Don't equate two generic endpoints identified only by an opaque token.
    auto leaf=path.substr(path.find_last_of(L'/')+1);
    if(key==path && (leaf.empty() || !_wcsicmp(leaf.c_str(),L"download") ||
        !_wcsicmp(leaf.c_str(),L"file") || !_wcsicmp(leaf.c_str(),L"download.php")))return false;
    return key==assetKey(candidate);
}
// Static public pages often render a new signed href for the same asset.
// Only inspect a bounded HTML response. Never execute scripts or download
// an arbitrary first link from the referring page.
wstring refreshFileLink(const wstring& page,const wstring& saved,const std::function<bool()>& stopped){
    if(page.find(L"https://")!=0 || saved.find(L'?')==wstring::npos || stopped())return {};
    Internet session{InternetOpenW(L"DownloadManager/0.1",INTERNET_OPEN_TYPE_PRECONFIG,nullptr,nullptr,0)};
    if(!session.h)return {};
    DWORD timeout=5000;
    InternetSetOptionW(session.h,INTERNET_OPTION_CONNECT_TIMEOUT,&timeout,sizeof(timeout));
    InternetSetOptionW(session.h,INTERNET_OPTION_RECEIVE_TIMEOUT,&timeout,sizeof(timeout));
    Internet req{InternetOpenUrlW(session.h,page.c_str(),nullptr,0,INTERNET_FLAG_RELOAD|
        INTERNET_FLAG_NO_CACHE_WRITE|INTERNET_FLAG_NO_UI|INTERNET_FLAG_NO_COOKIES|
        INTERNET_FLAG_NO_AUTH|INTERNET_FLAG_NO_AUTO_REDIRECT,0)};
    DWORD status=0,size=sizeof(status);
    if(!req.h || !HttpQueryInfoW(req.h,HTTP_QUERY_STATUS_CODE|HTTP_QUERY_FLAG_NUMBER,&status,&size,nullptr)
        || status!=200 || _wcsnicmp(header(req.h,L"Content-Type").c_str(),L"text/html",9))return {};
    std::string html;
    DWORD start=GetTickCount();
    for(;;){
        char buffer[16384];DWORD n=0;
        if(stopped() || GetTickCount()-start>8000 || html.size()>2*1024*1024 ||
           !InternetReadFile(req.h,buffer,sizeof(buffer),&n))return {};
        if(!n)break;
        html.append(buffer,n);
    }
    wstring match;
    for(size_t pos=0;(pos=html.find('=',pos))!=std::string::npos;){
        size_t end=pos++;
        while(end && isspace((unsigned char)html[end-1]))--end;
        if(!((end>=4 && !_strnicmp(html.data()+end-4,"href",4)) ||
             (end>=3 && !_strnicmp(html.data()+end-3,"src",3))))continue;
        while(pos<html.size() && isspace((unsigned char)html[pos]))++pos;
        if(pos>=html.size() || (html[pos]!='"' && html[pos]!='\''))continue;
        auto quote=html[pos++];
        end=html.find(quote,pos);
        if(end==std::string::npos || end-pos>12000)continue;
        std::string raw=html.substr(pos,end-pos);pos=end+1;
        if(raw.empty() || raw.find_first_of("\r\n\\")!=std::string::npos || raw.find('\0')!=std::string::npos)continue;
        for(size_t at=0;(at=raw.find("&amp;",at))!=std::string::npos;++at)raw.replace(at,5,"&");
        wchar_t relative[12001]={},absolute[12001]={};DWORD count=12001;
        if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,raw.data(),raw.size(),relative,12000) ||
           !InternetCombineUrlW(page.c_str(),relative,absolute,&count,ICU_NO_ENCODE))continue;
        wstring link=absolute;
        if(link==saved || !sameAsset(saved,link))continue;
        if(!match.empty() && match!=link)return {};
        match=link;
    }
    return match;
}
static const char* unavailable(DWORD status){
    switch(status){
    case 400:return "The server rejected this link (400).";
    case 401:return "Sign-in required (401). Reopen the source in your browser.";
    case 403:return "Access denied (403). The link may have expired.";
    case 404:return "Source not found (404). Check the original page.";
    case 410:return "This link is no longer available (410).";
    default:return nullptr;
    }
}
static DownloadResult attemptTransfer(wstring url, wstring dest, ProgressCallback progress, ConnectionCallback connection,
                   PaceCallback pace,bool redownload,const wstring& redirect,std::function<void(int)> resumeCapability,bool recovering) {
    check(url.find(L"https://") == 0 || url.find(L"http://") == 0, "Use an HTTP or HTTPS URL.");
    check(url.find_first_of(L"\r\n") == wstring::npos, "Invalid URL.");
    wstring part = dest + L".part", meta = part + L".state";
    // A power loss can leave the empty temporary lock on disk. An active
    // writer still holds an exclusive handle, so reopening it will fail.
    wstring lockPath=part+L".lock";
    WIN32_FILE_ATTRIBUTE_DATA oldLock{};
    bool stale=GetFileAttributesExW(lockPath.c_str(),GetFileExInfoStandard,&oldLock) &&
        (oldLock.dwFileAttributes&FILE_ATTRIBUTE_TEMPORARY) &&
        !(oldLock.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)) &&
        !oldLock.nFileSizeHigh && !oldLock.nFileSizeLow &&
        GetFileAttributesW(meta.c_str())!=INVALID_FILE_ATTRIBUTES;
    File lock{CreateFileW(lockPath.c_str(), GENERIC_WRITE, 0, nullptr, stale?OPEN_ALWAYS:CREATE_NEW,
                          FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr)};
    check(lock.h != INVALID_HANDLE_VALUE, "Cannot lock destination. Check folder and active downloads.");
    check(GetFileAttributesW(dest.c_str()) == INVALID_FILE_ATTRIBUTES, "Destination already exists.");
    bool existing = GetFileAttributesW(part.c_str()) != INVALID_FILE_ATTRIBUTES;
    File state{CreateFileW(meta.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                           existing ? OPEN_EXISTING : CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
    check(state.h != INVALID_HANDLE_VALUE, "Cannot open download state. Choose a new output name.");
    File data{CreateFileW(part.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                          existing ? OPEN_EXISTING : CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
    check(data.h != INVALID_HANDLE_VALUE, "Cannot open partial file.");
    LARGE_INTEGER length{};
    check(GetFileSizeEx(data.h,&length), "Cannot measure partial file.");
    long long offset = length.QuadPart;
    wstring prefix = url + L"\n", tag;
    if (existing) {
        DWORD size = GetFileSize(state.h,nullptr), got;
        check(size <= 131072 && size % sizeof(wchar_t) == 0, "Invalid download state.");
        std::vector<wchar_t> bytes(size/sizeof(wchar_t)+1);
        check(ReadFile(state.h,bytes.data(),size,&got,nullptr) && got == size,"Cannot read state.");
        wstring record(bytes.data(),size/sizeof(wchar_t));
        check(record.empty() || record.compare(0,prefix.size(),prefix) == 0, "Partial file belongs to another URL.");
        if (!record.empty()) tag = record.substr(prefix.size());
    }
    bool resume = offset > 0 && strong(tag);
    Internet session{InternetOpenW(L"DownloadManager/0.1", INTERNET_OPEN_TYPE_PRECONFIG,nullptr,nullptr,0)};
    check(session.h, "Cannot initialize Windows networking.");
    engine::configure(session.h);
    wstring headers = L"Accept-Encoding: identity\r\n";
    if (resume) headers += L"Range: bytes="+decimal(offset)+L"-\r\nIf-Range: "+tag+L"\r\n";
    Internet req{nullptr};
    DWORD status=0,size=sizeof(status);
    const wstring original=url;
    for(int attempt=0;;++attempt){
        req.h=InternetOpenUrlW(session.h,url.c_str(),headers.c_str(),headers.size(),
            INTERNET_FLAG_RELOAD|INTERNET_FLAG_NO_CACHE_WRITE|INTERNET_FLAG_NO_UI|INTERNET_FLAG_NO_COOKIES,0);
        if(!req.h)throw TransientTransfer("Connection failed. Try again to resume.");
        size=sizeof(status);
        if(!HttpQueryInfoW(req.h,HTTP_QUERY_STATUS_CODE|HTTP_QUERY_FLAG_NUMBER,&status,&size,nullptr))
            throw TransientTransfer("Missing HTTP status.");
        if(status==408 || status==500 || status==502 || status==503 || status==504)
            throw TransientTransfer("Server temporarily unavailable.");
        const char* failure=unavailable(status);
        if(redownload && (status==200 || status==206)){
            wstring type=header(req.h,L"Content-Type");
            auto dot=dest.find_last_of(L'.');
            wstring ext=dot==wstring::npos?L"":dest.substr(dot);
            if(!_wcsnicmp(type.c_str(),L"text/html",9) && _wcsicmp(ext.c_str(),L".html") && _wcsicmp(ext.c_str(),L".htm"))
                failure="The server returned a web page instead of the file.";
            if(attempt && !failure){
                wchar_t finalUrl[12001]={};DWORD length=sizeof(finalUrl);
                if(!InternetQueryOptionW(req.h,INTERNET_OPTION_URL,finalUrl,&length) ||
                   !sameAsset(original,finalUrl))
                    throw SourceUnavailable("The refreshed link does not match the original file.");
            }
        }
        if(!failure)break;
        // Only replay the browser's original GET before writing any data.
        if(!redownload || attempt || offset || redirect.empty() || redirect==url ||
           redirect.find(L"https://")!=0 || redirect.find_first_of(L"\r\n")!=wstring::npos)
            throw SourceUnavailable(failure);
        if(progress && !progress(0,-1))return DownloadResult::paused;
        InternetCloseHandle(req.h);req.h=nullptr;url=redirect;
    }
    wstring newTag = header(req.h,L"ETag");
    long long total = -1;
    wstring len = header(req.h,L"Content-Length");
    if (status == 206 && resume) {
        wstring range = header(req.h,L"Content-Range");
        wstring start = L"bytes "+decimal(offset)+L"-";
        auto slash = range.find(L'/');
        check(range.compare(0,start.size(),start)==0 && slash != wstring::npos && newTag == tag,"Resume response mismatch.");
        total = number(range.substr(slash+1));
        check(total > offset && number(range.substr(start.size(),slash-start.size())) == total-1 &&
              (len.empty() || number(len)==total-offset), "Incomplete response range.");
        std::cout << "Resuming at byte " << offset << std::endl;
    } else if (status == 200) {
        if(recovering && resume && newTag!=tag)
            throw SourceUnavailable("The file changed during recovery. Partial data was kept.");
        if (!len.empty()) total = number(len);
        offset = 0;
        check(SetEndOfFile(data.h) && FlushFileBuffers(data.h),"Cannot reset partial file.");
        wstring record = prefix + (strong(newTag) ? newTag : L"");
        DWORD written, count = record.size()*sizeof(wchar_t);
        SetFilePointer(state.h,0,nullptr,FILE_BEGIN);
        check(WriteFile(state.h,record.data(),count,&written,nullptr) && written==count &&
              SetEndOfFile(state.h) && FlushFileBuffers(state.h),"Cannot save state.");
    } else if (status == 416 && resume && tag == newTag &&
               header(req.h,L"Content-Range")==L"bytes */"+decimal(offset)) {
        total = offset;
    } else {
        throw std::runtime_error("Unexpected HTTP status "+std::to_string(status)+". Use a direct file URL.");
    }
    LARGE_INTEGER pos; pos.QuadPart=offset;
    check(SetFilePointerEx(data.h,pos,nullptr,FILE_BEGIN),"Cannot seek partial file.");
    int connectionId=1;
    const auto ranges=header(req.h,L"Accept-Ranges");
    const bool canRange=strong(newTag) && _wcsicmp(ranges.c_str(),L"none")!=0;
    if(resumeCapability)resumeCapability(!canRange?0:status==206 || !_wcsicmp(ranges.c_str(),L"bytes")?1:-1);
    if(status!=416 && total-offset>=2*1024*1024 && canRange && engine::ceiling()>1){
        // Commit available data before paying the cost of new range requests.
        char prefixBuffer[8192];DWORD got=0,written=0;
        if(!InternetReadFile(req.h,prefixBuffer,sizeof(prefixBuffer),&got)||!got)throw TransientTransfer("Initial response interrupted.");
        check(WriteFile(data.h,prefixBuffer,got,&written,nullptr)&&written==got,"Disk write failed.");
        offset+=got;
        if(progress && !progress(offset,total)){
            check(FlushFileBuffers(data.h),"Cannot save partial download.");return DownloadResult::paused;
        }
        InternetCloseHandle(req.h);req.h=nullptr;
        connectionId=laneCount(total-offset)+1;
        auto result=parallelDownload(url,newTag,data.h,offset,total,progress,connection,pace);
        if(result==WaveResult::paused)return DownloadResult::paused;
        if(result==WaveResult::complete)status=416;
        else {
            wstring retry=L"Accept-Encoding: identity\r\n";
            if(offset)retry+=L"Range: bytes="+decimal(offset)+L"-\r\nIf-Range: "+newTag+L"\r\n";
            req.h=InternetOpenUrlW(session.h,url.c_str(),retry.c_str(),retry.size(),
                INTERNET_FLAG_RELOAD|INTERNET_FLAG_NO_CACHE_WRITE|INTERNET_FLAG_NO_UI|INTERNET_FLAG_NO_COOKIES,0);
            size=sizeof(status);
            if(!req.h || !HttpQueryInfoW(req.h,HTTP_QUERY_STATUS_CODE|HTTP_QUERY_FLAG_NUMBER,&status,&size,nullptr) ||
               status==408 || status>=500)throw TransientTransfer("Fallback interrupted.");
            check(header(req.h,L"ETag")==newTag,"Source changed. Retry to continue.");
            check(status==200 || (status==206 && header(req.h,L"Content-Range")==L"bytes "+decimal(offset)+L"-"+decimal(total-1)+L"/"+decimal(total)),
                "Fallback response does not match the file.");
            char discard[65536];
            for(long long skip=status==200?offset:0;skip>0;){
                DWORD got=0;
                if(!InternetReadFile(req.h,discard,std::min<long long>(sizeof(discard),skip),&got)||!got)throw TransientTransfer("Fallback interrupted.");
                skip-=got;
            }
        }
    }
    char buffer[65536];
    const long long startOffset=offset;
    DWORD lastConnectionUpdate=GetTickCount();
    DWORD lastFlush=lastConnectionUpdate;
    if(connection && status!=416)connection(connectionId,0,L"Receiving",total-offset,{offset,startOffset,0});
    while (status != 416) {
        if (progress && !progress(offset, total)) {
            check(FlushFileBuffers(data.h), "Cannot save partial download.");
            if(connection)connection(connectionId,offset-startOffset,L"Paused",total-startOffset,{offset,startOffset,offset-startOffset});
            return DownloadResult::paused;
        }
        DWORD got=0, written=0;
        if(!InternetReadFile(req.h,buffer,sizeof(buffer),&got))throw TransientTransfer("Transfer interrupted. Try again to resume.");
        if (!got) break;
        if(pace)pace(got);
        check(total < 0 || got <= total-offset,"Server exceeded declared size.");
        check(WriteFile(data.h,buffer,got,&written,nullptr) && written==got,"Disk write failed.");
        offset += got;
        if(GetTickCount()-lastFlush>=5000){
            check(FlushFileBuffers(data.h),"Cannot save partial download.");
            lastFlush=GetTickCount();
        }
        DWORD now=GetTickCount();
        if(connection && now-lastConnectionUpdate>=200){
            connection(connectionId,offset-startOffset,L"Receiving",total-startOffset,{offset,startOffset,offset-startOffset});
            lastConnectionUpdate=now;
        }
    }
    if(connection && status!=416)connection(connectionId,offset-startOffset,L"Closed",total-startOffset,{offset,startOffset,offset-startOffset});
    if(total>=0 && total!=offset)throw TransientTransfer("Incomplete download. Try again to resume.");
    check(FlushFileBuffers(data.h),"Cannot flush output.");
    if(progress && !progress(offset,total))return DownloadResult::paused;
    data.close();
    check(MoveFileW(part.c_str(),dest.c_str()),"Cannot finalize output.");
    state.close();
    DeleteFileW(meta.c_str());
    std::cout << "Downloaded " << offset << " bytes.\n";
    return DownloadResult::complete;
}
DownloadResult run(wstring url,wstring dest,ProgressCallback progress,ConnectionCallback connection,
                   PaceCallback pace,bool redownload,const wstring& redirect,std::function<void(int)> capability){
    long long current=0,size=-1;
    auto notify=[&](long long n,long long total){
        current=n;size=total;return !progress || progress(n,total);
    };
    for(int retry=0;;++retry){
        try{return attemptTransfer(url,dest,notify,connection,pace,redownload,redirect,capability,retry!=0);}
        catch(const TransientTransfer&){
            if(retry>=5)throw;
            if(connection)connection(1,current,L"Reconnecting",size,{});
            for(int i=0;i<(10<<retry);++i){
                if(!notify(current,size))return DownloadResult::paused;
                Sleep(100);
            }
        }
    }
}
#ifndef DOWNLOAD_GUI
int main() {
    int argc;
    wchar_t** args = CommandLineToArgvW(GetCommandLineW(),&argc);
    try {
        check(args && argc==3,"Usage: download.exe URL OUTPUT");
        run(args[1],args[2]);
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
#endif




