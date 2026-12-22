#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "maths.h"
#include "sameframe/rhi.h"

struct SceneVertex {
    float position[3] = {};
    float normal[3] = {};
    float tangent[4] = {};  // w is 0 when the file has none
    float uv[2] = {};
};

// 8-bit RGBA, with each mip straight after the one before
struct SceneImage {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t mipCount = 0;
    bool srgb = false;
    std::vector<uint8_t> pixels;
};

struct SceneTexture {
    int image = -1;  // -1 means plain white
    int sampler = 0;
};

enum class AlphaMode : uint8_t { Opaque, Mask, Blend };

struct SceneMaterial {
    float baseColor[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    float emissive[3] = {};
    float metallic = 1.0f;
    float roughness = 1.0f;
    float normalScale = 0.0f;  // 0 means no normal map
    float occlusionStrength = 0.0f;
    float alphaCutoff = 0.5f;
    AlphaMode alphaMode = AlphaMode::Opaque;
    bool doubleSided = false;
    SceneTexture baseColorTexture;
    SceneTexture metallicRoughnessTexture;
    SceneTexture normalTexture;
    SceneTexture occlusionTexture;
    SceneTexture emissiveTexture;
};

struct SceneMesh {
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    int32_t baseVertex = 0;
    uint32_t material = 0;
    sameframe::Vec3 center;
};

struct SceneDraw {
    uint32_t mesh = 0;
    sameframe::Mat4 worldFromLocal;
};

struct Scene {
    std::vector<SceneVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<SceneImage> images;
    std::vector<sameframe::SamplerDesc> samplers;  // the first is the default
    std::vector<SceneMaterial> materials;          // the first is the default
    std::vector<SceneMesh> meshes;
    std::vector<SceneDraw> draws;
    sameframe::Vec3 boundsMin;
    sameframe::Vec3 boundsMax;
};

// reads .gltf and .glb, and puts anything it had to skip in messages
bool loadGltf(const std::string& path, Scene* out, std::string* messages);
