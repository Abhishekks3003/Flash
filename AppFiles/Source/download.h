#pragma once
#include <functional>
#include <string>

using ProgressCallback = std::function<bool(long long received, long long total)>;
using ConnectionCallback = std::function<void(int id, long long bytes, const wchar_t* status, long long assigned)>;
enum class DownloadResult { complete, paused };
using PaceCallback = std::function<void(unsigned long)>;
DownloadResult run(std::wstring url, std::wstring dest, ProgressCallback progress = nullptr, ConnectionCallback connection = nullptr, PaceCallback pace = nullptr);


