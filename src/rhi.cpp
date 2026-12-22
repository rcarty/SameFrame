#include "sameframe/rhi.h"

#include "vulkan/vulkan_backend.h"
#if defined(SAMEFRAME_D3D12)
#include "d3d12/d3d12_backend.h"
#endif
#if defined(SAMEFRAME_WEBGPU)
#include "webgpu/webgpu_backend.h"
#endif

namespace sameframe {

namespace {

constexpr Backend kBackends[] = {
    Backend::Vulkan,
#if defined(SAMEFRAME_D3D12)
    Backend::D3D12,
#endif
#if defined(SAMEFRAME_WEBGPU)
    Backend::WebGPU,
#endif
};

}

Span<const Backend> compiledBackends() { return kBackends; }

void createDevice(const DeviceDesc& desc, DeviceFn fn, void* user) {
    switch (desc.backend) {
        case Backend::Vulkan:
            createVulkanDevice(desc, fn, user);
            return;
#if defined(SAMEFRAME_D3D12)
        case Backend::D3D12:
            createD3D12Device(desc, fn, user);
            return;
#endif
#if defined(SAMEFRAME_WEBGPU)
        case Backend::WebGPU:
            createWebgpuDevice(desc, fn, user);
            return;
#endif
        default:
            break;
    }
    if (desc.log) desc.log(LogLevel::Error, "this build doesn't have that backend", desc.logUser);
    fn(Result::Unsupported, nullptr, user);
}

void destroyDevice(Device* device) {
    if (!device) return;
    switch (device->caps().backend) {
        case Backend::Vulkan:
            destroyVulkanDevice(device);
            break;
#if defined(SAMEFRAME_D3D12)
        case Backend::D3D12:
            destroyD3D12Device(device);
            break;
#endif
#if defined(SAMEFRAME_WEBGPU)
        case Backend::WebGPU:
            destroyWebgpuDevice(device);
            break;
#endif
        default:
            break;
    }
}

}
