#pragma once

#include "sameframe/rhi.h"

struct GpuTexture {
    sameframe::TextureHandle texture;
    sameframe::TextureViewHandle view;  // of the whole texture
};

sameframe::Result createTexture(sameframe::Device& device, const sameframe::TextureDesc& desc,
                                GpuTexture* out);
sameframe::Result createDepth(sameframe::Device& device, const char* name, uint32_t width,
                              uint32_t height, GpuTexture* out,
                              sameframe::TextureUsage extraUsage = sameframe::TextureUsage::None);
void destroy(sameframe::Device& device, GpuTexture& texture);
