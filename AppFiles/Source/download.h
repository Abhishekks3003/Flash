#pragma once
#include <functional>
#include <string>
#include <stdexcept>

using ProgressCallback = std::function<bool(long long received, long long total)>;
// Each lane handles multiple disjoint blocks. Its cumulative byte count
// belongs in the table, while only the current block belongs on the map.
struct DownloadSpan {
    long long committed=-1, start=-1, received=0;
};
using ConnectionCallback = std::function<void(int id, long long bytes, const wchar_t* status,
                                              long long assigned, DownloadSpan span)>;
enum class DownloadResult { complete, paused };
using PaceCallback = std::function<void(unsigned long)>;
struct SourceUnavailable : std::runtime_error {
    using std::runtime_error::runtime_error;
};
long long savedDirectBytes(const std::wstring& path,long long contiguous);
struct TransientTransfer : std::runtime_error {
    unsigned retryAfter=0;
    TransientTransfer(const char* s,unsigned delay):std::runtime_error(s),retryAfter(delay){}
    using std::runtime_error::runtime_error;
};
bool sameAsset(const std::wstring& saved,const std::wstring& candidate);
std::wstring refreshFileLink(const std::wstring& page,const std::wstring& saved,
                             const std::function<bool()>& stopped);
DownloadResult run(std::wstring url, std::wstring dest, ProgressCallback progress = nullptr,
                   ConnectionCallback connection = nullptr, PaceCallback pace = nullptr,
                   bool redownload=false, const std::wstring& redirect=L"",
                   std::function<void(int)> resumeCapability=nullptr);


