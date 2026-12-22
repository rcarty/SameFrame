#pragma once

#include <cstdint>
#include <vector>

#include "sameframe/rhi.h"

// blocking helpers for tests and the benchmark
sameframe::Device* createDeviceNow(const sameframe::DeviceDesc& desc, sameframe::Result* result);

sameframe::Result createStorageBuffer(sameframe::Device& device, const char* name, uint64_t words,
                                      sameframe::BufferHandle* out);

sameframe::Result upload(sameframe::Device& device, sameframe::BufferHandle buffer,
                         const std::vector<uint32_t>& words);

// before is how the buffer was last used
sameframe::Result download(sameframe::Device& device, sameframe::BufferHandle buffer,
                           sameframe::Access before, size_t words, std::vector<uint32_t>* out);
