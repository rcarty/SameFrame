#pragma once

#include "sameframe/rhi.h"

namespace sameframe {

void createOpenglDevice(const DeviceDesc& desc, DeviceFn fn, void* user);
void destroyOpenglDevice(Device* device);

}
