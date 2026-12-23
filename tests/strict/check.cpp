#include "strict/check.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace sf = sameframe;

namespace {

std::string place(const char* label, size_t index) {
    return std::string(label) + " [" + std::to_string(index) + "]";
}

std::string text(const char* format, double value) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), format, value);
    return buffer;
}

float shareOf(float got, float expected, const sf::Tolerance& tolerance) {
    if (!sf::matches(got, expected, tolerance)) return 1.0f;
    float share = 1.0f;
    const uint32_t ulps = sf::ulpDistance(got, expected);
    if (ulps == 0) return 0.0f;
    if (tolerance.ulps != 0) {
        share = static_cast<float>(ulps) / static_cast<float>(tolerance.ulps);
    }
    if (tolerance.absolute > 0.0f) {
        share = std::min(share, std::fabs(got - expected) / tolerance.absolute);
    }
    return std::min(share, 1.0f);
}

}

void Check::fail(const std::string& what) {
    if (failures_ == 0) firstFailure_ = what;
    ++failures_;
}

void Check::exact(const char* label, size_t index, uint32_t got, uint32_t expected) {
    ++checks_;
    if (got == expected) return;
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), " is 0x%08x, expected 0x%08x", got, expected);
    fail(place(label, index) + buffer);
}

void Check::exact(const char* label, size_t index, float got, float expected) {
    close(label, index, got, expected, {});
}

void Check::close(const char* label, size_t index, float got, float expected,
                  const sf::Tolerance& tolerance) {
    ++checks_;
    worstShare_ = std::max(worstShare_, shareOf(got, expected, tolerance));
    if (sf::matches(got, expected, tolerance)) return;
    fail(place(label, index) + " is " + text("%.9g", got) + ", expected " + text("%.9g", expected));
}

void Check::that(const char* label, size_t index, bool ok) {
    ++checks_;
    if (!ok) fail(place(label, index));
}

void Check::note(const std::string& what) {
    if (!notes_.empty()) notes_ += ", ";
    notes_ += what;
}

void Check::skip(const char* reason) {
    skipped_ = true;
    notes_ = reason;
}

std::string Check::summary() const {
    if (skipped_) return "skipped, " + notes_;
    if (failures_ != 0) {
        return "FAILED " + std::to_string(failures_) + " of " + std::to_string(checks_);
    }
    if (!notes_.empty()) return notes_;
    if (worstShare_ == 0.0f) return "exact";
    return "uses " + text("%.0f", std::ceil(worstShare_ * 100.0f)) + "% of its limit";
}
