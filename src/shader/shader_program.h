#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "sameframe/rhi.h"

namespace sameframe {

enum class ParamType : uint8_t { Float, Int, Uint, Bool };

// one value in the shader's params buffer
struct ShaderParam {
    std::string name;
    std::string group;  // a heading, shared with those after it
    ParamType type = ParamType::Float;
    uint32_t components = 1;
    uint32_t offset = 0;
    bool isColor = false;
    bool hasRange = false;
    float min = 0.0f;
    float max = 0.0f;
    float value[4] = {};
};

struct ShaderBinding {
    std::string name;
    uint32_t bytes = 0;  // of a constant buffer
    // from the attributes in sameframe.slang
    std::string file;
    uint32_t count = 0;
    bool perPixel = false;
    bool nearest = false;
    bool clamp = false;
};

struct ShaderGroup {
    std::string name;
    uint32_t nativeSpace = 0;
    std::vector<BindGroupLayoutEntry> entries;
    std::vector<ShaderBinding> bindings;  // one for each entry
};

struct ShaderEntryPoint {
    std::string name;
    ShaderStage stage = ShaderStage::None;
    uint32_t workgroupSize[3] = {1, 1, 1};
    uint32_t threads[3] = {0, 0, 0};  // from [Run], or 0 for one per pixel
    std::vector<uint8_t> code;
};

struct ShaderProgram {
    std::vector<ShaderEntryPoint> entryPoints;
    std::vector<ShaderGroup> groups;
    uint32_t pushConstantBytes = 0;
    uint32_t pushConstantNativeSlot = 0;
    bool bindless = false;
    uint32_t paramsBytes = 0;
    std::vector<ShaderParam> params;
    std::vector<std::string> files;

    const ShaderEntryPoint* find(ShaderStage stage) const;
    const ShaderEntryPoint* find(const char* name) const;
};

// for saving a compiled shader, without its file list
std::vector<uint8_t> packProgram(const ShaderProgram& program);
// false if the data is damaged
bool unpackProgram(const std::vector<uint8_t>& bytes, ShaderProgram* out);

}
