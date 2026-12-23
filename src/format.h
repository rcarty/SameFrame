#pragma once

#include <cstdarg>
#include <cstdio>
#include <string>

namespace sameframe {

// as long as it needs to be, as shader errors often end with the part that matters
inline std::string formatMessage(const char* format, va_list args) {
    va_list again;
    va_copy(again, args);
    const int length = std::vsnprintf(nullptr, 0, format, again);
    va_end(again);
    if (length <= 0) return {};
    std::string out(static_cast<size_t>(length), '\0');
    std::vsnprintf(&out[0], out.size() + 1, format, args);
    return out;
}

}
