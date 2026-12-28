#pragma once

#include <cstdint>
#include <memory>
#include <vector>

#include "meshlets.h"

constexpr uint32_t kRingMeshes = 9;  // eight rocks, then the planet
constexpr uint32_t kRingLods = 5;
constexpr uint32_t kRingBands = 64;
constexpr uint32_t kRingMaterials = 64;
constexpr uint32_t kRingTextureSize = 256;

struct RingVertex {
    float position[3] = {};
    float normal[3] = {};
};

// this and RingMesh match gpu_driven_common.slang and gpu_driven_cull.slang
struct RingObject {
    float center[3] = {};
    float radius = 0.0f;
    float axis[2] = {};
    float turn = 0.0f;
    float turnsPerSecond = 0.0f;
    uint32_t mesh = 0;
    uint32_t material = 0;
    uint32_t band = 0;
    float shade = 0.0f;  // 0 for the planet
};
static_assert(sizeof(RingObject) == 48);

struct RingMesh {
    uint32_t indexCount = 0;
    uint32_t firstIndex = 0;
    int32_t baseVertex = 0;
    uint32_t firstInstance = 0;  // room for every object with this mesh
};

// which of the scene's meshlets a mesh has
struct RingMeshlets {
    uint32_t first = 0;
    uint32_t count = 0;
};

struct RingTexture {
    std::vector<uint8_t> pixels;  // sRGB colour with height in alpha, one mip after another
    float tint[4] = {1.0f, 1.0f, 1.0f, 1.0f};
};

struct RingScene {
    std::vector<RingVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<RingMesh> meshes;  // kRingLods for each mesh, finest first
    Meshlets meshlets;
    std::vector<RingMeshlets> meshletsOf;  // for each of the meshes
    std::vector<RingObject> objects;
    std::vector<RingTexture> textures;
    uint32_t mipCount = 0;
    uint32_t instanceRoom = 0;
    float bandTurnsPerSecond[kRingBands] = {};
};

// a planet with a ring of rocks, always the same for the same count
std::shared_ptr<const RingScene> makeRingScene(uint32_t objectCount);
