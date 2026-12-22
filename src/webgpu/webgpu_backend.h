#pragma once

#include "sameframe/rhi.h"

namespace sameframe {

void createWebgpuDevice(const DeviceDesc& desc, DeviceFn fn, void* user);
void destroyWebgpuDevice(Device* device);

}
