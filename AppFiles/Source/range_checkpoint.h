#pragma once
#include <map>
#include <cstring>
// The .part file is always a valid prefix. Optional validated suffixes live
// after the URL and validator in .part.state. A torn suffix is disposable.
namespace {
using PendingBlocks=std::map<long long,std::vector<char>>;
constexpr long long maxPending=128LL<<20;
struct RangeIndex {
    long long prefix,total,bytes;
    DWORD magic,count,checksum,reserved;
};
bool seekFile(HANDLE file,long long offset){
    LARGE_INTEGER n;n.QuadPart=offset;
    return SetFilePointerEx(file,n,nullptr,FILE_BEGIN)!=FALSE;
}
bool readExact(HANDLE f,void* p,DWORD n){
    DWORD got=0;return ReadFile(f,p,n,&got,nullptr) && got==n;
}
void writeExact(HANDLE f,const void* p,DWORD n){
    DWORD done=0;check(WriteFile(f,p,n,&done,nullptr) && done==n,"Cannot write download data or checkpoint.");
}
DWORD checksum(DWORD sum,const void* memory,size_t size){
    auto p=static_cast<const unsigned char*>(memory);
    for(size_t i=0;i<size;++i)sum=(sum^p[i])*16777619u;
    return sum;
}
struct RangeCheckpoint {
    HANDLE state;
    DWORD base=0;
    RangeIndex index{};
    explicit RangeCheckpoint(HANDLE f):state(f){}
    wstring read(long long prefix){
        LARGE_INTEGER length{};
        check(GetFileSizeEx(state,&length) && length.QuadPart>=0,"Cannot measure download state.");
        DWORD count=DWORD(std::min<long long>(length.QuadPart,131072));
        std::vector<wchar_t> buf(count/2+1);
        check(readExact(state,buf.data(),count),"Cannot read download state.");
        wstring record(buf.data());
        base=DWORD(record.size()*sizeof(wchar_t));
        if(length.QuadPart==base)return record;
        check(base<count && buf[base/2]==0,"Invalid download state.");
        RangeIndex h{};
        if(seekFile(state,base+2) && readExact(state,&h,sizeof(h)) && h.magic==0x314b4c42 &&
           h.prefix==prefix && h.total>prefix && h.bytes>0 && h.bytes<=maxPending && h.bytes<h.total-prefix &&
           h.count>0 && h.count<=4096 && length.QuadPart==base+2+static_cast<long long>(sizeof(h))+12LL*h.count+h.bytes)
            index=h;
        return record;
    }
    void restore(PendingBlocks& blocks,long long total){
        if(!index.count || total!=index.total || !seekFile(state,base+2+sizeof(index)))return;
        PendingBlocks temp;
        DWORD hash=2166136261u;
        long long last=index.prefix,remaining=index.bytes;
        for(DWORD i=0;i<index.count;++i){
            long long at;DWORD n;
            if(!readExact(state,&at,8) || !readExact(state,&n,4) ||
               at<last || at<=index.prefix || !n || n>remaining || at>total-n)return;
            auto& data=temp[at];data.resize(n);
            if(!readExact(state,data.data(),n))return;
            hash=checksum(checksum(checksum(hash,&at,8),&n,4),data.data(),n);
            last=at+n;remaining-=n;
        }
        if(!remaining && hash==index.checksum)blocks.swap(temp);
    }
    void save(HANDLE output,long long prefix,long long total,const PendingBlocks& blocks){
        check(FlushFileBuffers(output),"Cannot flush partial download.");
        check(seekFile(state,base) && SetEndOfFile(state),"Cannot reset download checkpoint.");
        if(blocks.empty())return;
        RangeIndex h{prefix,total,0,0x314b4c42,0,2166136261u,0};
        // Bound the cache even across repeated pauses. Never record a hole
        // as received, even if a crash interrupts this write.
        wchar_t zero=0;writeExact(state,&zero,2);
        RangeIndex invalid{};writeExact(state,&invalid,sizeof(invalid));
        for(auto& entry:blocks){
            DWORD n=DWORD(entry.second.size());
            if(h.bytes+n>maxPending || h.count>=4096)break;
            writeExact(state,&entry.first,8);writeExact(state,&n,4);writeExact(state,entry.second.data(),n);
            h.checksum=checksum(checksum(checksum(h.checksum,&entry.first,8),&n,4),entry.second.data(),n);
            ++h.count;h.bytes+=n;
        }
        check(seekFile(state,base+2),"Cannot update download checkpoint.");
        writeExact(state,&h,sizeof(h));
        check(FlushFileBuffers(state),"Cannot flush download checkpoint.");
    }
};
}
long long savedDirectBytes(const wstring& path,long long contiguous){
    File f{CreateFileW((path+L".part.state").c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr)};
    if(f.h==INVALID_HANDLE_VALUE)return contiguous;
    try{
        RangeCheckpoint checkpoint(f.h);
        checkpoint.read(contiguous);
        return contiguous+checkpoint.index.bytes;
    }catch(const std::exception&){return contiguous;}
}
