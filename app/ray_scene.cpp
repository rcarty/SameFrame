#include "ray_scene.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "gpu_upload.h"

namespace sf = sameframe;

namespace {

// matches RayMesh in gltf.slang
struct RayMesh {
    uint64_t baseColor = 0;
    uint64_t baseColorSampler = 0;
    uint32_t firstIndex = 0;
    int32_t baseVertex = 0;
    float alpha = 1.0f;
    float alphaCutoff = 0.0f;
};
static_assert(sizeof(RayMesh) == 32 && sizeof(SceneVertex) - sizeof(SceneVertex::uv) == 40 &&
              sizeof(SceneVertex) == 48);

bool castsShadow(const Scene& scene, const SceneDraw& draw) {
    return scene.materials[scene.meshes[draw.mesh].material].alphaMode != AlphaMode::Blend;
}

sf::AccelInstance instanceOf(const Scene& scene, const SceneDraw& draw,
                             sf::AccelStructHandle bottomLevel) {
    sf::AccelInstance instance;
    instance.bottomLevel = bottomLevel;
    instance.id = draw.mesh;
    instance.doubleSided = scene.materials[scene.meshes[draw.mesh].material].doubleSided;
    for (size_t i = 0; i < 12; ++i) {
        instance.worldFromLocal[i] = draw.worldFromLocal.Elements[i % 4][i / 4];
    }
    return instance;
}

}

bool RayScene::isSupported(const sf::Device& device) {
    const sf::Feature features = device.caps().features;
    return sf::hasAny(features, sf::Feature::RayQuery) &&
           sf::hasAny(features, sf::Feature::Bindless);
}

sf::Result RayScene::init(sf::Device& device, const Scene& scene, const Source& source) {
    vertices_ = source.vertices;
    indices_ = source.indices;
    sf::Result result = uploadMeshes(device, scene, source);
    if (result == sf::Result::Ok) result = createAccelStructs(device, scene);
    return result == sf::Result::Ok ? build(device, scene) : result;
}

sf::Result RayScene::uploadMeshes(sf::Device& device, const Scene& scene, const Source& source) {
    std::vector<RayMesh> meshes;
    for (const SceneMesh& mesh : scene.meshes) {
        const SceneMaterial& material = scene.materials[mesh.material];
        const SceneTexture& texture = material.baseColorTexture;
        const size_t image =
            texture.image < 0 ? source.images.size() - 1 : static_cast<size_t>(texture.image);
        RayMesh& out = meshes.emplace_back();
        out.baseColor = device.bindlessIndex(source.images[image], false).value;
        out.baseColorSampler =
            device.bindlessIndex(source.samplers[static_cast<size_t>(texture.sampler)]).value;
        out.firstIndex = mesh.firstIndex;
        out.baseVertex = mesh.baseVertex;
        out.alpha = material.baseColor[3];
        out.alphaCutoff = material.alphaCutoff;
    }
    sf::BufferDesc desc;
    desc.name = "ray meshes";
    desc.size = meshes.size() * sizeof(RayMesh);
    desc.usage = sf::BufferUsage::Storage | sf::BufferUsage::CopyDst;
    const sf::Result result = device.createBuffer(desc, &meshes_);
    if (result != sf::Result::Ok) return result;
    GpuUpload upload(device);
    upload.buffer(meshes_, meshes.data(), desc.size, sf::Access::GraphicsRead);
    return upload.finish();
}

sf::Result RayScene::createAccelStructs(sf::Device& device, const Scene& scene) {
    for (const SceneMesh& mesh : scene.meshes) {
        const uint32_t* first = &scene.indices[mesh.firstIndex];
        sf::AccelGeometry geometry[1];
        geometry[0].vertices = vertices_;
        geometry[0].vertexOffset = static_cast<uint64_t>(mesh.baseVertex) * sizeof(SceneVertex);
        geometry[0].vertexStride = sizeof(SceneVertex);
        geometry[0].vertexCount = *std::max_element(first, first + mesh.indexCount) + 1;
        geometry[0].indices = indices_;
        geometry[0].indexOffset = uint64_t{mesh.firstIndex} * sizeof(uint32_t);
        geometry[0].indexCount = mesh.indexCount;
        geometry[0].opaque = scene.materials[mesh.material].alphaMode != AlphaMode::Mask;
        sf::AccelStructDesc desc;
        desc.name = "gltf mesh";
        desc.geometry = geometry;
        const sf::Result result = device.createAccelStruct(desc, &bottomLevels_.emplace_back());
        if (result != sf::Result::Ok) return result;
    }
    sf::AccelStructDesc desc;
    desc.name = "gltf world";
    desc.maxInstances = std::max(static_cast<uint32_t>(scene.draws.size()), 1u);
    return device.createAccelStruct(desc, &topLevel_);
}

sf::Result RayScene::build(sf::Device& device, const Scene& scene) const {
    std::vector<sf::AccelInstance> instances;
    for (const SceneDraw& draw : scene.draws) {
        if (castsShadow(scene, draw)) {
            instances.push_back(instanceOf(scene, draw, bottomLevels_[draw.mesh]));
        }
    }
    std::vector<sf::AccelBuild> builds;
    uint64_t scratchBytes = 0;
    for (const sf::AccelStructHandle bottomLevel : bottomLevels_) {
        sf::AccelBuild& item = builds.emplace_back();
        item.target = bottomLevel;
        item.scratchOffset = scratchBytes;
        scratchBytes += (device.accelScratchBytes(bottomLevel) + sf::kAccelScratchAlignment - 1) /
                        sf::kAccelScratchAlignment * sf::kAccelScratchAlignment;
    }
    sf::AccelBuild world[1];
    world[0].target = topLevel_;
    world[0].instances = {instances.data(), instances.size()};

    // the top level is built after the rest, so it can use the same memory
    sf::BufferDesc desc;
    desc.name = "ray scratch";
    desc.size = std::max(scratchBytes, device.accelScratchBytes(topLevel_));
    desc.usage = sf::BufferUsage::Storage;
    sf::BufferHandle scratch;
    sf::Result result = device.createBuffer(desc, &scratch);
    if (result != sf::Result::Ok) return result;
    for (sf::AccelBuild& item : builds) item.scratch = scratch;
    world[0].scratch = scratch;

    result = device.beginFrame();
    if (result == sf::Result::Ok) {
        sf::CommandList* cmd = device.beginCommands("build ray scene");
        if (cmd) {
            cmd->buildAccelStructs({builds.data(), builds.size()});
            cmd->buildAccelStructs(world);
            sf::CommandList* const lists[] = {cmd};
            result = device.submit(lists);
        } else {
            result = sf::Result::OutOfMemory;
        }
        device.endFrame();
    }
    device.destroy(scratch);
    return result;
}

sf::Result RayScene::createBindGroup(sf::Device& device, sf::BindGroupLayoutHandle layout,
                                     sf::BindGroupHandle* out) const {
    sf::BindGroupEntry entries[4];
    for (uint32_t i = 0; i < 4; ++i) entries[i].slot = i;
    entries[0].accelStruct = topLevel_;
    entries[1].buffer = meshes_;
    entries[2].buffer = indices_;
    entries[3].buffer = vertices_;
    sf::BindGroupDesc group;
    group.name = "gltf rays";
    group.layout = layout;
    group.entries = entries;
    return device.createBindGroup(group, out);
}

void RayScene::shutdown(sf::Device& device) {
    device.destroy(topLevel_);
    for (const sf::AccelStructHandle bottomLevel : bottomLevels_) device.destroy(bottomLevel);
    device.destroy(meshes_);
    *this = {};
}
