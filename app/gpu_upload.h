#pragma once

#include <cstdint>

#include "sameframe/rhi.h"

// copies data for this frame's shaders, and false means the frame's memory ran out
bool copyForFrame(sameframe::CommandList& cmd, const void* data, uint64_t size, uint32_t* offset);

// fills buffers and textures of any size, over as many frames as it takes
// use it outside beginFrame() and endFrame(), and stop at the first failure
class GpuUpload {
public:
    explicit GpuUpload(sameframe::Device& device) : device_(device) {}
    ~GpuUpload() { finish(); }
    GpuUpload(const GpuUpload&) = delete;
    GpuUpload& operator=(const GpuUpload&) = delete;

    // makes a buffer and fills it, with items that are a multiple of 4 bytes
    template <typename Items>
    sameframe::Result create(const char* name, const Items& items, sameframe::BufferUsage usage,
                             sameframe::Access after, sameframe::BufferHandle* out) {
        sameframe::BufferDesc desc;
        desc.name = name;
        desc.size = items.size() * sizeof(items[0]);
        desc.usage = usage | sameframe::BufferUsage::CopyDst;
        const sameframe::Result result = device_.createBuffer(desc, out);
        return result == sameframe::Result::Ok ? buffer(*out, items.data(), desc.size, after)
                                               : result;
    }
    // size is a multiple of 4
    sameframe::Result buffer(sameframe::BufferHandle target, const void* data, uint64_t size,
                             sameframe::Access after);
    // tightly packed, one mip after another, for one layer of an array
    sameframe::Result texture(sameframe::TextureHandle target, const uint8_t* pixels,
                              uint32_t width, uint32_t height, uint32_t mipCount,
                              uint32_t layer = 0, uint32_t texelBytes = 4,
                              sameframe::Access after = sameframe::Access::GraphicsRead);
    sameframe::Result finish();

private:
    sameframe::Result start();
    // moves on to a new frame when this one's memory is full
    sameframe::Result allocate(uint64_t size, sameframe::TransientAlloc* out);
    void barrier(sameframe::TextureHandle texture, uint32_t layer, sameframe::Access before,
                 sameframe::Access after);

    sameframe::Device& device_;
    sameframe::CommandList* cmd_ = nullptr;
};
