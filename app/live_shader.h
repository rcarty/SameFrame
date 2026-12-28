#pragma once

#include <string>
#include <vector>

#include "file_watch.h"
#include "shader/shader_compiler.h"

// a shader that recompiles when its files are saved
class LiveShader {
public:
    bool load(sameframe::ShaderCompiler& compiler, sameframe::Backend backend, const char* name);

    // true when there's a new program, a broken one keeps the last that worked
    bool update(sameframe::ShaderCompiler& compiler);

    const sameframe::ShaderProgram& program() const { return program_; }
    // the last save didn't compile
    bool isBroken() const { return broken_; }
    const std::string& messages() const { return messages_; }

private:
    bool compile(sameframe::ShaderCompiler& compiler);

    sameframe::Backend backend_ = sameframe::Backend::Vulkan;
    std::string name_;
    sameframe::ShaderProgram program_;
    std::string messages_;
    bool broken_ = false;
    std::vector<std::string> paths_;
    FileWatch files_;
};
