#include "camera_controllers.h"

#include <algorithm>
#include <cmath>

namespace sameframe {
namespace {

constexpr float kWheelScale = 1.1f;

bool isZero(Vec2 v) { return v.X == 0.0f && v.Y == 0.0f; }

void turn(Camera& camera, Vec2 drag, float speed) {
    if (isZero(drag)) return;
    YawPitch angles = toYawPitch(camera.rotation);
    angles.yaw -= drag.X * speed;
    angles.pitch = std::clamp(angles.pitch - drag.Y * speed, -kPi * 0.5f, kPi * 0.5f);
    camera.rotation = toRotation(angles);
}

}

Vec3 OrbitController::pivot(const Camera& camera) const {
    return camera.position + camera.forward() * distance;
}

void OrbitController::focus(Camera& camera, Vec3 target, float newDistance) {
    distance = std::clamp(newDistance, minDistance, maxDistance);
    camera.position = target - camera.forward() * distance;
}

void OrbitController::update(Camera& camera, const OrbitInput& input) {
    // unchanged input must leave the camera bit-exact
    if (isZero(input.rotate) && isZero(input.pan) && input.zoom == 0.0f) return;

    Vec3 target = pivot(camera);
    turn(camera, input.rotate, rotateSpeed);

    const float viewHeight = 2.0f * distance * std::tan(camera.fovY * 0.5f);
    target -= camera.right() * (input.pan.X * viewHeight);
    target += camera.up() * (input.pan.Y * viewHeight);

    focus(camera, target, distance * std::pow(kWheelScale, -input.zoom));
}

void FlyController::update(Camera& camera, const FlyInput& input, float seconds) {
    turn(camera, input.look, lookSpeed);
    speed = std::clamp(speed * std::pow(kWheelScale, input.speedSteps), minSpeed, maxSpeed);

    const float amount = length(input.move);
    if (amount == 0.0f) return;
    const Vec3 move = input.move / std::max(amount, 1.0f);  // diagonals aren't faster
    const float metres = speed * (input.boost ? boostScale : 1.0f) * seconds;
    camera.position += camera.right() * (move.X * metres);
    camera.position += vec3(0.0f, move.Y * metres, 0.0f);
    camera.position += camera.forward() * (move.Z * metres);
}

}
