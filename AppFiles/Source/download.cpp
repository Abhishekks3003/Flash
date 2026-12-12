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
// Blocks are committed in order, so the existing partial file always remains a
// valid resumable prefix, including if the process exits unexpectedly.
namespace {
constexpr int maxLanes=8;
int laneCount(long long remaining){return remaining>=16LL*1024*1024?maxLanes:4;}

struct Range {
    HINTERNET session=nullptr;
    const wstring *url=nullptr,*tag=nullptr;
    long long start=0,total=0;
    std::vector<char> buffer;
    std::atomic<DWORD> received{0};
    std::atomic<int> stage{0}; // connecting, receiving, complete, failed
    std::atomic<bool>* stop=nullptr;
    const PaceCallback* pace=nullptr;
};
unsigned __stdcall fetchRange(void* arg){
    auto& r=*static_cast<Range*>(arg);
    try {
        long long end=r.start+r.buffer.size()-1;
        wstring bounds=decimal(r.start)+L"-"+decimal(end);
        wstring headers=L"Accept-Encoding: identity\r\nRange: bytes="+bounds+L"\r\nIf-Range: "+*r.tag+L"\r\n";
        Internet request{InternetOpenUrlW(r.session,r.url->c_str(),headers.c_str(),headers.size(),
            INTERNET_FLAG_RELOAD|INTERNET_FLAG_NO_CACHE_WRITE|INTERNET_FLAG_NO_UI|INTERNET_FLAG_NO_COOKIES,0)};
        DWORD code=0,size=sizeof(code);
        check(request.h && HttpQueryInfoW(request.h,HTTP_QUERY_STATUS_CODE|HTTP_QUERY_FLAG_NUMBER,&code,&size,nullptr)
            && code==206 && header(request.h,L"ETag")==*r.tag &&
            header(request.h,L"Content-Range")==L"bytes "+bounds+L"/"+decimal(r.total),"Range unavailable.");
        r.stage=1;
        DWORD pos=0;
        while(!*r.stop && pos<r.buffer.size()){
            DWORD got=0;
            check(InternetReadFile(request.h,r.buffer.data()+pos,std::min<DWORD>(65536,r.buffer.size()-pos),&got)&&got,"Range interrupted.");
            pos+=got;r.received=pos;
            if(*r.pace)(*r.pace)(got);
        }
        r.stage=pos==r.buffer.size()?2:3;
    } catch(...){r.stage=3;}
    return 0;
}
enum class WaveResult { complete, paused, fallback };
WaveResult parallelDownload(const wstring& url,const wstring& tag,HANDLE output,long long& offset,
                            long long total,ProgressCallback progress,ConnectionCallback connection,const PaceCallback& pace){
    const long long remaining=total-offset;
    const int lanes=laneCount(remaining);
    long long assigned[maxLanes]={},done[maxLanes]={};
    const long long blockSize=std::max(128LL*1024,std::min(2LL*1024*1024,remaining/(lanes*4)));
    const auto cycle=blockSize*lanes;
    Internet sessions[maxLanes]={};
    Range ranges[maxLanes];
    HANDLE threads[maxLanes]={};
    std::atomic<bool> stop{false};
    // Reserve before starting any worker so all buffers stay valid until joined.
    for(int i=0;i<lanes;++i){
        assigned[i]=remaining/cycle*blockSize+std::max(0LL,std::min(blockSize,remaining%cycle-i*blockSize));
        sessions[i].h=InternetOpenW(L"DownloadManager/1",INTERNET_OPEN_TYPE_PRECONFIG,nullptr,nullptr,0);
        if(!sessions[i].h)return WaveResult::fallback;
        auto& r=ranges[i];
        r.session=sessions[i].h;r.url=&url;r.tag=&tag;r.total=total;r.stop=&stop;r.pace=&pace;
        r.buffer.reserve(blockSize);
    }
    long long next=offset;
    bool paused=false,failed=false;
    auto launch=[&](int i){
        auto& r=ranges[i];
        r.start=next;r.stage=0;r.received=0;
        r.buffer.resize(std::min(blockSize,total-next));
        next+=r.buffer.size();
        threads[i]=(HANDLE)_beginthreadex(nullptr,0,fetchRange,&r,0,nullptr);
        if(!threads[i]){r.stage=3;failed=true;stop=true;}
    };
    auto join=[&](int i){
        if(!threads[i])return;
        WaitForSingleObject(threads[i],INFINITE);
        CloseHandle(threads[i]);threads[i]=nullptr;
    };
    auto commit=[&](int i){
        auto& r=ranges[i];
        DWORD n=r.received,written=0;
        if(r.start!=offset || !n)return false;
        check(WriteFile(output,r.buffer.data(),n,&written,nullptr)&&written==n,"Disk write failed.");
        offset+=n;done[i]+=n;
        return n==r.buffer.size();
    };
    DWORD lastFlush=GetTickCount(),lastReport=lastFlush-100;
    int head=0;
    try{
        for(int i=0;i<lanes && next<total && !failed;++i)launch(i);
        // Refill each slot as soon as its ordered block is written. Other
        // in-flight requests keep running during the disk write and flush.
        while(offset<total && !stop){
            DWORD now=GetTickCount();
            if(now-lastReport>=75){
                long long current=offset;
                for(int i=0;i<lanes;++i){
                    if(!threads[i])continue;
                    int stage=ranges[i].stage;
                    DWORD n=ranges[i].received;current+=n;
                    if(connection)connection(i+1,done[i]+n,stage==0?L"Connecting":stage==1?L"Receiving":stage==2?L"Closed":L"Stopped",assigned[i]);
                    if(stage==3){failed=true;stop=true;}
                }
                if(progress && !progress(current,total)){paused=true;stop=true;}
                lastReport=now;
                if(stop)break;
            }
            if(WaitForSingleObject(threads[head],75)==WAIT_TIMEOUT)continue;
            if(ranges[head].stage!=2){failed=true;stop=true;break;}
            join(head);
            if(!commit(head)){failed=true;stop=true;break;}
            if(next<total)launch(head);
            head=(head+1)%lanes;
            if(GetTickCount()-lastFlush>=5000){
                check(FlushFileBuffers(output),"Cannot save partial download.");
                lastFlush=GetTickCount();
            }
        }
    }catch(...){
        stop=true;
        for(int i=0;i<lanes;++i)join(i);
        throw;
    }
    for(int i=0;i<lanes;++i)join(i);
    // Only a contiguous prefix is resumable. Discard blocks beyond a gap.
    for(int k=0;k<lanes && offset<total;++k){
        if(!commit((head+k)%lanes))break;
    }
    if(connection)for(int i=0;i<lanes;++i)
        connection(i+1,done[i],done[i]==assigned[i]?L"Closed":paused?L"Paused":L"Stopped",assigned[i]);
    if(paused){check(FlushFileBuffers(output),"Cannot save partial download.");return WaveResult::paused;}
    if(failed && offset<total)return WaveResult::fallback;
    return WaveResult::complete;
}
}
DownloadResult run(wstring url, wstring dest, ProgressCallback progress, ConnectionCallback connection, PaceCallback pace) {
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
    wstring headers = L"Accept-Encoding: identity\r\n";
    if (resume) headers += L"Range: bytes="+decimal(offset)+L"-\r\nIf-Range: "+tag+L"\r\n";
    Internet req{InternetOpenUrlW(session.h,url.c_str(),headers.c_str(),headers.size(),
        INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_UI |
        INTERNET_FLAG_NO_COOKIES,0)};
    check(req.h, "Connection failed. Try again to resume.");
    DWORD status=0, size=sizeof(status);
    check(HttpQueryInfoW(req.h, HTTP_QUERY_STATUS_CODE | HTTP_QUERY_FLAG_NUMBER,&status,&size,nullptr), "Missing HTTP status.");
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
    if(status!=416 && total-offset>=2*1024*1024 && strong(newTag) &&
       _wcsicmp(header(req.h,L"Accept-Ranges").c_str(),L"none")!=0){
        // Commit available data before paying the cost of new range requests.
        char prefixBuffer[8192];DWORD got=0,written=0;
        check(InternetReadFile(req.h,prefixBuffer,sizeof(prefixBuffer),&got)&&got,"Initial response interrupted.");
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
            check(req.h && HttpQueryInfoW(req.h,HTTP_QUERY_STATUS_CODE|HTTP_QUERY_FLAG_NUMBER,&status,&size,nullptr)
                && header(req.h,L"ETag")==newTag,"Source changed or connection interrupted. Retry to continue.");
            check(status==200 || (status==206 && header(req.h,L"Content-Range")==L"bytes "+decimal(offset)+L"-"+decimal(total-1)+L"/"+decimal(total)),
                "Fallback response does not match the file.");
            char discard[65536];
            for(long long skip=status==200?offset:0;skip>0;){
                DWORD got=0;
                check(InternetReadFile(req.h,discard,std::min<long long>(sizeof(discard),skip),&got)&&got,"Fallback interrupted. Resume to continue.");
                skip-=got;
            }
        }
    }
    char buffer[65536];
    const long long startOffset=offset;
    DWORD lastConnectionUpdate=GetTickCount();
    DWORD lastFlush=lastConnectionUpdate;
    if(connection && status!=416)connection(connectionId,0,L"Receiving",total-offset);
    while (status != 416) {
        if (progress && !progress(offset, total)) {
            check(FlushFileBuffers(data.h), "Cannot save partial download.");
            if(connection)connection(connectionId,offset-startOffset,L"Paused",total-startOffset);
            return DownloadResult::paused;
        }
        DWORD got=0, written=0;
        check(InternetReadFile(req.h,buffer,sizeof(buffer),&got),"Transfer interrupted. Try again to resume.");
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
            connection(connectionId,offset-startOffset,L"Receiving",total-startOffset);
            lastConnectionUpdate=now;
        }
    }
    if(connection && status!=416)connection(connectionId,offset-startOffset,L"Closed",total-startOffset);
    check(total < 0 || total == offset,"Incomplete download. Try again to resume.");
    check(FlushFileBuffers(data.h),"Cannot flush output.");
    if(progress && !progress(offset,total))return DownloadResult::paused;
    data.close();
    check(MoveFileW(part.c_str(),dest.c_str()),"Cannot finalize output.");
    state.close();
    DeleteFileW(meta.c_str());
    std::cout << "Downloaded " << offset << " bytes.\n";
    return DownloadResult::complete;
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




