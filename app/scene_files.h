#pragma once

#include <string>
#include <vector>

struct SceneFile {
    std::string name;
    std::string path;  // empty for the one that comes with the app
};

// the scene that comes with the app, then the ones in this folder or one folder further in
std::vector<SceneFile> findScenes(const std::string& folder);
// the same, from the repo's scenes folder
std::vector<SceneFile> findScenes();

std::string sceneName(const std::string& path);
bool isSceneFile(const std::string& path);
bool isSameScene(const std::string& a, const std::string& b);
