#pragma once

#include "sameframe/rhi.h"

namespace sameframe {

void createD3D12Device(const DeviceDesc& desc, DeviceFn fn, void* user);
void destroyD3D12Device(Device* device);

}
