#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "sameframe/rhi.h"

const char* backendName(sameframe::Backend backend);
// such as ".spv"
const char* shaderExtension(sameframe::Backend backend);

// takes the lower case name, such as d3d12
bool parseBackend(const char* text, sameframe::Backend* out);

// name is <file>.<entry point>, without the extension
bool readShader(sameframe::Backend backend, const std::string& directory, const char* name,
                std::vector<uint8_t>* out);
