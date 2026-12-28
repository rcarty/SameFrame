#include <algorithm>
#include <array>
#include <cstdio>

#include "gpu_driven_scene.h"
#include "meshlets.h"

namespace sf = sameframe;

namespace {

bool failed = false;

void check(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "failed: %s\n", what);
    failed = true;
}

using Triangle = std::array<uint32_t, 3>;

sf::Vec3 toVec3(const float (&v)[3]) { return sf::vec3(v[0], v[1], v[2]); }

sf::Vec3 positionOf(const RingScene& scene, uint32_t vertex) {
    return toVec3(scene.vertices[vertex].position);
}

Triangle triangleOf(const Meshlets& all, const Meshlet& meshlet, uint32_t index) {
    const uint32_t corners = all.triangles[meshlet.firstTriangle + index];
    Triangle triangle = {};
    for (uint32_t k = 0; k < 3; ++k) {
        const uint32_t corner = corners >> (8 * k) & 255;
        check(corner < meshlet.vertexCount, "corners are in the meshlet");
        triangle[k] = all.vertices[meshlet.firstVertex + corner];
    }
    return triangle;
}

// the sphere holds every point, and the cone every normal
void checkBounds(const RingScene& scene, const Meshlet& meshlet, const Triangle& triangle) {
    const sf::Vec3 a = positionOf(scene, triangle[0]);
    const sf::Vec3 b = positionOf(scene, triangle[1]);
    const sf::Vec3 c = positionOf(scene, triangle[2]);
    for (const sf::Vec3 point : {a, b, c}) {
        check(sf::length(point - toVec3(meshlet.center)) <= meshlet.radius, "points are in it");
    }
    if (meshlet.coneCutoff >= 1.0f) return;
    const sf::Vec3 normal = sf::normalize(sf::cross(b - a, c - a));
    const float toAxis = sf::dot(normal, toVec3(meshlet.coneAxis));
    check(toAxis * toAxis + meshlet.coneCutoff * meshlet.coneCutoff >= 0.999f, "normals fit");
}

constexpr float kSides[] = {-1.7f, 0.0f, 1.7f};

// nothing that faces the eye is culled
void checkCone(const RingScene& scene, const Meshlet& meshlet,
               const std::vector<Triangle>& triangles) {
    for (int i = 0; i < 27; ++i) {
        const sf::Vec3 eye = sf::vec3(kSides[i % 3], kSides[i / 3 % 3], kSides[i / 9]);
        const sf::Vec3 away = toVec3(meshlet.center) - eye;
        const float limit = meshlet.coneCutoff * sf::length(away) + meshlet.radius;
        if (sf::dot(away, toVec3(meshlet.coneAxis)) < limit) continue;
        for (const Triangle& triangle : triangles) {
            const sf::Vec3 a = positionOf(scene, triangle[0]);
            const sf::Vec3 normal =
                sf::cross(positionOf(scene, triangle[1]) - a, positionOf(scene, triangle[2]) - a);
            check(sf::dot(normal, eye - a) <= 0.0f, "culled triangles face away");
        }
    }
}

void testMesh(const RingScene& scene, const RingMesh& mesh, const RingMeshlets& range) {
    std::vector<Triangle> expected;
    for (uint32_t i = 0; i < mesh.indexCount; i += 3) {
        Triangle triangle = {};
        for (uint32_t k = 0; k < 3; ++k) {
            triangle[k] =
                scene.indices[mesh.firstIndex + i + k] + static_cast<uint32_t>(mesh.baseVertex);
        }
        expected.push_back(triangle);
    }
    std::vector<Triangle> found;
    for (uint32_t i = 0; i < range.count; ++i) {
        const Meshlet& meshlet = scene.meshlets.meshlets[range.first + i];
        check(meshlet.vertexCount <= kMeshletVertices, "not too many vertices");
        check(meshlet.triangleCount <= kMeshletTriangles, "not too many triangles");
        check(meshlet.triangleCount > 0, "none are empty");
        std::vector<Triangle> triangles;
        for (uint32_t t = 0; t < meshlet.triangleCount; ++t) {
            triangles.push_back(triangleOf(scene.meshlets, meshlet, t));
            checkBounds(scene, meshlet, triangles.back());
        }
        checkCone(scene, meshlet, triangles);
        found.insert(found.end(), triangles.begin(), triangles.end());
    }
    check(found == expected, "every triangle is there once, in order");
}

}

int main() {
    const auto scene = makeRingScene(100);
    check(scene->meshletsOf.size() == scene->meshes.size(), "every mesh has meshlets");
    for (size_t i = 0; i < scene->meshes.size(); ++i) {
        testMesh(*scene, scene->meshes[i], scene->meshletsOf[i]);
    }
    const auto& meshlets = scene->meshlets.meshlets;
    const auto cones = std::count_if(meshlets.begin(), meshlets.end(), [](const Meshlet& meshlet) {
        return meshlet.coneCutoff < 1.0f;
    });
    check(cones * 2 > static_cast<std::ptrdiff_t>(meshlets.size()), "most can be culled");
    std::printf("%u meshlets, %u with a cone\n", static_cast<unsigned>(meshlets.size()),
                static_cast<unsigned>(cones));
    return failed ? 1 : 0;
}
