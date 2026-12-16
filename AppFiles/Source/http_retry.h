#pragma once
#include <windows.h>
#include <wininet.h>
#include <string>
#include <algorithm>
namespace engine {
inline long long httpTime(HINTERNET request,DWORD headerId){
    SYSTEMTIME value{};FILETIME file{};DWORD bytes=sizeof(value);
    if(!HttpQueryInfoW(request,headerId|HTTP_QUERY_FLAG_SYSTEMTIME,&value,&bytes,nullptr) ||
       !SystemTimeToFileTime(&value,&file))return 0;
    return ((static_cast<long long>(file.dwHighDateTime)<<32)+file.dwLowDateTime)/10000000;
}
inline unsigned retrySeconds(HINTERNET request){
    wchar_t buf[100]={};DWORD len=sizeof(buf);
    if(!HttpQueryInfoW(request,HTTP_QUERY_RETRY_AFTER,buf,&len,nullptr))return 0;
    std::wstring text(buf,len/sizeof(wchar_t));
    if(!text.empty() && text.find_first_not_of(L"0123456789")==std::wstring::npos)
        return text.size()>6?121:std::max(1,_wtoi(text.c_str()));
    auto until=httpTime(request,HTTP_QUERY_RETRY_AFTER),now=httpTime(request,HTTP_QUERY_DATE);
    return now && until>now?unsigned(std::min<long long>(121,until-now)):0;
}
}
