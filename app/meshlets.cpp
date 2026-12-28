#include "meshlets.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace sf = sameframe;

namespace {

void setBounds(const std::vector<sf::Vec3>& positions, uint32_t baseVertex, const Meshlets& all,
               Meshlet* meshlet) {
    const auto position = [&](uint32_t corner) {
        return positions[all.vertices[meshlet->firstVertex + corner] - baseVertex];
    };
    sf::Vec3 low = position(0);
    sf::Vec3 high = low;
    for (uint32_t i = 1; i < meshlet->vertexCount; ++i) {
        for (int axis = 0; axis < 3; ++axis) {
            low.Elements[axis] = std::min(low.Elements[axis], position(i).Elements[axis]);
            high.Elements[axis] = std::max(high.Elements[axis], position(i).Elements[axis]);
        }
    }
    const sf::Vec3 center = (low + high) * 0.5f;
    float radius = 0.0f;
    for (uint32_t i = 0; i < meshlet->vertexCount; ++i) {
        radius = std::max(radius, sf::length(position(i) - center));
    }

    std::vector<sf::Vec3> normals;
    sf::Vec3 sum = sf::vec3(0.0f, 0.0f, 0.0f);
    for (uint32_t i = 0; i < meshlet->triangleCount; ++i) {
        const uint32_t corners = all.triangles[meshlet->firstTriangle + i];
        const sf::Vec3 a = position(corners & 255);
        const sf::Vec3 normal =
            sf::cross(position(corners >> 8 & 255) - a, position(corners >> 16) - a);
        const float size = sf::length(normal);
        // one with no area is never drawn
        if (size <= 0.0f) continue;
        normals.push_back(normal * (1.0f / size));
        sum = sum + normals.back();
    }
    const float size = sf::length(sum);
    const sf::Vec3 axis = size > 0.0f ? sum * (1.0f / size) : sf::vec3(0.0f, 0.0f, 1.0f);
    float widest = 1.0f;
    for (const sf::Vec3 normal : normals) widest = std::min(widest, sf::dot(normal, axis));
    std::copy(std::begin(center.Elements), std::end(center.Elements), meshlet->center);
    std::copy(std::begin(axis.Elements), std::end(axis.Elements), meshlet->coneAxis);
    // a little extra to cover rounding
    meshlet->radius = radius * 1.0001f;
    constexpr float kTooWide = 0.1f;
    meshlet->coneCutoff =
        widest > kTooWide ? std::min(std::sqrt(1.0f - widest * widest) + 0.0001f, 1.0f) : 1.0f;
}

}

void addMeshlets(const std::vector<sf::Vec3>& positions, const std::vector<uint32_t>& indices,
                 uint32_t baseVertex, Meshlets* out) {
    constexpr uint32_t kUnused = UINT32_MAX;
    std::vector<uint32_t> places(positions.size(), kUnused);
    Meshlet next;
    const auto start = [&] {
        next = {};
        next.firstVertex = static_cast<uint32_t>(out->vertices.size());
        next.firstTriangle = static_cast<uint32_t>(out->triangles.size());
    };
    const auto finish = [&] {
        if (next.triangleCount == 0) return;
        for (uint32_t i = 0; i < next.vertexCount; ++i) {
            places[out->vertices[next.firstVertex + i] - baseVertex] = kUnused;
        }
        setBounds(positions, baseVertex, *out, &next);
        out->meshlets.push_back(next);
    };
    start();
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
        uint32_t added = 0;
        for (size_t k = 0; k < 3; ++k) added += places[indices[i + k]] == kUnused ? 1 : 0;
        if (next.triangleCount == kMeshletTriangles ||
            next.vertexCount + added > kMeshletVertices) {
            finish();
            start();
        }
        uint32_t corners = 0;
        for (size_t k = 0; k < 3; ++k) {
            uint32_t& place = places[indices[i + k]];
            if (place == kUnused) {
                place = next.vertexCount++;
                out->vertices.push_back(baseVertex + indices[i + k]);
            }
            corners |= place << (8 * k);
        }
        out->triangles.push_back(corners);
        ++next.triangleCount;
    }
    finish();
}
