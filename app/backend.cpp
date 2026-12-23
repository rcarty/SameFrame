#include "backend.h"

#include <cstring>
#include <iterator>

#include "files.h"

namespace sf = sameframe;

namespace {

struct BackendInfo {
    const char* name;
    const char* option;
    const char* shaderExtension;
};

// same order as sf::Backend
constexpr BackendInfo kBackends[] = {
    {"Vulkan", "vulkan", ".spv"},    {"D3D12", "d3d12", ".dxil"},  {"WebGPU", "webgpu", ".wgsl"},
    {"Metal", "metal", ".metallib"}, {"OpenGL", "opengl", ".spv"},
};

const BackendInfo& info(sf::Backend backend) { return kBackends[static_cast<size_t>(backend)]; }

}

const char* backendName(sf::Backend backend) { return info(backend).name; }

const char* shaderExtension(sf::Backend backend) { return info(backend).shaderExtension; }

bool parseBackend(const char* text, sf::Backend* out) {
    for (size_t i = 0; i < std::size(kBackends); ++i) {
        if (std::strcmp(text, kBackends[i].option) == 0) {
            *out = static_cast<sf::Backend>(i);
            return true;
        }
    }
    return false;
}

bool readShader(sf::Backend backend, const std::string& directory, const char* name,
                std::vector<uint8_t>* out) {
    return readFile(directory + "/" + name + info(backend).shaderExtension, out);
}
