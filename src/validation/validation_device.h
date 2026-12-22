#pragma once

#include "sameframe/rhi.h"

namespace sameframe {

// reports missing or wrong buffer barriers at submit(), textures aren't checked yet
Device* wrapWithValidation(Device* device, const DeviceDesc& desc);

// gives back the backend's device, or the same one if it isn't wrapped
Device* unwrapValidation(Device* device);

}
