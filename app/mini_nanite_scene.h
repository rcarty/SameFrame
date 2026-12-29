#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "cluster_lods.h"
#include "maths.h"

constexpr uint32_t kSculptures = 4;

// these match mini_nanite_common.slang
struct SculptureVertex {
    int16_t position[3] = {};  // over 32767
    uint16_t light = 0;        // how much of the sky it can see, over 65535
    int16_t normal[2] = {};    // packed as an octahedron
};
static_assert(sizeof(SculptureVertex) == 12);

struct Sculpture {
    uint32_t levelCount = 0;
    float lodRadius = 0.0f;
    uint32_t triangleCount = 0;  // at the finest level
    uint32_t padding = 0;
    ClusterLevel levels[kMaxClusterLevels];
};
static_assert(sizeof(Sculpture) == 272);

struct SculptureInstance {
    float center[3] = {};
    float radius = 0.0f;
    float axis[2] = {};
    float turn = 0.0f;
    float turnsPerSecond = 0.0f;
    uint32_t mesh = 0;
    uint32_t material = 0;
    float shade = 0.0f;
    uint32_t padding = 0;
};
static_assert(sizeof(SculptureInstance) == 48);

// a closed surface that fits in a sphere with a radius of 1
struct SculptureMesh {
    std::vector<sameframe::Vec3> positions;
    std::vector<sameframe::Vec3> normals;
    std::vector<float> light;
    std::vector<uint32_t> indices;
};

struct NaniteScene {
    std::vector<Sculpture> sculptures;
    std::vector<Cluster> clusters;
    std::vector<SculptureVertex> vertices;  // for each cluster in turn
    std::vector<uint32_t> triangles;
    std::vector<SculptureInstance> instances;
    uint64_t triangleCount = 0;  // if every instance was at its finest
    uint32_t detail = 0;
};

// detail is how many vertices go around the thin way, and it has about 20 * detail^2 triangles
SculptureMesh makeSculpture(uint32_t index, uint32_t detail);

// always the same for the same count and detail
std::shared_ptr<const NaniteScene> makeNaniteScene(uint32_t instanceCount, uint32_t detail);
