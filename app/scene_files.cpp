#include "scene_files.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <system_error>

#include "data_files.h"

namespace fs = std::filesystem;

namespace {

void addScenes(const fs::path& folder, bool goesDeeper, std::vector<SceneFile>* out) {
    std::error_code error;
    fs::directory_iterator item(folder, error);
    for (; !error && item != fs::directory_iterator(); item.increment(error)) {
        const std::string path = item->path().string();
        std::error_code ignored;
        if (item->is_directory(ignored)) {
            if (goesDeeper) addScenes(item->path(), false, out);
        } else if (isSceneFile(path)) {
            out->push_back({sceneName(path), path});
        }
    }
}

}

std::vector<SceneFile> findScenes(const std::string& folder) {
    std::vector<SceneFile> scenes;
    addScenes(folder, true, &scenes);
    std::sort(scenes.begin(), scenes.end(), [](const SceneFile& a, const SceneFile& b) {
        return a.name != b.name ? a.name < b.name : a.path < b.path;
    });
    scenes.insert(scenes.begin(), {sceneName(""), ""});
    return scenes;
}

std::vector<SceneFile> findScenes() { return findScenes(dataPath("scenes")); }

std::string sceneName(const std::string& path) {
    return path.empty() ? "Test scene" : fs::path(path).stem().string();
}

bool isSceneFile(const std::string& path) {
    std::string extension = fs::path(path).extension().string();
    for (char& c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return extension == ".gltf" || extension == ".glb";
}

bool isSameScene(const std::string& a, const std::string& b) {
    std::error_code error;
    return a == b || (!a.empty() && !b.empty() && fs::equivalent(a, b, error));
}
