#include "readbacks.h"

#include <algorithm>

namespace sf = sameframe;

namespace {

constexpr uint32_t kSlots = 4;

}

sf::Result Readbacks::init(sf::Device& device, const char* name, uint64_t size, OnRead onRead,
                           void* user) {
    device_ = &device;
    size_ = size;
    onRead_ = onRead;
    user_ = user;
    slots_.resize(kSlots);
    for (Slot& slot : slots_) {
        slot.owner = this;
        sf::BufferDesc desc;
        desc.name = name;
        desc.size = size;
        desc.usage = sf::BufferUsage::CopyDst;
        desc.memory = sf::Memory::Readback;
        const sf::Result result = device.createBuffer(desc, &slot.buffer);
        if (result != sf::Result::Ok) return result;
    }
    return sf::Result::Ok;
}

void Readbacks::shutdown() {
    for (const Slot& slot : slots_) device_->destroy(slot.buffer);
    slots_.clear();
}

sf::BufferHandle Readbacks::next(uint32_t tag) {
    const auto free = std::find_if(slots_.begin(), slots_.end(), [](const Slot& slot) {
        return slot.state == Slot::State::Free;
    });
    if (free == slots_.end()) return {};
    free->state = Slot::State::Copied;
    free->tag = tag;
    return free->buffer;
}

void Readbacks::read() {
    for (Slot& slot : slots_) {
        if (slot.state != Slot::State::Copied) continue;
        slot.state = Slot::State::Reading;
        if (device_->readBuffer(slot.buffer, 0, size_, onSlotRead, &slot) != sf::Result::Ok) {
            slot.state = Slot::State::Free;
        }
    }
}

void Readbacks::onSlotRead(sf::Result result, const void* data, uint64_t size, void* user) {
    auto* slot = static_cast<Slot*>(user);
    slot->state = Slot::State::Free;
    const Readbacks& owner = *slot->owner;
    if (result != sf::Result::Ok || size != owner.size_) return;
    owner.onRead_(static_cast<const uint32_t*>(data), slot->tag, owner.user_);
}
