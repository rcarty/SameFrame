#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "sameframe/rhi.h"

namespace sameframe {

struct BufferUse {
    Access access = Access::None;
    uint64_t begin = 0;
    uint64_t end = 0;
    uint64_t scope = 0;  // uses in one dispatch, copy or render pass share a scope
    const char* call = "";
    std::string pipeline;
};

// a use, or a barrier on the whole buffer
struct BufferEvent {
    BufferHandle buffer;
    std::string name;
    bool isBarrier = false;
    Access before = Access::None;
    Access after = Access::None;
    BufferUse use;
};

// follows buffers across lists in the order they're submitted
class AccessTracker {
public:
    // each error is only reported once
    void apply(const std::vector<BufferEvent>& events, std::vector<std::string>* errors);
    // the GPU has finished everything, so nothing is left to wait for
    void reset() { buffers_.clear(); }

private:
    struct PastUse {
        BufferUse use;
        bool hadBarrier = false;
        Access visibleTo = Access::None;
    };

    struct Buffer {
        uint32_t generation = 0;
        std::vector<PastUse> uses;
    };

    static void applyBarrier(const BufferEvent& event, Buffer& buffer);
    void applyUse(const BufferEvent& event, Buffer& buffer, std::vector<std::string>* errors);

    std::unordered_map<uint32_t, Buffer> buffers_;
    std::unordered_set<std::string> reported_;
};

}
