#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "compare/numbers.h"

// what one test found on one backend
class Check {
public:
    // label says which answer it is, and index says which input
    void exact(const char* label, size_t index, uint32_t got, uint32_t expected);
    void exact(const char* label, size_t index, float got, float expected);
    void close(const char* label, size_t index, float got, float expected,
               const sameframe::Tolerance& tolerance);
    void that(const char* label, size_t index, bool ok);
    // for answers that the APIs leave open, shown in the table
    void note(const std::string& text);
    void skip(const char* reason);

    bool passed() const { return failures_ == 0; }
    bool skipped() const { return skipped_; }
    uint32_t failures() const { return failures_; }
    const std::string& firstFailure() const { return firstFailure_; }
    std::string summary() const;

private:
    void fail(const std::string& what);

    uint32_t failures_ = 0;
    uint32_t checks_ = 0;
    float worstShare_ = 0.0f;  // of what the tolerance allows
    bool skipped_ = false;
    std::string firstFailure_;
    std::string notes_;
};
