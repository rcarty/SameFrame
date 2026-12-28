#include "live_shader.h"

#include <algorithm>
#include <utility>

namespace sf = sameframe;

bool LiveShader::load(sf::ShaderCompiler& compiler, sf::Backend backend, const char* name) {
    backend_ = backend;
    name_ = name;
    paths_ = {compiler.path(name)};
    return compile(compiler);
}

bool LiveShader::update(sf::ShaderCompiler& compiler) {
    return files_.changed() && compile(compiler);
}

bool LiveShader::compile(sf::ShaderCompiler& compiler) {
    messages_.clear();
    // if this doesn't compile, the fix could be in any of these
    std::vector<std::string> paths = compiler.nearbyFiles(name_.c_str());
    paths.insert(paths.end(), paths_.begin(), paths_.end());
    files_.watch(paths);
    sf::ShaderProgram program;
    broken_ = !compiler.compile(backend_, name_.c_str(), &program, &messages_);
    if (broken_) {
        // Slang only knows its files if it got past reading them
        if (program.files.empty()) return false;
        for (const std::string& file : program.files) {
            if (std::find(paths_.begin(), paths_.end(), file) == paths_.end())
                paths_.push_back(file);
        }
        files_.watch(paths_);
        return false;
    }
    program_ = std::move(program);
    paths_ = program_.files;
    files_.watch(paths_);
    return true;
}
