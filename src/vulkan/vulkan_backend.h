#pragma once

#include "sameframe/rhi.h"

namespace sameframe {

void createVulkanDevice(const DeviceDesc& desc, DeviceFn fn, void* user);
void destroyVulkanDevice(Device* device);

}
