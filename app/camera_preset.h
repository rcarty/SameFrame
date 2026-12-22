#pragma once

#include <filesystem>
#include <string>

#include "camera.h"

namespace sameframe {

struct CameraPreset {
    Camera camera;
    float orbitDistance = 5.0f;
};

// floats survive a round trip exactly
std::string writePreset(const CameraPreset& preset);

// on failure these return false and leave `preset` alone
bool readPreset(const std::string& text, CameraPreset& preset);
bool savePreset(const std::filesystem::path& path, const CameraPreset& preset);
bool loadPreset(const std::filesystem::path& path, CameraPreset& preset);

}
