#pragma once

#include "sameframe/rhi.h"

namespace sameframe {

void createMetalDevice(const DeviceDesc& desc, DeviceFn fn, void* user);
void destroyMetalDevice(Device* device);

}
