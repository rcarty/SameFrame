#include "gpu_timer.h"

namespace sf = sameframe;

namespace {

constexpr uint32_t kSlots = 4;

}

double smoothed(double average, double latest) {
    constexpr double kWeight = 0.05;
    return average == 0.0 ? latest : average + (latest - average) * kWeight;
}

sf::Result GpuTimer::init(sf::Device& device) {
    if (!sf::hasAny(device.caps().features, sf::Feature::Timestamps)) return sf::Result::Ok;
    return device.createTimestampHeap(kSlots * 2, &heap_);
}

void GpuTimer::shutdown(sf::Device& device) {
    // reads that are still waiting point at this timer
    device.waitIdle();
    device.destroy(heap_);
    heap_ = {};
}

sf::PassTimestamps GpuTimer::next() const {
    sf::PassTimestamps timestamps;
    timestamps.heap = heap_;
    timestamps.beginIndex = slot_ * 2;
    timestamps.endIndex = slot_ * 2 + 1;
    return timestamps;
}

void GpuTimer::read(sf::Device& device) {
    if (!heap_) return;
    device.readTimestamps(heap_, slot_ * 2, 2, onRead, this);
    slot_ = (slot_ + 1) % kSlots;
}

void GpuTimer::onRead(sf::Result result, const void* data, uint64_t size, void* user) {
    if (result != sf::Result::Ok || size != 2 * sizeof(uint64_t)) return;
    const auto* times = static_cast<const uint64_t*>(data);
    if (times[1] < times[0]) return;
    auto* timer = static_cast<GpuTimer*>(user);
    timer->milliseconds_ =
        smoothed(timer->milliseconds_, static_cast<double>(times[1] - times[0]) / 1e6);
}
