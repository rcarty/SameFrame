#include "live_shader.h"

#include <utility>

namespace sf = sameframe;

bool LiveShader::load(sf::ShaderCompiler& compiler, sf::Backend backend, const char* name) {
    backend_ = backend;
    name_ = name;
    files_.watch({compiler.path(name)});
    return compile(compiler);
}

bool LiveShader::update(sf::ShaderCompiler& compiler) {
    return files_.changed() && compile(compiler);
}

bool LiveShader::compile(sf::ShaderCompiler& compiler) {
    messages_.clear();
    sf::ShaderProgram program;
    broken_ = !compiler.compile(backend_, name_.c_str(), &program, &messages_);
    if (broken_) return false;
    program_ = std::move(program);
    files_.watch(program_.files);
    return true;
}
