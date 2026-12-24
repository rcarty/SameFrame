#include "sameframe/rhi.h"

#include <memory>

#include "validation/validation_device.h"
#if defined(SAMEFRAME_VULKAN)
#include "vulkan/vulkan_backend.h"
#endif
#if defined(SAMEFRAME_D3D12)
#include "d3d12/d3d12_backend.h"
#endif
#if defined(SAMEFRAME_WEBGPU)
#include "webgpu/webgpu_backend.h"
#endif
#if defined(SAMEFRAME_METAL)
#include "metal/metal_backend.h"
#endif
#if defined(SAMEFRAME_OPENGL)
#include "opengl/opengl_backend.h"
#endif

namespace sameframe {

namespace {

constexpr Backend kBackends[] = {
#if defined(SAMEFRAME_VULKAN)
    Backend::Vulkan,
#endif
#if defined(SAMEFRAME_D3D12)
    Backend::D3D12,
#endif
#if defined(SAMEFRAME_WEBGPU)
    Backend::WebGPU,
#endif
#if defined(SAMEFRAME_METAL)
    Backend::Metal,
#endif
#if defined(SAMEFRAME_OPENGL)
    Backend::OpenGL,
#endif
};

void createBackendDevice(const DeviceDesc& desc, DeviceFn fn, void* user) {
    switch (desc.backend) {
#if defined(SAMEFRAME_VULKAN)
        case Backend::Vulkan:
            createVulkanDevice(desc, fn, user);
            return;
#endif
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
#if defined(SAMEFRAME_METAL)
        case Backend::Metal:
            createMetalDevice(desc, fn, user);
            return;
#endif
#if defined(SAMEFRAME_OPENGL)
        case Backend::OpenGL:
            createOpenglDevice(desc, fn, user);
            return;
#endif
        default:
            break;
    }
    if (desc.log) desc.log(LogLevel::Error, "this build doesn't have that backend", desc.logUser);
    fn(Result::Unsupported, nullptr, user);
}

struct PendingDevice {
    DeviceDesc desc;
    DeviceFn fn;
    void* user;
};

void onBackendDevice(Result result, Device* device, void* user) {
    const std::unique_ptr<PendingDevice> pending(static_cast<PendingDevice*>(user));
    if (device) device = wrapWithValidation(device, pending->desc);
    pending->fn(result, device, pending->user);
}

}

Span<const Backend> compiledBackends() { return kBackends; }

void createDevice(const DeviceDesc& desc, DeviceFn fn, void* user) {
    if (!desc.rhiValidation) {
        createBackendDevice(desc, fn, user);
        return;
    }
    // a browser calls back after this returns
    createBackendDevice(desc, onBackendDevice, new PendingDevice{desc, fn, user});
}

void destroyDevice(Device* device) {
    if (!device) return;
    device = unwrapValidation(device);
    switch (device->caps().backend) {
#if defined(SAMEFRAME_VULKAN)
        case Backend::Vulkan:
            destroyVulkanDevice(device);
            break;
#endif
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
#if defined(SAMEFRAME_METAL)
        case Backend::Metal:
            destroyMetalDevice(device);
            break;
#endif
#if defined(SAMEFRAME_OPENGL)
        case Backend::OpenGL:
            destroyOpenglDevice(device);
            break;
#endif
        default:
            break;
    }
}

}
