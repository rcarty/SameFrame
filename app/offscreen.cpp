#include "offscreen.h"

#include <cstddef>
#include <utility>

namespace sf = sameframe;

uint32_t OffscreenTarget::bytesPerRow() const {
    return (width_ * 4 + sf::kTextureRowAlignment - 1) / sf::kTextureRowAlignment *
           sf::kTextureRowAlignment;
}

sf::Result OffscreenTarget::resize(sf::Device& device, sf::Format format, uint32_t width,
                                   uint32_t height) {
    if (texture_ && format == format_ && width == width_ && height == height_) {
        return sf::Result::Ok;
    }
    shutdown(device);
    format_ = format;
    width_ = width;
    height_ = height;
    sf::TextureDesc textureDesc;
    textureDesc.name = "offscreen target";
    textureDesc.format = format;
    textureDesc.size = {width, height, 1};
    textureDesc.usage =
        sf::TextureUsage::RenderTarget | sf::TextureUsage::CopySrc | sf::TextureUsage::Sampled;
    sf::Result result = device.createTexture(textureDesc, &texture_);
    if (result != sf::Result::Ok) return result;
    sf::TextureViewDesc viewDesc;
    viewDesc.texture = texture_;
    result = device.createTextureView(viewDesc, &view_);
    if (result != sf::Result::Ok) return result;
    sf::BufferDesc bufferDesc;
    bufferDesc.name = "offscreen readback";
    bufferDesc.size = uint64_t{bytesPerRow()} * height;
    bufferDesc.usage = sf::BufferUsage::CopyDst;
    bufferDesc.memory = sf::Memory::Readback;
    return device.createBuffer(bufferDesc, &buffer_);
}

void OffscreenTarget::shutdown(sf::Device& device) {
    // a read that's still waiting points at this
    if (reading_) device.waitIdle();
    device.destroy(buffer_);
    device.destroy(view_);
    device.destroy(texture_);
    *this = {};
}

void OffscreenTarget::copy(sf::CommandList& cmd) {
    sf::TextureBarrier toCopy[1];
    toCopy[0].texture = texture_;
    toCopy[0].before = sf::Access::ColorTarget;
    toCopy[0].after = sf::Access::CopyRead;
    sf::BufferBarrier toWrite[1];
    toWrite[0].buffer = buffer_;
    toWrite[0].after = sf::Access::CopyWrite;
    cmd.barrier(toWrite, toCopy);
    sf::BufferTextureCopy copy;
    copy.buffer = buffer_;
    copy.bytesPerRow = bytesPerRow();
    copy.rowsPerImage = height_;
    copy.texture = texture_;
    copy.size = {width_, height_, 1};
    cmd.copyTextureToBuffer(copy);
}

sf::Result OffscreenTarget::read(sf::Device& device) {
    image_ = {};
    reading_ = true;
    const sf::Result result =
        device.readBuffer(buffer_, 0, uint64_t{bytesPerRow()} * height_, onRead, this);
    if (result != sf::Result::Ok) reading_ = false;
    return result;
}

void OffscreenTarget::onRead(sf::Result result, const void* data, uint64_t /*size*/, void* user) {
    auto* target = static_cast<OffscreenTarget*>(user);
    target->reading_ = false;
    if (result != sf::Result::Ok) return;
    target->image_ = sf::makeImage(static_cast<const uint8_t*>(data), target->width_,
                                   target->height_, target->bytesPerRow());
    if (target->format_ != sf::Format::BGRA8Unorm) return;
    std::vector<uint8_t>& bytes = target->image_.rgba;
    for (size_t i = 0; i + 3 < bytes.size(); i += 4) std::swap(bytes[i], bytes[i + 2]);
}
