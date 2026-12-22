#include "camera_preset.h"

#include <cmath>
#include <fstream>
#include <limits>
#include <locale>
#include <sstream>

namespace sameframe {
namespace {

constexpr int kVersion = 1;

bool expect(std::istream& in, const char* key) {
    std::string word;
    return in >> word && word == key;
}

bool isValid(const CameraPreset& p) {
    return std::abs(length(p.camera.rotation) - 1.0f) < 0.001f && p.camera.fovY > 0.0f &&
           p.camera.fovY < kPi && p.camera.nearPlane > 0.0f && p.orbitDistance > 0.0f;
}

}

std::string writePreset(const CameraPreset& preset) {
    const Camera& c = preset.camera;
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.precision(std::numeric_limits<float>::max_digits10);
    out << "sameframe-camera " << kVersion << '\n';
    out << "position " << c.position.X << ' ' << c.position.Y << ' ' << c.position.Z << '\n';
    out << "rotation " << c.rotation.X << ' ' << c.rotation.Y << ' ' << c.rotation.Z << ' '
        << c.rotation.W << '\n';
    out << "fovY " << c.fovY << '\n';
    out << "nearPlane " << c.nearPlane << '\n';
    out << "orbitDistance " << preset.orbitDistance << '\n';
    return out.str();
}

bool readPreset(const std::string& text, CameraPreset& preset) {
    std::istringstream in(text);
    in.imbue(std::locale::classic());

    int version = 0;
    if (!expect(in, "sameframe-camera") || !(in >> version) || version != kVersion) return false;

    CameraPreset p;
    Vec3& pos = p.camera.position;
    Quat& rot = p.camera.rotation;
    if (!expect(in, "position") || !(in >> pos.X >> pos.Y >> pos.Z)) return false;
    if (!expect(in, "rotation") || !(in >> rot.X >> rot.Y >> rot.Z >> rot.W)) return false;
    if (!expect(in, "fovY") || !(in >> p.camera.fovY)) return false;
    if (!expect(in, "nearPlane") || !(in >> p.camera.nearPlane)) return false;
    if (!expect(in, "orbitDistance") || !(in >> p.orbitDistance)) return false;
    if (!(in >> std::ws).eof() || !isValid(p)) return false;

    preset = p;
    return true;
}

bool savePreset(const std::filesystem::path& path, const CameraPreset& preset) {
    std::ofstream out(path, std::ios::binary);
    out << writePreset(preset);
    out.close();
    return !out.fail();
}

bool loadPreset(const std::filesystem::path& path, CameraPreset& preset) {
    const std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::ostringstream text;
    text << in.rdbuf();
    return readPreset(text.str(), preset);
}

}
