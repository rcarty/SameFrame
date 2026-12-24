#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace sameframe {

// fixed size, so get() needs no lock while other threads add and remove
template <typename T, typename HandleType>
class Pool {
public:
    explicit Pool(uint32_t capacity) : slots_(new Slot[capacity]), capacity_(capacity) {}

    HandleType add(const T& value) {
        const std::lock_guard<std::mutex> lock(mutex_);
        uint32_t index = 0;
        if (!free_.empty()) {
            index = free_.back();
            free_.pop_back();
        } else if (used_ < capacity_) {
            index = used_++;
        } else {
            return {};
        }
        Slot& slot = slots_[index];
        slot.value = value;
        const uint32_t generation = ++slot.lastGeneration;
        slot.generation.store(generation, std::memory_order_release);
        HandleType handle;
        handle.index = index;
        handle.generation = generation;
        return handle;
    }

    T* get(HandleType handle) const {
        if (!handle || handle.index >= capacity_) return nullptr;
        Slot& slot = slots_[handle.index];
        if (slot.generation.load(std::memory_order_acquire) != handle.generation) return nullptr;
        return &slot.value;
    }

    bool remove(HandleType handle, T* removed) {
        const std::lock_guard<std::mutex> lock(mutex_);
        T* value = get(handle);
        if (!value) return false;
        *removed = *value;
        slots_[handle.index].generation.store(0, std::memory_order_release);
        *value = T{};  // Metal objects live as long as something holds them
        free_.push_back(handle.index);
        return true;
    }

    template <typename Fn>
    void forEach(Fn fn) {
        for (uint32_t i = 0; i < used_; ++i) {
            if (slots_[i].generation.load(std::memory_order_acquire) != 0) fn(slots_[i].value);
        }
    }

private:
    struct Slot {
        T value;
        uint32_t lastGeneration = 0;
        std::atomic<uint32_t> generation{0};
    };

    std::unique_ptr<Slot[]> slots_;
    uint32_t capacity_ = 0;
    uint32_t used_ = 0;
    std::vector<uint32_t> free_;
    std::mutex mutex_;
};

}
