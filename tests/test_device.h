#pragma once

#include <cstdio>
#include <string>

#include "sameframe/rhi.h"
#include "test_adapter.h"

struct CreatedDevice {
    sameframe::Result result = sameframe::Result::NotReady;
    sameframe::Device* device = nullptr;
};

inline CreatedDevice createDeviceNow(const sameframe::DeviceDesc& desc) {
    CreatedDevice created;
    const auto onDevice = [](sameframe::Result result, sameframe::Device* device, void* user) {
        *static_cast<CreatedDevice*>(user) = {result, device};
    };
    sameframe::createDevice(desc, onDevice, &created);
    return created;
}

inline CreatedDevice createTestDevice(sameframe::Backend backend, sameframe::LogFn log,
                                      void* logUser) {
    sameframe::DeviceDesc desc;
    desc.backend = backend;
    desc.adapterName = testAdapter();
    desc.log = log;
    desc.logUser = logUser;
    return createDeviceNow(desc);
}

// user is an int
inline void countErrors(sameframe::LogLevel level, const char* message, void* user) {
    std::fprintf(stderr, "%s\n", message);
    if (level == sameframe::LogLevel::Error) ++*static_cast<int*>(user);
}

// user is a std::string
inline void keepFirstError(sameframe::LogLevel level, const char* message, void* user) {
    auto* first = static_cast<std::string*>(user);
    if (level == sameframe::LogLevel::Error && first->empty()) *first = message;
}

struct TestLog {
    int errors = 0;
    bool expected = false;
};

// user is a TestLog
inline void logErrors(sameframe::LogLevel level, const char* message, void* user) {
    auto* log = static_cast<TestLog*>(user);
    if (level == sameframe::LogLevel::Error) ++log->errors;
    std::fprintf(stderr, "%s%s\n", log->expected ? "expected: " : "", message);
}

// true if the call fails and says why
template <typename Fn>
bool reportsError(TestLog& log, Fn fails) {
    const int before = log.errors;
    log.expected = true;
    const bool failed = fails();
    log.expected = false;
    const bool reported = failed && log.errors > before;
    log.errors = before;
    return reported;
}
