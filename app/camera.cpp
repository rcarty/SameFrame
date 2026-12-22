#include "camera.h"

#include <cmath>

namespace sameframe {

CameraMatrices cameraMatrices(const Camera& camera, float aspect) {
    if (!std::isfinite(aspect) || aspect <= 0.0f) aspect = 1.0f;  // minimised window

    CameraMatrices m;
    m.view = toMat4(conjugate(camera.rotation)) * translation(-camera.position);
    m.proj = perspectiveReversedZ(camera.fovY, aspect, camera.nearPlane);
    m.viewProj = m.proj * m.view;
    return m;
}

Quat toRotation(YawPitch angles) {
    return axisAngle(vec3(0.0f, 1.0f, 0.0f), angles.yaw) *
           axisAngle(vec3(1.0f, 0.0f, 0.0f), angles.pitch);
}

YawPitch toYawPitch(Quat rotation) {
    const Vec3 forward = rotate(rotation, vec3(0.0f, 0.0f, -1.0f));
    const float flat = std::hypot(forward.X, forward.Z);

    YawPitch angles;
    angles.pitch = std::atan2(forward.Y, flat);
    if (flat > 0.01f) {
        angles.yaw = std::atan2(-forward.X, -forward.Z);
    } else {
        // forward has no heading when looking straight up or down
        const Vec3 right = rotate(rotation, vec3(1.0f, 0.0f, 0.0f));
        angles.yaw = std::atan2(-right.Z, right.X);
    }
    return angles;
}

void lookAt(Camera& camera, Vec3 target) {
    const Vec3 to = target - camera.position;
    const float flat = std::hypot(to.X, to.Z);
    if (flat == 0.0f && to.Y == 0.0f) return;

    YawPitch angles;
    angles.pitch = std::atan2(to.Y, flat);
    angles.yaw = flat > 0.0f ? std::atan2(-to.X, -to.Z) : toYawPitch(camera.rotation).yaw;
    camera.rotation = toRotation(angles);
}

}
