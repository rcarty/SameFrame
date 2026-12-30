#pragma once

#include <cstdint>
#include <vector>

#include "sameframe/rhi.h"

// brings a few numbers back from the GPU each frame, without waiting for them
class Readbacks {
public:
    using OnRead = void (*)(const uint32_t* numbers, uint32_t tag, void* user);

    sameframe::Result init(sameframe::Device& device, const char* name, uint64_t size,
                           OnRead onRead, void* user);
    // wait for the GPU first
    void shutdown();

    // somewhere to copy this frame's numbers, or null if the GPU is too far behind
    // the tag comes back with them
    sameframe::BufferHandle next(uint32_t tag = 0);
    // call this once the last frame's copy has been submitted
    void read();

private:
    struct Slot {
        enum class State : uint8_t { Free, Copied, Reading };
        Readbacks* owner = nullptr;
        sameframe::BufferHandle buffer;
        State state = State::Free;
        uint32_t tag = 0;
    };

    static void onSlotRead(sameframe::Result result, const void* data, uint64_t size, void* user);

    sameframe::Device* device_ = nullptr;
    uint64_t size_ = 0;
    OnRead onRead_ = nullptr;
    void* user_ = nullptr;
    std::vector<Slot> slots_;
};
