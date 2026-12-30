#include "gpu_culling.h"

#include <cmath>

namespace sf = sameframe;

CullingView cullingView(const sf::Camera& camera, uint32_t width, uint32_t height, float seconds) {
    const float aspect = static_cast<float>(width) / static_cast<float>(height);
    const sf::CameraMatrices matrices = sf::cameraMatrices(camera, aspect);
    const float x = matrices.proj.Elements[0][0];
    const float y = matrices.proj.Elements[1][1];
    CullingView view;
    view.clipFromWorld = matrices.viewProj;
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 4; ++column) {
            view.rows[row].Elements[column] = matrices.view.Elements[column][row];
        }
    }
    view.eye = sf::vec4(camera.position, seconds);
    view.sides[0] = x / std::sqrt(1.0f + x * x);
    view.sides[1] = 1.0f / std::sqrt(1.0f + x * x);
    view.sides[2] = y / std::sqrt(1.0f + y * y);
    view.sides[3] = 1.0f / std::sqrt(1.0f + y * y);
    view.projection[0] = x;
    view.projection[1] = y;
    view.projection[2] = camera.nearPlane;
    view.projection[3] = y * static_cast<float>(height) * 0.5f;
    return view;
}
