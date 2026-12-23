#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include "shader/shader_compiler.h"

namespace sf = sameframe;

namespace {

bool writeFile(const std::string& path, const void* data, size_t size) {
    std::ofstream file(path, std::ios::binary);
    file.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    file.close();
    if (!file) std::fprintf(stderr, "can't write %s\n", path.c_str());
    return !file.fail();
}

// make and Ninja want spaces escaped
std::string escaped(const std::string& path) {
    std::string result;
    for (const char c : path) {
        if (c == ' ') result += '\\';
        result += c == '\\' ? '/' : c;
    }
    return result;
}

}

int main(int argc, char** argv) {
    if (argc != 4) {
        std::fprintf(stderr, "usage: shader_pack <shader folder> <name> <output>\n");
        return 2;
    }
    const std::string output = argv[3];
    sf::ShaderCompiler compiler(argv[1]);
    sf::ShaderProgram program;
    std::string messages;
    const bool ok = compiler.compile(sf::Backend::WebGPU, argv[2], &program, &messages);
    std::fprintf(stderr, "%s", messages.c_str());
    if (!ok) return 1;

    std::string dependencies = escaped(output) + ":";
    for (const std::string& file : program.files) dependencies += " " + escaped(file);
    dependencies += "\n";
    const std::vector<uint8_t> bytes = sf::packProgram(program);
    return writeFile(output, bytes.data(), bytes.size()) &&
                   writeFile(output + ".d", dependencies.data(), dependencies.size())
               ? 0
               : 1;
}
