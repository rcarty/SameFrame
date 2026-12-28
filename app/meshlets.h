#pragma once

#include <cstdint>
#include <vector>

#include "maths.h"

constexpr uint32_t kMeshletVertices = 64;
constexpr uint32_t kMeshletTriangles = 64;

// a small piece of a mesh, with a sphere around it and a cone around its normals
struct Meshlet {
    float center[3] = {};
    float radius = 0.0f;
    float coneAxis[3] = {};
    float coneCutoff = 1.0f;  // 1 if it faces too many ways to ever be culled
    uint32_t firstVertex = 0;
    uint32_t vertexCount = 0;
    uint32_t firstTriangle = 0;
    uint32_t triangleCount = 0;
};
static_assert(sizeof(Meshlet) == 48);

struct Meshlets {
    std::vector<Meshlet> meshlets;
    std::vector<uint32_t> vertices;   // which of the mesh's vertices each one uses
    std::vector<uint32_t> triangles;  // three corners in the meshlet, in 8 bits each
};

// keeps the triangles in order, so ones that are close together should be next to each other
// adds to the end of out, and baseVertex is added to every index
void addMeshlets(const std::vector<sameframe::Vec3>& positions,
                 const std::vector<uint32_t>& indices, uint32_t baseVertex, Meshlets* out);
