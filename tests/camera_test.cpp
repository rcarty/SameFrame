#include "camera.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <limits>
#include <string>
#include <system_error>

#include "camera_controllers.h"
#include "camera_preset.h"

namespace sf = sameframe;

namespace {

int failures = 0;

void check(bool ok, const char* what, int line) {
    if (ok) return;
    std::fprintf(stderr, "camera_test.cpp:%d: %s\n", line, what);
    ++failures;
}

#define CHECK(x) check((x), #x, __LINE__)

bool near(float a, float b, float eps = 1e-4f) { return std::abs(a - b) <= eps; }
bool near(sf::Vec3 a, sf::Vec3 b, float eps = 1e-4f) { return sf::length(a - b) <= eps; }

bool same(const sf::Camera& a, const sf::Camera& b) {
    return a.position == b.position && a.rotation.X == b.rotation.X &&
           a.rotation.Y == b.rotation.Y && a.rotation.Z == b.rotation.Z &&
           a.rotation.W == b.rotation.W && a.fovY == b.fovY && a.nearPlane == b.nearPlane;
}

sf::Vec3 project(const sf::Camera& camera, float aspect, sf::Vec3 point) {
    const sf::Vec4 clip = sf::cameraMatrices(camera, aspect).viewProj * sf::vec4(point, 1.0f);
    return clip.XYZ / clip.W;
}

sf::Camera angledCamera() {
    sf::Camera camera;
    camera.position = sf::vec3(3.0f, 2.0f, 5.0f);
    camera.rotation = sf::toRotation({0.7f, -0.4f});
    return camera;
}

void testMaths() {
    CHECK(near(sf::cross(sf::vec3(1, 0, 0), sf::vec3(0, 1, 0)), sf::vec3(0, 0, 1)));
    const sf::Quat quarter = sf::axisAngle(sf::vec3(0, 1, 0), sf::radians(90.0f));
    CHECK(near(sf::rotate(quarter, sf::vec3(0, 0, -1)), sf::vec3(-1, 0, 0)));
    CHECK(near((sf::toMat4(quarter) * sf::vec4(sf::vec3(0, 0, -1), 0.0f)).XYZ, sf::vec3(-1, 0, 0)));

    // translation sits in the last four floats when column-major
    float raw[16];
    const sf::Mat4 moved = sf::translation(sf::vec3(1, 2, 3));
    static_assert(sizeof(moved) == sizeof(raw));
    std::memcpy(raw, &moved, sizeof(raw));
    CHECK(raw[12] == 1.0f && raw[13] == 2.0f && raw[14] == 3.0f && raw[15] == 1.0f);
}

void testProjection() {
    sf::Camera camera;
    camera.fovY = sf::radians(90.0f);
    camera.nearPlane = 0.5f;
    CHECK(near(project(camera, 1.0f, sf::vec3(0, 0, -0.5f)).Z, 1.0f));
    CHECK(near(project(camera, 1.0f, sf::vec3(0, 0, -5.0f)).Z, 0.1f));
    const float farDepth = project(camera, 1.0f, sf::vec3(0, 0, -1e6f)).Z;
    CHECK(farDepth > 0.0f && farDepth < 1e-5f);

    // top right of a 2:1 view
    const sf::Vec3 corner = project(camera, 2.0f, sf::vec3(20, 10, -10));
    CHECK(near(corner.X, 1.0f) && near(corner.Y, 1.0f));

    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(near(project(camera, nan, sf::vec3(1, 1, -1)).X, 1.0f));
    CHECK(near(project(camera, 0.0f, sf::vec3(1, 1, -1)).X, 1.0f));
}

void testView() {
    const sf::Camera camera = angledCamera();
    const sf::Mat4 view = sf::cameraMatrices(camera, 1.5f).view;
    CHECK(near((view * sf::vec4(camera.position, 1.0f)).XYZ, sf::vec3(0, 0, 0)));
    CHECK(near((view * sf::vec4(camera.right(), 0.0f)).XYZ, sf::vec3(1, 0, 0)));
    CHECK(near((view * sf::vec4(camera.up(), 0.0f)).XYZ, sf::vec3(0, 1, 0)));
    CHECK(near((view * sf::vec4(camera.forward(), 0.0f)).XYZ, sf::vec3(0, 0, -1)));

    // the library's own look-at should agree
    const sf::Mat4 expected = HMM_LookAt_RH(camera.position, camera.position + camera.forward(),
                                            sf::vec3(0.0f, 1.0f, 0.0f));
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) CHECK(near(view.Elements[c][r], expected.Elements[c][r]));
}

void testAngles() {
    for (int y = -17; y <= 17; ++y) {
        for (int p = -9; p <= 9; ++p) {
            const sf::YawPitch in{sf::radians(static_cast<float>(y * 10)),
                                  sf::radians(static_cast<float>(p * 10))};
            const sf::YawPitch out = sf::toYawPitch(sf::toRotation(in));
            CHECK(near(out.yaw, in.yaw, 1e-3f) && near(out.pitch, in.pitch, 1e-3f));
        }
    }

    sf::Camera camera = angledCamera();
    const sf::Vec3 targets[] = {sf::vec3(-4, 9, 1), sf::vec3(3, 9, 5), sf::vec3(3, -9, 5),
                                sf::vec3(3, 2, 50)};
    for (const sf::Vec3 target : targets) {
        sf::lookAt(camera, target);
        CHECK(near(camera.forward(), sf::normalize(target - camera.position)));
        CHECK(near(camera.right().Y, 0.0f));
    }
    const sf::Camera before = camera;
    sf::lookAt(camera, camera.position);
    CHECK(same(camera, before));
}

void testOrbit() {
    sf::Camera camera = angledCamera();
    sf::OrbitController orbit;
    const sf::Vec3 target = sf::vec3(1, 2, 3);
    orbit.focus(camera, target, 4.0f);
    CHECK(near(orbit.pivot(camera), target));

    const sf::Camera idle = camera;
    orbit.update(camera, {});
    CHECK(same(camera, idle));

    sf::OrbitInput drag;
    drag.rotate = sf::vec2(0.013f, 0.004f);
    for (int i = 0; i < 10000; ++i) {
        if (i % 100 == 0) drag.rotate.Y = -drag.rotate.Y;
        orbit.update(camera, drag);
    }
    CHECK(near(orbit.pivot(camera), target, 1e-2f));
    CHECK(near(sf::length(camera.position - target), 4.0f, 1e-2f));
    CHECK(near(sf::length(camera.rotation), 1.0f));

    // dragging right and down moves the near side of the scene right and down
    camera = sf::Camera();
    orbit.focus(camera, sf::vec3(0, 0, 0), 5.0f);
    const sf::Vec3 nearSide = sf::vec3(0, 0, 1);
    sf::OrbitInput small;
    small.rotate = sf::vec2(0.02f, 0.02f);
    orbit.update(camera, small);
    CHECK(project(camera, 1.0f, nearSide).X > 0.0f);
    CHECK(project(camera, 1.0f, nearSide).Y < 0.0f);

    // the pitch stops overhead and can come back
    sf::OrbitInput over;
    over.rotate = sf::vec2(0.0f, 3.0f);
    orbit.update(camera, over);
    CHECK(near(camera.forward(), sf::vec3(0, -1, 0)));
    over.rotate = sf::vec2(0.0f, -0.5f);
    orbit.update(camera, over);
    CHECK(near(camera.forward().Y, 0.0f, 1e-3f));

    // a panned point follows the cursor: a quarter of the height is 0.5 in clip space
    camera = sf::Camera();
    orbit.focus(camera, sf::vec3(0, 0, 0), 5.0f);
    sf::OrbitInput pan;
    pan.pan = sf::vec2(0.25f, 0.25f);
    orbit.update(camera, pan);
    const sf::Vec3 moved = project(camera, 1.0f, sf::vec3(0, 0, 0));
    CHECK(near(moved.X, 0.5f) && near(moved.Y, -0.5f));

    sf::OrbitInput zoom;
    zoom.zoom = 1.0f;
    const sf::Vec3 pivot = orbit.pivot(camera);
    orbit.update(camera, zoom);
    CHECK(orbit.distance < 5.0f && near(orbit.pivot(camera), pivot));
    zoom.zoom = 1000.0f;
    orbit.update(camera, zoom);
    CHECK(orbit.distance == orbit.minDistance);
    zoom.zoom = -1000.0f;
    orbit.update(camera, zoom);
    CHECK(orbit.distance == orbit.maxDistance);
}

void testFly() {
    sf::FlyController fly;
    fly.speed = 2.0f;
    sf::Camera camera;
    const sf::Camera idle = camera;
    fly.update(camera, {}, 1.0f);
    CHECK(same(camera, idle));

    sf::FlyInput input;
    input.move = sf::vec3(0, 0, 1);
    fly.update(camera, input, 0.5f);
    CHECK(near(camera.position, sf::vec3(0, 0, -1)));

    camera = sf::Camera();
    for (int i = 0; i < 100; ++i) fly.update(camera, input, 0.005f);
    CHECK(near(camera.position, sf::vec3(0, 0, -1)));

    camera = sf::Camera();
    input.boost = true;
    fly.update(camera, input, 0.5f);
    CHECK(near(camera.position, sf::vec3(0, 0, -4)));
    input.boost = false;

    camera = sf::Camera();
    input.move = sf::vec3(1, 0, 1);
    fly.update(camera, input, 1.0f);
    CHECK(near(sf::length(camera.position), 2.0f));

    // up is world up, even when looking down
    camera = sf::Camera();
    camera.rotation = sf::toRotation({0.0f, sf::radians(-60.0f)});
    input.move = sf::vec3(0, 0.5f, 0);
    fly.update(camera, input, 1.0f);
    CHECK(near(camera.position, sf::vec3(0, 1, 0)));

    camera = sf::Camera();
    input = {};
    input.look = sf::vec2(0.1f, 0.1f);
    fly.update(camera, input, 1.0f);
    CHECK(camera.forward().X > 0.0f && camera.forward().Y < 0.0f);

    input = {};
    input.speedSteps = 1.0f;
    fly.update(camera, input, 1.0f);
    CHECK(fly.speed > 2.0f);
    input.speedSteps = 1000.0f;
    fly.update(camera, input, 1.0f);
    CHECK(fly.speed == fly.maxSpeed);
}

std::string replaced(std::string text, const std::string& from, const std::string& to) {
    const size_t at = text.find(from);
    CHECK(at != std::string::npos);
    if (at != std::string::npos) text.replace(at, from.size(), to);
    return text;
}

void testPresets() {
    sf::CameraPreset preset;
    preset.camera = angledCamera();
    preset.camera.position = sf::vec3(0.1f, -1234.5678f, 1e-7f);
    preset.camera.nearPlane = 0.03f;
    preset.orbitDistance = 7.3f;
    const std::string text = sf::writePreset(preset);

    sf::CameraPreset loaded;
    CHECK(sf::readPreset(text, loaded));
    CHECK(same(loaded.camera, preset.camera) && loaded.orbitDistance == preset.orbitDistance);

    std::string crlf;
    for (const char c : text) crlf += c == '\n' ? std::string("\r\n") : std::string(1, c);
    CHECK(sf::readPreset(crlf, loaded));

    const std::string bad[] = {
        "",
        text.substr(0, text.size() / 2),
        text + "extra",
        replaced(text, "sameframe-camera 1", "sameframe-camera 2"),
        replaced(text, "position", "place"),
        replaced(text, "nearPlane 0", "nearPlane -0"),
        replaced(text, "fovY 1", "fovY 4"),
        replaced(text, "fovY 1", "fovY nan"),
        replaced(text, "rotation -0", "rotation 5"),
    };
    loaded = preset;
    int accepted = 0;
    for (const std::string& b : bad) accepted += sf::readPreset(b, loaded) ? 1 : 0;
    CHECK(accepted == 0);
    CHECK(same(loaded.camera, preset.camera));

    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "sameframe_camera_test.txt";
    loaded = {};
    CHECK(sf::savePreset(path, preset));
    CHECK(sf::loadPreset(path, loaded));
    CHECK(same(loaded.camera, preset.camera));
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    CHECK(!sf::loadPreset(path, loaded));
    CHECK(!sf::savePreset(path / "missing" / "file.txt", preset));
}

}

int main() {
    testMaths();
    testProjection();
    testView();
    testAngles();
    testOrbit();
    testFly();
    testPresets();
    if (failures == 0) std::puts("camera tests passed");
    return failures == 0 ? 0 : 1;
}
