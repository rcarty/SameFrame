#include "compare/numbers.h"

#include <cmath>
#include <cstring>

namespace sameframe {

namespace {

// counts floats in order, with both zeros at 0
int64_t position(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const int64_t size = bits & 0x7fffffffu;
    return (bits >> 31) != 0 ? -size : size;
}

}

uint32_t ulpDistance(float a, float b) {
    if (std::isnan(a) && std::isnan(b)) return 0;
    if (std::isnan(a) || std::isnan(b)) return kNeverClose;
    if (std::isinf(a) || std::isinf(b)) return a == b ? 0 : kNeverClose;
    const int64_t distance = position(a) - position(b);
    return static_cast<uint32_t>(distance < 0 ? -distance : distance);
}

bool matches(float a, float b, const Tolerance& tolerance) {
    const uint32_t distance = ulpDistance(a, b);
    if (distance == kNeverClose) return false;
    return distance <= tolerance.ulps || std::fabs(a - b) <= tolerance.absolute;
}

}
