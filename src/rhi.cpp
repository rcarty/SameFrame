#include "sameframe/rhi.h"

#include "vulkan/vulkan_backend.h"

namespace sameframe {

namespace {

constexpr Backend kBackends[] = {Backend::Vulkan};

}

Span<const Backend> compiledBackends() { return kBackends; }

void createDevice(const DeviceDesc& desc, DeviceFn fn, void* user) {
    switch (desc.backend) {
        case Backend::Vulkan:
            createVulkanDevice(desc, fn, user);
            return;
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
        default:
            break;
    }
}

}
