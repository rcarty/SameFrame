#pragma once

#include "camera.h"

namespace sameframe {

// drags are fractions of the pane height, with y pointing down
struct OrbitInput {
    Vec2 rotate = vec2(0.0f, 0.0f);
    Vec2 pan = vec2(0.0f, 0.0f);
    float zoom = 0.0f;  // wheel steps, positive moves closer
};

// the pivot is always `distance` in front of the camera
struct OrbitController {
    float distance = 5.0f;
    float minDistance = 0.05f;
    float maxDistance = 10000.0f;
    float rotateSpeed = kPi;  // radians per pane height

    Vec3 pivot(const Camera& camera) const;
    void focus(Camera& camera, Vec3 target, float newDistance);
    void update(Camera& camera, const OrbitInput& input);
};

struct FlyInput {
    Vec2 look = vec2(0.0f, 0.0f);        // same units as an orbit drag
    Vec3 move = vec3(0.0f, 0.0f, 0.0f);  // right, world up, forward, each -1 to 1
    float speedSteps = 0.0f;             // wheel steps, positive is faster
    bool boost = false;
};

struct FlyController {
    float speed = 3.0f;  // metres per second
    float minSpeed = 0.01f;
    float maxSpeed = 1000.0f;
    float boostScale = 4.0f;
    float lookSpeed = kPi * 0.5f;  // radians per pane height

    void update(Camera& camera, const FlyInput& input, float seconds);
};

}
