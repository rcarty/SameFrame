#include <cstdio>
#include <vector>

#include "shader/shader_compiler.h"

namespace sf = sameframe;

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
    return 0;
}
