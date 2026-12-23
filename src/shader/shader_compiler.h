#pragma once

#include <memory>
#include <string>

#include "sameframe/rhi.h"
#include "shader/shader_program.h"

namespace sameframe {

// use from one thread at a time, and on the web it only loads what shader_pack made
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
