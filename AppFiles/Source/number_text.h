#pragma once
#include <string>
#include <sstream>

inline std::wstring decimal(long long value){
    std::wostringstream stream;
    stream << value;
    return stream.str();
}
