#include "data_files.h"

#include <SDL3/SDL_filesystem.h>

namespace {

std::string downloadedData() {
    const char* folder = SDL_GetBasePath();
    if (!folder) return {};
    const std::string data = std::string(folder) + "data/";
    return SDL_GetPathInfo((data + "shaders").c_str(), nullptr) ? data : std::string();
}

const std::string& download() {
    static const std::string data = downloadedData();
    return data;
}

}

std::string dataPath(const std::string& name) {
    return (download().empty() ? SAMEFRAME_DATA_DIR "/" : download()) + name;
}

std::string builtShaderPath() {
    return download().empty() ? SAMEFRAME_BUILT_SHADER_DIR : download() + "built_shaders";
}
