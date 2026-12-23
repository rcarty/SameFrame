#pragma once

#include <cstdint>

#include "image/image.h"
#include "sameframe/rhi.h"

// a texture to draw a demo to, which can be copied back to the CPU
class OffscreenTarget {
public:
    // does nothing if it's already like that
    sameframe::Result resize(sameframe::Device& device, sameframe::Format format, uint32_t width,
                             uint32_t height);
    void shutdown(sameframe::Device& device);

    // call after drawing, and it goes from Access::ColorTarget to Access::CopyRead
    void copy(sameframe::CommandList& cmd);
    // call after submitting the copy
    sameframe::Result read(sameframe::Device& device);

    sameframe::TextureHandle texture() const { return texture_; }
    sameframe::TextureViewHandle view() const { return view_; }
    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    // still on its way from the GPU
    bool isReading() const { return reading_; }
    // null until a read has finished
    const sameframe::Image* image() const { return image_.rgba.empty() ? nullptr : &image_; }

private:
    static void onRead(sameframe::Result result, const void* data, uint64_t size, void* user);
    uint32_t bytesPerRow() const;

    sameframe::TextureHandle texture_;
    sameframe::TextureViewHandle view_;
    sameframe::BufferHandle buffer_;
    sameframe::Format format_ = sameframe::Format::Unknown;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    sameframe::Image image_;
    bool reading_ = false;
};
