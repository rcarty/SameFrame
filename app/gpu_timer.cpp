#include "gpu_timer.h"

#include <utility>

namespace sf = sameframe;

namespace {

constexpr uint32_t kMaxPasses = 32;

}

double smoothed(double average, double latest) {
    constexpr double kWeight = 0.05;
    return average == 0.0 ? latest : average + (latest - average) * kWeight;
}

double totalTime(const std::vector<PassTime>& passes) {
    double sum = 0.0;
    for (const PassTime& pass : passes) sum += pass.milliseconds;
    return sum;
}

sf::Result GpuTimer::init(sf::Device& device) {
    for (size_t i = 0; i < slots_.size(); ++i) {
        slots_[i].timer = this;
        slots_[i].first = static_cast<uint32_t>(i) * kMaxPasses * 2;
    }
    if (!sf::hasAny(device.caps().features, sf::Feature::Timestamps)) return sf::Result::Ok;
    return device.createTimestampHeap(static_cast<uint32_t>(slots_.size()) * kMaxPasses * 2,
                                      &heap_);
}

void GpuTimer::shutdown(sf::Device& device) {
    // reads that are still waiting point at this timer
    device.waitIdle();
    device.destroy(heap_);
    heap_ = {};
}

sf::PassTimestamps GpuTimer::pass(const char* name) {
    sf::PassTimestamps timestamps;
    Slot& slot = slots_[slot_];
    if (!heap_ || slot.names.size() == kMaxPasses) return timestamps;
    timestamps.heap = heap_;
    timestamps.beginIndex = slot.first + static_cast<uint32_t>(slot.names.size()) * 2;
    timestamps.endIndex = timestamps.beginIndex + 1;
    slot.names.emplace_back(name);
    return timestamps;
}

void GpuTimer::read(sf::Device& device) {
    Slot& slot = slots_[slot_];
    if (slot.names.empty()) return;
    device.readTimestamps(heap_, slot.first, static_cast<uint32_t>(slot.names.size()) * 2, onRead,
                          &slot);
    slot_ = (slot_ + 1) % slots_.size();
    slots_[slot_].names.clear();
}

void GpuTimer::keepFrames(size_t count) {
    framesKept_ = count;
    frames_.clear();
}

double GpuTimer::previous(const std::string& name) const {
    for (const PassTime& pass : passes_) {
        if (pass.name == name) return pass.milliseconds;
    }
    return 0.0;
}

void GpuTimer::onRead(sf::Result result, const void* data, uint64_t size, void* user) {
    const auto* slot = static_cast<const Slot*>(user);
    if (result != sf::Result::Ok || size != slot->names.size() * 2 * sizeof(uint64_t)) return;
    const auto* times = static_cast<const uint64_t*>(data);
    GpuTimer& timer = *slot->timer;
    std::vector<PassTime> passes;
    std::vector<PassTime> raw;
    for (size_t i = 0; i < slot->names.size(); ++i) {
        const uint64_t begin = times[i * 2];
        const uint64_t end = times[i * 2 + 1];
        const double latest = end > begin ? static_cast<double>(end - begin) / 1e6 : 0.0;
        const std::string& name = slot->names[i];
        passes.push_back({name, smoothed(timer.previous(name), latest)});
        raw.push_back({name, latest});
    }
    timer.passes_ = std::move(passes);
    if (timer.framesKept_ == 0) return;
    if (timer.frames_.size() == timer.framesKept_) timer.frames_.pop_front();
    timer.frames_.push_back(std::move(raw));
}
