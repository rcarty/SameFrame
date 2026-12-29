#pragma once

#include <cstdint>
#include <vector>

#include "maths.h"

constexpr uint32_t kClusterVertices = 64;
constexpr uint32_t kClusterTriangles = 96;
constexpr uint32_t kMaxClusterLevels = 16;

struct LodSphere {
    float center[3] = {};
    float radius = 0.0f;
};

// a small piece of a mesh at one level of detail, drawn when its own error is small enough and its
// parent's isn't. matches Cluster in mini_nanite_common.slang
struct Cluster {
    LodSphere bounds;
    float coneAxis[3] = {};
    float coneCutoff = 1.0f;
    // every cluster made from the same group shares these, so they all switch together
    LodSphere lodSphere;
    LodSphere parentSphere;
    float error = 0.0f;
    float parentError = 0.0f;
    float longestEdge = 0.0f;
    uint32_t firstVertex = 0;
    uint32_t firstTriangle = 0;
    uint32_t vertexCount = 0;
    uint32_t triangleCount = 0;
    uint32_t level = 0;
};
static_assert(sizeof(Cluster) == 96);

// the clusters that were made together, and the range of errors where any of them can be drawn
struct ClusterLevel {
    uint32_t first = 0;
    uint32_t count = 0;
    float leastError = 0.0f;
    float mostParentError = 0.0f;
};

struct ClusterLods {
    std::vector<Cluster> clusters;
    std::vector<uint32_t> vertices;   // which of the mesh's vertices each one uses
    std::vector<uint32_t> triangles;  // three corners in the cluster, in 8 bits each
    std::vector<ClusterLevel> levels;
    float lodRadius = 0.0f;  // around the origin, and holds every lodSphere and parentSphere
};

// joins clusters into groups, halves their triangles and splits them again, until one is left
// no two vertices can share a position, or there would be cracks between them
ClusterLods makeClusterLods(const std::vector<sameframe::Vec3>& positions,
                            const std::vector<sameframe::Vec3>& normals,
                            const std::vector<uint32_t>& indices);
