#pragma once

#include "maths.h"

namespace sameframe {

// looks down its local -Z
struct Camera {
    Vec3 position = vec3(0.0f, 0.0f, 0.0f);
    Quat rotation = quat(0.0f, 0.0f, 0.0f, 1.0f);
    float fovY = radians(60.0f);
    float nearPlane = 0.1f;

    Vec3 right() const { return rotate(rotation, vec3(1.0f, 0.0f, 0.0f)); }
    Vec3 up() const { return rotate(rotation, vec3(0.0f, 1.0f, 0.0f)); }
    Vec3 forward() const { return rotate(rotation, vec3(0.0f, 0.0f, -1.0f)); }
};

struct CameraMatrices {
    Mat4 view;
    Mat4 proj;
    Mat4 viewProj;
};

CameraMatrices cameraMatrices(const Camera& camera, float aspect);

// positive yaw turns left, positive pitch looks up
struct YawPitch {
    float yaw = 0.0f;
    float pitch = 0.0f;
};

Quat toRotation(YawPitch angles);
YawPitch toYawPitch(Quat rotation);  // drops any roll

void lookAt(Camera& camera, Vec3 target);

}
