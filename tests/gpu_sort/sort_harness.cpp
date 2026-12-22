#include "sort_harness.h"

#include <algorithm>
#include <cstring>

namespace sf = sameframe;

namespace {

// fits the default transient memory
constexpr size_t kChunkWords = size_t{2} << 20;

struct Created {
    sf::Result result = sf::Result::NotReady;
    sf::Device* device = nullptr;
};

void onDevice(sf::Result result, sf::Device* device, void* user) {
    *static_cast<Created*>(user) = {result, device};
}

void onRead(sf::Result result, const void* data, uint64_t size, void* user) {
    if (result != sf::Result::Ok) return;
    auto* out = static_cast<std::vector<uint32_t>*>(user);
    out->resize(size / sizeof(uint32_t));
    std::memcpy(out->data(), data, size);
}

}

sf::Device* createDeviceNow(const sf::DeviceDesc& desc, sf::Result* result) {
    Created created;
    sf::createDevice(desc, onDevice, &created);
    *result = created.result;
    return created.device;
}

sf::Result createStorageBuffer(sf::Device& device, const char* name, uint64_t words,
                               sf::BufferHandle* out) {
    sf::BufferDesc desc;
    desc.name = name;
    desc.size = words * sizeof(uint32_t);
    desc.usage = sf::BufferUsage::Storage | sf::BufferUsage::CopySrc | sf::BufferUsage::CopyDst;
    return device.createBuffer(desc, out);
}

sf::Result upload(sf::Device& device, sf::BufferHandle buffer, const std::vector<uint32_t>& words) {
    for (size_t first = 0; first < words.size(); first += kChunkWords) {
        const size_t bytes = std::min(kChunkWords, words.size() - first) * sizeof(uint32_t);
        sf::Result result = device.beginFrame();
        if (result != sf::Result::Ok) return result;
        sf::CommandList* cmd = device.beginCommands("upload");
        const sf::TransientAlloc chunk = cmd ? cmd->allocTransient(bytes) : sf::TransientAlloc{};
        if (chunk.cpu) {
            std::memcpy(chunk.cpu, words.data() + first, bytes);
            cmd->copyBuffer(buffer, first * sizeof(uint32_t), chunk.buffer, chunk.offset, bytes);
            sf::CommandList* const lists[] = {cmd};
            result = device.submit(lists);
        } else {
            result = sf::Result::OutOfMemory;
        }
        device.endFrame();
        if (result != sf::Result::Ok) return result;
    }
    return sf::Result::Ok;
}

sf::Result download(sf::Device& device, sf::BufferHandle buffer, sf::Access before, size_t words,
                    std::vector<uint32_t>* out) {
    sf::BufferDesc desc;
    desc.name = "download";
    desc.size = words * sizeof(uint32_t);
    desc.usage = sf::BufferUsage::CopyDst;
    desc.memory = sf::Memory::Readback;
    sf::BufferHandle readback;
    sf::Result result = device.createBuffer(desc, &readback);
    if (result != sf::Result::Ok) return result;
    result = device.beginFrame();
    if (result == sf::Result::Ok) {
        sf::CommandList* cmd = device.beginCommands("download");
        if (cmd) {
            const sf::BufferBarrier barrier[] = {{buffer, before, sf::Access::CopyRead}};
            cmd->barrier(barrier, {});
            cmd->copyBuffer(readback, 0, buffer, 0, desc.size);
            sf::CommandList* const lists[] = {cmd};
            result = device.submit(lists);
        } else {
            result = sf::Result::OutOfMemory;
        }
        if (result == sf::Result::Ok) {
            result = device.readBuffer(readback, 0, desc.size, onRead, out);
        }
        device.endFrame();
    }
    if (result == sf::Result::Ok) result = device.waitIdle();
    device.destroy(readback);
    if (result == sf::Result::Ok && out->size() != words) result = sf::Result::DeviceLost;
    return result;
}
