#include "shadow_cascades.h"

#include <algorithm>
#include <cmath>

namespace sf = sameframe;

namespace {

// room for blending into the next cascade
constexpr float kMargin = 1.15f;

SceneSphere sliceSphere(const sf::Camera& camera, float aspect, float start, float end) {
    const float up = std::tan(camera.fovY * 0.5f);
    const float corner2 = up * up * (1.0f + aspect * aspect);
    const float along = std::min((start + end) * 0.5f * (1.0f + corner2), end);
    SceneSphere sphere;
    sphere.center = camera.position + camera.forward() * along;
    sphere.radius = std::sqrt((end - along) * (end - along) + end * end * corner2);
    return sphere;
}

}

std::array<Cascade, kCascades> fitCascades(const sf::Camera& camera, float aspect, sf::Vec3 light,
                                           const SceneSphere& scene) {
    const sf::Vec3 axis =
        std::abs(light.Y) > 0.99f ? sf::vec3(1.0f, 0.0f, 0.0f) : sf::vec3(0.0f, 1.0f, 0.0f);
    const sf::Vec3 right = sf::normalize(sf::cross(axis, light));
    const sf::Vec3 up = sf::cross(light, right);

    // the furthest anything can be, in steps so that moving the camera rarely changes it
    const float distance = sf::length(scene.center - camera.position) + scene.radius;
    const float end = std::exp2(std::ceil(std::log2(distance) * 4.0f) / 4.0f);
    std::array<Cascade, kCascades> result;
    float start = 0.0f;
    for (size_t i = 0; i < kCascades; ++i) {
        const float split = end * std::pow(0.3f, static_cast<float>(kCascades - 1 - i));
        SceneSphere sphere = sliceSphere(camera, aspect, start, split);
        if (sphere.radius >= scene.radius) sphere = scene;
        start = split;

        const float radius = sphere.radius * kMargin;
        const float texel = 2.0f * radius / static_cast<float>(kShadowSize);
        // whole steps, so edges don't crawl as the camera moves
        const float x = std::floor(sf::dot(right, sphere.center) / texel) * texel;
        const float y = std::floor(sf::dot(up, sphere.center) / texel) * texel;
        const float deepest = sf::dot(light, scene.center) - scene.radius;
        sf::Mat4& m = result[i].clipFromWorld;
        m = HMM_M4();
        for (int c = 0; c < 3; ++c) {
            m.Elements[c][0] = right.Elements[c] / radius;
            m.Elements[c][1] = up.Elements[c] / radius;
            m.Elements[c][2] = light.Elements[c] / (2.0f * scene.radius);
        }
        m.Elements[3][0] = -x / radius;
        m.Elements[3][1] = -y / radius;
        m.Elements[3][2] = -deepest / (2.0f * scene.radius);
        m.Elements[3][3] = 1.0f;
        result[i].texel = texel;
    }
    return result;
}
