#include "gpu_upload.h"

#include <algorithm>
#include <cstring>

namespace sf = sameframe;

namespace {

constexpr uint64_t kChunkBytes = 4u << 20;

}

bool copyForFrame(sf::CommandList& cmd, const void* data, uint64_t size, uint32_t* offset) {
    const sf::TransientAlloc memory = cmd.allocTransient(size);
    if (memory.cpu) std::memcpy(memory.cpu, data, size);
    *offset = static_cast<uint32_t>(memory.offset);
    return memory.cpu != nullptr;
}

sf::Result GpuUpload::start() {
    if (cmd_) return sf::Result::Ok;
    const sf::Result result = device_.beginFrame();
    if (result != sf::Result::Ok) return result;
    cmd_ = device_.beginCommands("upload");
    if (cmd_) return sf::Result::Ok;
    device_.endFrame();
    return sf::Result::OutOfMemory;
}

sf::Result GpuUpload::finish() {
    if (!cmd_) return sf::Result::Ok;
    sf::CommandList* const lists[] = {cmd_};
    cmd_ = nullptr;
    const sf::Result result = device_.submit(lists);
    device_.endFrame();
    return result;
}

sf::Result GpuUpload::allocate(uint64_t size, sf::TransientAlloc* out) {
    sf::Result result = start();
    if (result != sf::Result::Ok) return result;
    *out = cmd_->allocTransient(size, sf::kTextureOffsetAlignment);
    if (out->cpu) return sf::Result::Ok;
    result = finish();
    if (result == sf::Result::Ok) result = start();
    if (result != sf::Result::Ok) return result;
    *out = cmd_->allocTransient(size, sf::kTextureOffsetAlignment);
    return out->cpu ? sf::Result::Ok : sf::Result::OutOfMemory;
}

sf::Result GpuUpload::buffer(sf::BufferHandle target, const void* data, uint64_t size,
                             sf::Access after) {
    sf::Result result = start();
    if (result != sf::Result::Ok) return result;
    sf::BufferBarrier barrier[1];
    barrier[0].buffer = target;
    barrier[0].after = sf::Access::CopyWrite;
    cmd_->barrier(barrier, {});
    for (uint64_t offset = 0; offset < size; offset += kChunkBytes) {
        const uint64_t bytes = std::min(kChunkBytes, size - offset);
        sf::TransientAlloc memory;
        result = allocate(bytes, &memory);
        if (result != sf::Result::Ok) return result;
        std::memcpy(memory.cpu, static_cast<const char*>(data) + offset, bytes);
        cmd_->copyBuffer(target, offset, memory.buffer, memory.offset, bytes);
    }
    barrier[0].before = sf::Access::CopyWrite;
    barrier[0].after = after;
    cmd_->barrier(barrier, {});
    return sf::Result::Ok;
}

void GpuUpload::barrier(sf::TextureHandle texture, uint32_t layer, sf::Access before,
                        sf::Access after) {
    sf::TextureBarrier barrier[1];
    barrier[0].texture = texture;
    barrier[0].before = before;
    barrier[0].after = after;
    barrier[0].baseLayer = layer;
    barrier[0].layerCount = 1;
    cmd_->barrier({}, barrier);
}

sf::Result GpuUpload::texture(sf::TextureHandle target, const uint8_t* pixels, uint32_t width,
                              uint32_t height, uint32_t mipCount, uint32_t layer,
                              uint32_t texelBytes, sf::Access after) {
    sf::Result result = start();
    if (result != sf::Result::Ok) return result;
    barrier(target, layer, sf::Access::None, sf::Access::CopyWrite);
    for (uint32_t mip = 0; mip < mipCount; ++mip) {
        const uint32_t rowBytes = width * texelBytes;
        const uint32_t pitch = (rowBytes + sf::kTextureRowAlignment - 1) /
                               sf::kTextureRowAlignment * sf::kTextureRowAlignment;
        const uint32_t rowsPerChunk =
            std::max(static_cast<uint32_t>(kChunkBytes / pitch), uint32_t{1});
        for (uint32_t y = 0; y < height; y += rowsPerChunk) {
            const uint32_t rows = std::min(rowsPerChunk, height - y);
            sf::TransientAlloc memory;
            result = allocate(uint64_t{pitch} * rows, &memory);
            if (result != sf::Result::Ok) return result;
            for (uint32_t row = 0; row < rows; ++row) {
                std::memcpy(static_cast<uint8_t*>(memory.cpu) + size_t{row} * pitch,
                            pixels + (size_t{y} + row) * rowBytes, rowBytes);
            }
            sf::BufferTextureCopy copy;
            copy.buffer = memory.buffer;
            copy.bufferOffset = memory.offset;
            copy.bytesPerRow = pitch;
            copy.rowsPerImage = rows;
            copy.texture = target;
            copy.mip = mip;
            copy.origin.y = y;
            copy.origin.zOrLayer = layer;
            copy.size = {width, rows, 1};
            cmd_->copyBufferToTexture(copy);
        }
        pixels += size_t{rowBytes} * height;
        width = std::max(width / 2, 1u);
        height = std::max(height / 2, 1u);
    }
    barrier(target, layer, sf::Access::CopyWrite, after);
    return sf::Result::Ok;
}
