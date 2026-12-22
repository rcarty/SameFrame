#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "sameframe/rhi.h"

namespace sameframe {

enum class ParamType : uint8_t { Float, Int, Uint, Bool };

// one value in the shader's params buffer
struct ShaderParam {
    std::string name;
    ParamType type = ParamType::Float;
    uint32_t components = 1;
    uint32_t offset = 0;
    bool isColor = false;
    bool hasRange = false;
    float min = 0.0f;
    float max = 0.0f;
    float value[4] = {};
};

struct ShaderGroup {
    std::string name;
    uint32_t nativeSpace = 0;
    std::vector<BindGroupLayoutEntry> entries;
};

struct ShaderEntryPoint {
    std::string name;
    ShaderStage stage = ShaderStage::None;
    uint32_t workgroupSize[3] = {1, 1, 1};
    std::vector<uint8_t> code;
};

struct ShaderProgram {
    std::vector<ShaderEntryPoint> entryPoints;
    std::vector<ShaderGroup> groups;
    uint32_t pushConstantBytes = 0;
    uint32_t pushConstantNativeSlot = 0;
    uint32_t paramsBytes = 0;
    std::vector<ShaderParam> params;
    std::vector<std::string> files;

    const ShaderEntryPoint* find(ShaderStage stage) const;
    const ShaderEntryPoint* find(const char* name) const;
};

// use from one thread at a time
class ShaderCompiler {
public:
    explicit ShaderCompiler(std::string directory);
    ~ShaderCompiler();
    ShaderCompiler(const ShaderCompiler&) = delete;
    ShaderCompiler& operator=(const ShaderCompiler&) = delete;

    std::string path(const char* name) const;

    // name has no folder or extension, and every entry point in the file is compiled
    bool compile(Backend backend, const char* name, ShaderProgram* out, std::string* messages);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
