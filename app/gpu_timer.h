#pragma once

#include "sameframe/rhi.h"

// eases an average towards the latest value, so it's readable
double smoothed(double average, double latest);

// times one pass a frame, results arrive a few frames late
class GpuTimer {
public:
    sameframe::Result init(sameframe::Device& device);
    void shutdown(sameframe::Device& device);

    // put this in the pass, then call read() after submitting it
    sameframe::PassTimestamps next() const;
    void read(sameframe::Device& device);

    // smoothed, 0 until there's a result
    double milliseconds() const { return milliseconds_; }

private:
    static void onRead(sameframe::Result result, const void* data, uint64_t size, void* user);

    sameframe::TimestampHeapHandle heap_;
    uint32_t slot_ = 0;
    double milliseconds_ = 0.0;
};
