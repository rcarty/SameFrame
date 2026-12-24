#include <cstdio>
#include <string>
#include <vector>

#include "shader/shader_compiler.h"

namespace sf = sameframe;

namespace {

// shadow maps need their own kind of sampler and texture
bool testShadowTypes(sf::ShaderCompiler& compiler) {
    for (const sf::Backend backend : {sf::Backend::Vulkan, sf::Backend::WebGPU}) {
        sf::ShaderProgram program;
        std::string messages;
        if (!compiler.compile(backend, "gltf", &program, &messages)) {
            std::fprintf(stderr, "%s", messages.c_str());
            return false;
        }
        int samplers = 0;
        int depths = 0;
        for (const sf::ShaderGroup& group : program.groups) {
            for (const sf::BindGroupLayoutEntry& entry : group.entries) {
                samplers += entry.type == sf::BindingType::ComparisonSampler ? 1 : 0;
                depths += entry.sampleType == sf::SampleType::Depth ? 1 : 0;
            }
        }
        if (samplers != 1 || depths != 1) {
            std::fprintf(stderr, "%d comparison samplers and %d depth textures, not 1 of each\n",
                         samplers, depths);
            return false;
        }
    }
    return true;
}

// a bool is one byte in a storage buffer on Metal, and nothing should change that
bool testMetalLayout(sf::ShaderCompiler& compiler, const std::string& file) {
    sf::ShaderProgram program;
    std::string messages;
    if (!compiler.compile(sf::Backend::Metal, file.c_str(), &program, &messages)) {
        std::fprintf(stderr, "%s", messages.c_str());
        return false;
    }
    const std::vector<uint8_t>& code = program.entryPoints[0].code;
    const std::string text(code.begin(), code.end());
    const std::vector<sf::BindGroupLayoutEntry>& entries = program.groups[0].entries;
    if (text.find("uint isLit") != std::string::npos || entries.size() != 3 ||
        entries[0].structStride != 16 || entries[1].structStride != 24) {
        std::fprintf(stderr, "a storage buffer's struct has the wrong layout on Metal\n");
        return false;
    }
    return true;
}

}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    sf::ShaderCompiler compiler(argv[1]);
    sf::ShaderProgram program;
    std::string messages;
    if (!compiler.compile(sf::Backend::WebGPU, "cube", &program, &messages)) {
        std::fprintf(stderr, "%s", messages.c_str());
        return 1;
    }
    const std::vector<uint8_t> bytes = sf::packProgram(program);
    sf::ShaderProgram copy;
    if (!sf::unpackProgram(bytes, &copy) || sf::packProgram(copy) != bytes) {
        std::fprintf(stderr, "the program changed on the way through\n");
        return 1;
    }
    const sf::ShaderEntryPoint* vertex = copy.find(sf::ShaderStage::Vertex);
    if (!vertex || vertex->code != program.find(sf::ShaderStage::Vertex)->code ||
        copy.groups.size() != 1 || copy.params.size() != 4 || copy.params[3].name != "tint" ||
        !copy.params[3].isColor || copy.pushConstantBytes != 64) {
        std::fprintf(stderr, "the copy is missing something\n");
        return 1;
    }
    for (size_t size = 0; size < bytes.size(); ++size) {
        const std::vector<uint8_t> cut(bytes.begin(),
                                       bytes.begin() + static_cast<std::ptrdiff_t>(size));
        if (sf::unpackProgram(cut, &copy)) {
            std::fprintf(stderr, "accepted a file cut to %zu bytes\n", size);
            return 1;
        }
    }
    const std::string layouts = std::string(argv[1]) + "/../tests/metal_layout.slang";
    return testShadowTypes(compiler) && testMetalLayout(compiler, layouts) ? 0 : 1;
}
