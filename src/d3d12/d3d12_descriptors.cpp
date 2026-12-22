#include <algorithm>

#include "d3d12/d3d12_internal.h"

namespace sameframe {

HRESULT DescriptorHeap::init(ID3D12Device* device, D3D12_DESCRIPTOR_HEAP_TYPE type,
                             uint32_t capacity, bool shaderVisible) {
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
    free_.push_back({0, capacity});
    return S_OK;
}

uint32_t DescriptorHeap::allocate(uint32_t count) {
    if (count == 0) return 0;
    const std::lock_guard<std::mutex> lock(mutex_);
    for (auto range = free_.begin(); range != free_.end(); ++range) {
        if (range->count < count) continue;
        const uint32_t first = range->first;
        range->first += count;
        range->count -= count;
        if (range->count == 0) free_.erase(range);
        return first;
    }
    return kNoIndex;
}

void DescriptorHeap::release(uint32_t first, uint32_t count) {
    if (count == 0 || first == kNoIndex) return;
    const std::lock_guard<std::mutex> lock(mutex_);
    auto next = std::lower_bound(free_.begin(), free_.end(), first,
                                 [](const Range& range, uint32_t at) { return range.first < at; });
    next = free_.insert(next, {first, count});
    if (next + 1 != free_.end() && next->first + next->count == (next + 1)->first) {
        next->count += (next + 1)->count;
        free_.erase(next + 1);
    }
    if (next != free_.begin() && (next - 1)->first + (next - 1)->count == next->first) {
        (next - 1)->count += next->count;
        free_.erase(next);
    }
}

D3D12_CPU_DESCRIPTOR_HANDLE DescriptorHeap::cpu(uint32_t index) const {
    return {cpuStart_.ptr + SIZE_T{index} * stride_};
}

D3D12_GPU_DESCRIPTOR_HANDLE DescriptorHeap::gpu(uint32_t index) const {
    return {gpuStart_.ptr + UINT64{index} * stride_};
}

}
