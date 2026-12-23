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

    // a name in the shader folder, or the path of any other .slang file
    std::string path(const char* name) const;

    // compiles every entry point in the file
    bool compile(Backend backend, const char* name, ShaderProgram* out, std::string* messages);

    // empty on the web
    static std::string version();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
