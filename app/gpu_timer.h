#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "sameframe/rhi.h"

// eases an average towards the latest value, so it's readable
double smoothed(double average, double latest);

struct PassTime {
    std::string name;
    double milliseconds = 0.0;
};

// times each pass in a frame, results arrive a few frames late
class GpuTimer {
public:
    sameframe::Result init(sameframe::Device& device);
    void shutdown(sameframe::Device& device);

    // give this to a pass, it's empty when timing isn't possible
    sameframe::PassTimestamps pass(const char* name);
    // call once a frame, after submitting the passes
    void read(sameframe::Device& device);

    const std::vector<PassTime>& passes() const { return passes_; }
    double total() const;

private:
    struct Slot {
        GpuTimer* timer = nullptr;
        uint32_t first = 0;
        std::vector<std::string> names;
    };

    static void onRead(sameframe::Result result, const void* data, uint64_t size, void* user);
    double previous(const std::string& name) const;

    sameframe::TimestampHeapHandle heap_;
    std::array<Slot, 4> slots_;
    size_t slot_ = 0;
    std::vector<PassTime> passes_;
};
