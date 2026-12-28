#pragma once

#include <mutex>
#include <string>

// the errors a device logs, which can come from several threads at once
class ErrorLog {
public:
    void add(const char* message) {
        const std::lock_guard<std::mutex> lock(mutex_);
        last_ = message;
        any_ = true;
    }
    // only while nothing else is using the device
    std::string& last() { return last_; }
    bool any() const { return any_; }

private:
    std::mutex mutex_;
    std::string last_;
    bool any_ = false;
};
