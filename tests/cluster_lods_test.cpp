#include "cluster_lods.h"

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <map>
#include <utility>

#include "mini_nanite_scene.h"

namespace sf = sameframe;

namespace {

constexpr uint32_t kDetail = 48;

bool failed = false;

void check(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "failed: %s\n", what);
    failed = true;
}

sf::Vec3 centerOf(const LodSphere& sphere) {
    return sf::vec3(sphere.center[0], sphere.center[1], sphere.center[2]);
}

// like lodError() in mini_nanite_common.slang
float errorFrom(sf::Vec3 eye, const LodSphere& sphere, float error) {
    if (error == FLT_MAX) return FLT_MAX;
    return error / std::max(sf::length(centerOf(sphere) - eye) - sphere.radius, 0.01f);
}

void checkCluster(const SculptureMesh& mesh, const ClusterLods& lods, const Cluster& cluster) {
    check(cluster.vertexCount <= kClusterVertices, "not too many vertices");
    check(cluster.triangleCount > 0 && cluster.triangleCount <= kClusterTriangles,
          "the right number of triangles");
    check(cluster.parentError >= cluster.error, "parents aren't better than their children");
    if (cluster.parentError != FLT_MAX) {
        const float apart =
            sf::length(centerOf(cluster.lodSphere) - centerOf(cluster.parentSphere));
        check(apart + cluster.lodSphere.radius <= cluster.parentSphere.radius * 1.001f,
              "parents hold their children");
    }
    for (uint32_t i = 0; i < cluster.vertexCount; ++i) {
        const sf::Vec3 point = mesh.positions[lods.vertices[cluster.firstVertex + i]];
        check(sf::length(point - centerOf(cluster.bounds)) <= cluster.bounds.radius,
              "points are in the sphere");
    }
}

// picks clusters like the GPU does, and checks that every edge meets exactly one other
size_t checkCracks(const ClusterLods& lods, sf::Vec3 eye, float limit) {
    std::map<std::pair<uint32_t, uint32_t>, int> edges;
    size_t triangles = 0;
    for (const Cluster& cluster : lods.clusters) {
        if (errorFrom(eye, cluster.lodSphere, cluster.error) > limit) continue;
        if (errorFrom(eye, cluster.parentSphere, cluster.parentError) <= limit) continue;
        triangles += cluster.triangleCount;
        for (uint32_t i = 0; i < cluster.triangleCount; ++i) {
            const uint32_t corners = lods.triangles[cluster.firstTriangle + i];
            uint32_t vertices[3] = {};
            for (uint32_t k = 0; k < 3; ++k) {
                vertices[k] = lods.vertices[cluster.firstVertex + (corners >> (8 * k) & 255)];
            }
            for (uint32_t k = 0; k < 3; ++k) {
                const uint32_t a = vertices[k];
                const uint32_t b = vertices[(k + 1) % 3];
                edges[{std::min(a, b), std::max(a, b)}] += a < b ? 1 : -1;
            }
        }
    }
    const bool closed =
        std::all_of(edges.begin(), edges.end(), [](const auto& edge) { return edge.second == 0; });
    check(closed, "there are no cracks");
    return triangles;
}

void checkSculpture(uint32_t index) {
    const SculptureMesh mesh = makeSculpture(index, kDetail);
    const ClusterLods lods = makeClusterLods(mesh.positions, mesh.normals, mesh.indices);
    for (const Cluster& cluster : lods.clusters) checkCluster(mesh, lods, cluster);
    std::printf("sculpture %u, %u levels:", index, static_cast<unsigned>(lods.levels.size()));
    for (const ClusterLevel& level : lods.levels) std::printf(" %u", level.count);
    std::printf("\n");

    const size_t most = mesh.indices.size() / 3;
    check(checkCracks(lods, sf::vec3(0.0f, 0.0f, 3.0f), 0.0f) == most, "no error means everything");
    size_t before = most;
    for (const float limit : {0.0001f, 0.0003f, 0.001f, 0.003f, 0.01f, 0.03f, 0.1f}) {
        const size_t triangles = checkCracks(lods, sf::vec3(0.0f, 0.4f, 4.0f), limit);
        check(triangles > 0 && triangles <= before, "more error means fewer triangles");
        std::printf("  error %.4f: %u triangles\n", limit, static_cast<unsigned>(triangles));
        before = triangles;
    }
    check(before * 20 < most, "far away ones are simple");
}

}

int main() {
    for (uint32_t i = 0; i < kSculptures; ++i) checkSculpture(i);
    return failed ? 1 : 0;
}
