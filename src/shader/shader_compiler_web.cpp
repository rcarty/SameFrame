#include <fstream>
#include <iterator>
#include <utility>

#include "shader/shader_compiler.h"

namespace sameframe {

struct ShaderCompiler::Impl {
    std::string directory;
};

ShaderCompiler::ShaderCompiler(std::string directory) : impl_(std::make_unique<Impl>()) {
    impl_->directory = std::move(directory);
}

ShaderCompiler::~ShaderCompiler() = default;

std::string ShaderCompiler::path(const char* name) const {
    return impl_->directory + "/" + name + ".program";
}

std::vector<std::string> ShaderCompiler::nearbyFiles(const char* /*name*/) const { return {}; }

std::string ShaderCompiler::version() { return {}; }

bool ShaderCompiler::compile(Backend /*backend*/, const char* name, ShaderProgram* out,
                             std::string* messages) {
    std::ifstream file(path(name), std::ios::binary);
    const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(file), {}};
    if (unpackProgram(bytes, out)) return true;
    *messages += std::string(name) + ": this page wasn't built with that shader\n";
    return false;
}

}
