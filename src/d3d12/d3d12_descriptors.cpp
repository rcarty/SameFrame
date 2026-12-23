#include <algorithm>

#include "d3d12/d3d12_internal.h"

namespace sameframe {

HRESULT DescriptorHeap::init(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type,
                             uint32_t capacity, bool shaderVisible, uint32_t bindlessCount) {
    D3D12_DESCRIPTOR_HEAP_DESC desc = {};
    desc.Type = type;
    desc.NumDescriptors = capacity;
    desc.Flags =
        shaderVisible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    const HRESULT result = device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap_));
    if (FAILED(result)) return result;
    cpuStart_ = heap_->GetCPUDescriptorHandleForHeapStart();
    if (shaderVisible) gpuStart_ = heap_->GetGPUDescriptorHandleForHeapStart();
    stride_ = device->GetDescriptorHandleIncrementSize(type);
    bindlessStart_ = capacity - bindlessCount;
    free_.push_back({0, bindlessStart_});
    if (bindlessCount > 0) freeBindless_.push_back({bindlessStart_, bindlessCount});
    return S_OK;
}

uint32_t DescriptorHeap::allocate(uint32_t count) {
    if (count == 0) return 0;
    const std::lock_guard<std::mutex> lock(mutex_);
    return take(free_, count);
}

uint32_t DescriptorHeap::allocateBindless() {
    const std::lock_guard<std::mutex> lock(mutex_);
    return take(freeBindless_, 1);
}

uint32_t DescriptorHeap::take(std::vector<Range>& free, uint32_t count) {
    for (auto range = free.begin(); range != free.end(); ++range) {
        if (range->count < count) continue;
        const uint32_t first = range->first;
        range->first += count;
        range->count -= count;
        if (range->count == 0) free.erase(range);
        return first;
    }
    return kNoIndex;
}

void DescriptorHeap::release(uint32_t first, uint32_t count) {
    if (count == 0 || first == kNoIndex) return;
    const std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Range>& free = first < bindlessStart_ ? free_ : freeBindless_;
    auto next = std::lower_bound(free.begin(), free.end(), first,
                                 [](const Range& range, uint32_t at) { return range.first < at; });
    next = free.insert(next, {first, count});
    if (next + 1 != free.end() && next->first + next->count == (next + 1)->first) {
        next->count += (next + 1)->count;
        free.erase(next + 1);
    }
    if (next != free.begin() && (next - 1)->first + (next - 1)->count == next->first) {
        (next - 1)->count += next->count;
        free.erase(next);
    }
}

D3D12_CPU_DESCRIPTOR_HANDLE DescriptorHeap::cpu(uint32_t index) const {
    return {cpuStart_.ptr + SIZE_T{index} * stride_};
}

D3D12_GPU_DESCRIPTOR_HANDLE DescriptorHeap::gpu(uint32_t index) const {
    return {gpuStart_.ptr + UINT64{index} * stride_};
}

}
