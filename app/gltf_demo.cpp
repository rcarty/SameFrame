#include "gltf_demo.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <utility>

#include "gpu_upload.h"

namespace sf = sameframe;

namespace {

constexpr const char* kShaders[] = {"gltf", "gltf_shadow", "environment"};
constexpr const char* kDefaultScene = SAMEFRAME_ASSET_DIR "/materials.glb";
constexpr const char* kSky = SAMEFRAME_ASSET_DIR "/san_giuseppe_bridge.hdr";

constexpr size_t kBlended = 1;
constexpr size_t kDoubleSided = 2;
constexpr size_t kMirrored = 4;
// shadow variants use the same bit for holes, as blended materials cast none
constexpr size_t kMasked = kBlended;

// these match gltf.slang
struct ViewConstants {
    sf::Mat4 clipFromWorld;
    sf::Mat4 shadowFromWorld[kCascades];
    sf::Vec4 cameraPosition;
    sf::Vec4 lightDirection;
    sf::Vec4 shadowTexels;
    sf::Vec4 rayRight;
    sf::Vec4 rayUp;
    sf::Vec4 rayForward;
    sf::Vec4 irradiance[9];
    float skyTurn[2] = {};
    float skyMaxMip = 0.0f;
    uint32_t encodeSrgb = 0;
};

struct MaterialConstants {
    float baseColor[4] = {};
    float emissive[4] = {};
    float metallic = 0.0f;
    float roughness = 0.0f;
    float normalScale = 0.0f;
    float occlusionStrength = 0.0f;
    float alphaCutoff = 0.0f;
    uint32_t isBlended = 0;
    uint32_t padding[2] = {};
};
static_assert(sizeof(ViewConstants) == 512 && sizeof(MaterialConstants) == 64);

// panes and shader reloads share one copy
std::shared_ptr<const Scene> sharedScene(const std::string& path, std::string* error) {
    static std::string lastPath;
    static std::weak_ptr<const Scene> last;
    std::shared_ptr<const Scene> found = last.lock();
    if (found && path == lastPath) return found;
    auto scene = std::make_shared<Scene>();
    std::string messages;
    const bool loaded = loadGltf(path, scene.get(), &messages);
    std::fprintf(stderr, "%s", messages.c_str());
    if (!loaded) {
        *error = "Can't open this scene\n" + messages;
        return nullptr;
    }
    lastPath = path;
    last = scene;
    return scene;
}

MaterialConstants constantsFor(const SceneMaterial& material) {
    MaterialConstants constants;
    std::copy(std::begin(material.baseColor), std::end(material.baseColor), constants.baseColor);
    std::copy(std::begin(material.emissive), std::end(material.emissive), constants.emissive);
    constants.metallic = material.metallic;
    constants.roughness = material.roughness;
    constants.normalScale = material.normalScale;
    constants.occlusionStrength = material.occlusionStrength;
    if (material.alphaMode == AlphaMode::Mask) constants.alphaCutoff = material.alphaCutoff;
    constants.isBlended = material.alphaMode == AlphaMode::Blend ? 1 : 0;
    return constants;
}

bool isMirrored(const sf::Mat4& m) {
    const auto column = [&](int i) { return m.Columns[i].XYZ; };
    return sf::dot(sf::cross(column(0), column(1)), column(2)) < 0.0f;
}

// how far a ray goes before it hits the scene, or a negative number if it never does
float hitDistance(const Scene& scene, sf::Vec3 origin, sf::Vec3 direction) {
    float nearest = -1.0f;
    for (const SceneDraw& draw : scene.draws) {
        const SceneMesh& mesh = scene.meshes[draw.mesh];
        const auto position = [&](uint32_t i) {
            const uint32_t index = scene.indices[mesh.firstIndex + i];
            const float* p = scene.vertices[static_cast<size_t>(mesh.baseVertex) + index].position;
            return (draw.worldFromLocal * sf::vec4(sf::vec3(p[0], p[1], p[2]), 1.0f)).XYZ;
        };
        for (uint32_t i = 0; i < mesh.indexCount; i += 3) {
            const sf::Vec3 a = position(i);
            const sf::Vec3 ab = position(i + 1) - a;
            const sf::Vec3 ac = position(i + 2) - a;
            const sf::Vec3 p = sf::cross(direction, ac);
            const float area = sf::dot(ab, p);
            if (area == 0.0f) continue;
            const sf::Vec3 t = origin - a;
            const float u = sf::dot(t, p) / area;
            const sf::Vec3 q = sf::cross(t, ab);
            const float v = sf::dot(direction, q) / area;
            const float distance = sf::dot(ac, q) / area;
            if (u < 0.0f || v < 0.0f || u + v > 1.0f || distance <= 0.0f) continue;
            if (nearest < 0.0f || distance < nearest) nearest = distance;
        }
    }
    return nearest;
}

sf::Vec3 lightDirection(const std::vector<uint8_t>& params, uint32_t turnOffset,
                        uint32_t heightOffset) {
    float turn = 0.0f;
    float height = 0.0f;
    std::memcpy(&turn, &params[turnOffset], sizeof(turn));
    std::memcpy(&height, &params[heightOffset], sizeof(height));
    turn = sf::radians(turn);
    height = sf::radians(height);
    return sf::vec3(std::sin(turn) * std::cos(height), std::sin(height),
                    std::cos(turn) * std::cos(height));
}

bool findParam(const sf::ShaderProgram& program, const char* name, sf::ParamType type,
               uint32_t* offset) {
    for (const sf::ShaderParam& param : program.params) {
        if (param.name != name || param.type != type) continue;
        *offset = param.offset;
        return true;
    }
    return false;
}

}

GltfDemo::GltfDemo(const std::string& path)
    : scene_(sharedScene(path.empty() ? kDefaultScene : path, &error_)) {
    if (scene_) prepareDraws();
}

sf::Span<const char* const> GltfDemo::shaders() const { return kShaders; }

void GltfDemo::startCamera(sf::OrbitController& orbit, sf::Camera& camera) const {
    if (!scene_) return Demo::startCamera(orbit, camera);
    if (startInside(orbit, camera)) return;
    const float radius = sphere_.radius;
    camera.nearPlane = radius * 0.005f;
    sf::lookAt(camera, camera.position + sf::vec3(-0.35f, -0.35f, -1.0f));
    orbit.focus(camera, sphere_.center, radius * 1.8f);
}

// for buildings: at eye height, looking down the longer side
bool GltfDemo::startInside(sf::OrbitController& orbit, sf::Camera& camera) const {
    constexpr float kRoomSize = 10.0f;
    constexpr float kEyeHeight = 1.8f;
    const sf::Vec3 size = scene_->boundsMax - scene_->boundsMin;
    if (std::max(size.X, size.Z) < kRoomSize || size.Y < kEyeHeight * 2.0f) return false;
    const float floor = hitDistance(*scene_, sphere_.center, sf::vec3(0.0f, -1.0f, 0.0f));
    if (floor < 0.0f) return false;
    sf::Vec3 middle = sphere_.center;
    middle.Y += kEyeHeight - floor;
    const sf::Vec3 along =
        size.X > size.Z ? sf::vec3(1.0f, 0.0f, 0.0f) : sf::vec3(0.0f, 0.0f, 1.0f);
    const float back = hitDistance(*scene_, middle, along);
    if (back < 0.0f || hitDistance(*scene_, middle, along * -1.0f) < 0.0f) return false;
    camera.nearPlane = 0.05f;
    sf::lookAt(camera, camera.position - along);
    orbit.focus(camera, middle, back * 0.7f);
    return true;
}

void GltfDemo::prepareDraws() {
    sphere_.center = (scene_->boundsMin + scene_->boundsMax) * 0.5f;
    sphere_.radius = std::max(sf::length(scene_->boundsMax - scene_->boundsMin) * 0.5f, 0.001f);
    for (const SceneDraw& source : scene_->draws) {
        Draw draw;
        draw.mesh = scene_->meshes[source.mesh];
        const SceneMaterial& material = scene_->materials[draw.mesh.material];
        if (material.alphaMode == AlphaMode::Blend) draw.variant |= kBlended;
        if (material.doubleSided) draw.variant |= kDoubleSided;
        if (isMirrored(source.worldFromLocal)) draw.variant |= kMirrored;
        draw.shadowVariant = draw.variant;
        if (material.alphaMode == AlphaMode::Mask) draw.shadowVariant |= kMasked;
        for (size_t i = 0; i < 12; ++i) {
            draw.rows[i] = source.worldFromLocal.Elements[i % 4][i / 4];
        }
        draw.center = (source.worldFromLocal * sf::vec4(draw.mesh.center, 1.0f)).XYZ;
        draws_.push_back(draw);
    }
    const auto order = [](const Draw& draw) {
        return std::make_pair(draw.variant & kBlended,
                              std::make_pair(draw.variant, draw.mesh.material));
    };
    std::stable_sort(draws_.begin(), draws_.end(),
                     [&](const Draw& a, const Draw& b) { return order(a) < order(b); });
    opaqueCount_ =
        static_cast<size_t>(std::count_if(draws_.begin(), draws_.end(), [](const Draw& draw) {
            return (draw.variant & kBlended) == 0;
        }));
}

sf::Result GltfDemo::init(sf::Device& device) {
    if (!scene_) return sf::Result::InvalidArgument;
    hasRays_ = RayScene::isSupported(device);
    sf::Result result = environment_.init(device, kSky);
    if (result == sf::Result::Ok) result = createShadowMap(device);
    if (result == sf::Result::Ok) result = uploadMeshes(device);
    if (result == sf::Result::Ok) result = uploadMaterials(device);
    return result == sf::Result::Ok && hasRays_ ? initRays(device) : result;
}

sf::Result GltfDemo::initRays(sf::Device& device) {
    RayScene::Source source;
    source.vertices = vertices_;
    source.indices = indices_;
    for (const Texture& texture : textures_) source.images.push_back(texture.view);
    source.samplers = {samplers_.data(), samplers_.size()};
    return rayScene_.init(device, *scene_, source);
}

sf::Result GltfDemo::createShadowMap(sf::Device& device) {
    sf::TextureDesc desc;
    desc.name = "gltf shadows";
    desc.kind = sf::TextureKind::Tex2DArray;
    desc.format = sf::Format::Depth32Float;
    desc.size = {kShadowSize, kShadowSize, static_cast<uint32_t>(kCascades)};
    desc.usage = sf::TextureUsage::RenderTarget | sf::TextureUsage::Sampled;
    sf::SamplerDesc sampler;
    sampler.addressU = sf::AddressMode::ClampToEdge;
    sampler.addressV = sf::AddressMode::ClampToEdge;
    sampler.mipFilter = sf::Filter::Nearest;
    sampler.comparison = true;
    sampler.compare = sf::CompareOp::GreaterEqual;
    sf::Result result = device.createTexture(desc, &shadows_.texture);
    if (result == sf::Result::Ok) result = device.createSampler(sampler, &shadowSampler_);
    if (result != sf::Result::Ok) return result;
    sf::TextureViewDesc view;
    view.texture = shadows_.texture;
    view.kind = sf::TextureKind::Tex2DArray;
    result = device.createTextureView(view, &shadows_.view);
    view.kind = sf::TextureKind::Tex2D;
    view.layerCount = 1;
    for (uint32_t i = 0; i < kCascades && result == sf::Result::Ok; ++i) {
        view.baseLayer = i;
        result = device.createTextureView(view, &shadowLayers_[i]);
    }
    return result;
}

sf::Result GltfDemo::uploadMeshes(sf::Device& device) {
    GpuUpload upload(device);
    const auto create = [&](const char* name, const void* data, uint64_t size,
                            sf::BufferUsage usage, sf::Access access, sf::BufferHandle* out) {
        sf::BufferDesc desc;
        desc.name = name;
        desc.size = size;
        desc.usage = usage | sf::BufferUsage::CopyDst;
        const sf::Result result = device.createBuffer(desc, out);
        return result == sf::Result::Ok ? upload.buffer(*out, data, size, access) : result;
    };
    const sf::BufferUsage rayUsage =
        hasRays_ ? sf::BufferUsage::Storage | sf::BufferUsage::AccelInput : sf::BufferUsage::None;
    const sf::Access rayAccess =
        hasRays_ ? sf::Access::GraphicsRead | sf::Access::AccelInput : sf::Access::None;
    sf::Result result = create(
        "gltf vertices", scene_->vertices.data(), scene_->vertices.size() * sizeof(SceneVertex),
        sf::BufferUsage::Vertex | rayUsage, sf::Access::VertexRead | rayAccess, &vertices_);
    if (result != sf::Result::Ok) return result;
    result =
        create("gltf indices", scene_->indices.data(), scene_->indices.size() * sizeof(uint32_t),
               sf::BufferUsage::Index | rayUsage, sf::Access::IndexRead | rayAccess, &indices_);
    if (result != sf::Result::Ok) return result;

    std::vector<uint8_t> materials(scene_->materials.size() * sf::kUniformAlignment);
    for (size_t i = 0; i < scene_->materials.size(); ++i) {
        const MaterialConstants constants = constantsFor(scene_->materials[i]);
        std::memcpy(&materials[i * sf::kUniformAlignment], &constants, sizeof(constants));
    }
    result = create("gltf materials", materials.data(), materials.size(), sf::BufferUsage::Uniform,
                    sf::Access::GraphicsRead, &materials_);
    return result == sf::Result::Ok ? upload.finish() : result;
}

sf::Result GltfDemo::createTexture(sf::Device& device, const char* name, uint32_t width,
                                   uint32_t height, uint32_t mipCount, bool srgb, Texture* out) {
    sf::TextureDesc desc;
    desc.name = name;
    desc.format = srgb ? sf::Format::RGBA8UnormSrgb : sf::Format::RGBA8Unorm;
    desc.size = {width, height, 1};
    desc.mipCount = mipCount;
    desc.usage = sf::TextureUsage::Sampled | sf::TextureUsage::CopyDst;
    const sf::Result result = device.createTexture(desc, &out->texture);
    if (result != sf::Result::Ok) return result;
    sf::TextureViewDesc view;
    view.texture = out->texture;
    return device.createTextureView(view, &out->view);
}

sf::Result GltfDemo::uploadMaterials(sf::Device& device) {
    for (const sf::SamplerDesc& desc : scene_->samplers) {
        const sf::Result result = device.createSampler(desc, &samplers_.emplace_back());
        if (result != sf::Result::Ok) return result;
    }
    SceneImage white;
    white.width = 1;
    white.height = 1;
    white.mipCount = 1;
    white.pixels.assign(4, 255);

    GpuUpload upload(device);
    for (size_t i = 0; i <= scene_->images.size(); ++i) {
        const SceneImage& image = i < scene_->images.size() ? scene_->images[i] : white;
        Texture& texture = textures_.emplace_back();
        sf::Result result = createTexture(device, "gltf", image.width, image.height, image.mipCount,
                                          image.srgb, &texture);
        if (result == sf::Result::Ok) {
            result = upload.texture(texture.texture, image.pixels.data(), image.width, image.height,
                                    image.mipCount);
        }
        if (result != sf::Result::Ok) return result;
    }
    return upload.finish();
}

sf::Result GltfDemo::setShaders(sf::Device& device, sf::Span<const sf::ShaderProgram> programs,
                                sf::Format format) {
    Programs next;
    PipelineBatch batch;
    sf::Result result = createMain(device, programs[0], format, &next, &batch);
    if (result == sf::Result::Ok) result = createShadow(device, programs[1], &next.shadow, &batch);
    if (result == sf::Result::Ok) result = batch.create(device);
    if (result == sf::Result::Ok) result = environment_.blur(device, programs[2]);
    destroy(device, result == sf::Result::Ok ? programs_ : next);
    if (result == sf::Result::Ok) programs_ = std::move(next);
    return result;
}

void GltfDemo::destroy(sf::Device& device, Programs& programs) {
    for (Pipelines* pipelines : {&programs.main, &programs.shadow}) {
        for (const sf::PipelineHandle pipeline : pipelines->variants) device.destroy(pipeline);
        for (const sf::PipelineHandle pipeline : pipelines->rayVariants) device.destroy(pipeline);
        for (const sf::PipelineHandle pipeline : pipelines->depthVariants) device.destroy(pipeline);
        device.destroy(pipelines->rays);
        for (const sf::BindGroupHandle group : pipelines->materials) device.destroy(group);
        device.destroy(pipelines->shared);
        pipelines->layout.shutdown(device);
    }
    device.destroy(programs.sky);
    programs = {};
}

sf::Result GltfDemo::createShadow(sf::Device& device, const sf::ShaderProgram& program,
                                  Pipelines* out, PipelineBatch* batch) const {
    if (program.groups.size() != 2 || program.groups[0].entries.size() != 1 ||
        program.groups[1].entries.size() != 3 || program.pushConstantBytes != sizeof(Draw::rows)) {
        return sf::Result::InvalidArgument;
    }
    sf::Result result = out->layout.init(device, program);
    if (result != sf::Result::Ok) return result;
    sf::BindGroupEntry entries[1];
    entries[0].buffer = device.transientBuffer();
    entries[0].size = sizeof(sf::Mat4);
    sf::BindGroupDesc group;
    group.name = "gltf shadow";
    group.layout = out->layout.group(0);
    group.entries = entries;
    result = device.createBindGroup(group, &out->shared);
    if (result == sf::Result::Ok) result = createMaterialGroups(device, true, out);
    if (result != sf::Result::Ok) return result;

    sf::VertexBufferLayout buffers[1];
    buffers[0].stride = sizeof(SceneVertex);
    sf::VertexAttribute attributes[2];
    attributes[0].format = sf::Format::RGB32Float;
    attributes[0].offset = offsetof(SceneVertex, position);
    attributes[0].semantic = "POSITION";
    attributes[1].location = 1;
    attributes[1].format = sf::Format::RG32Float;
    attributes[1].offset = offsetof(SceneVertex, uv);
    attributes[1].semantic = "TEXCOORD";
    sf::RenderPipelineDesc desc;
    desc.name = "gltf shadow";
    desc.vertex = shaderCode(program, sf::ShaderStage::Vertex);
    desc.layout = out->layout.pipelineLayout();
    desc.vertexBuffers = buffers;
    desc.vertexAttributes = attributes;
    desc.depthFormat = sf::Format::Depth32Float;
    desc.depthWrite = true;
    desc.depthCompare = sf::CompareOp::Greater;
    std::array<bool, kVariants> added = {};
    for (size_t i = 0; i < opaqueCount_; ++i) {
        const size_t variant = draws_[i].shadowVariant;
        if (added[variant]) continue;
        added[variant] = true;
        desc.fragment = {};
        if ((variant & kMasked) != 0) {
            desc.fragment = shaderCode(program, sf::ShaderStage::Fragment);
        }
        desc.cull = (variant & kDoubleSided) != 0 ? sf::CullMode::None : sf::CullMode::Back;
        desc.frontCounterClockwise = (variant & kMirrored) == 0;
        batch->add(desc, &out->variants[variant]);
    }
    return sf::Result::Ok;
}

sf::Result GltfDemo::createMain(sf::Device& device, const sf::ShaderProgram& program,
                                sf::Format format, Programs* programs, PipelineBatch* batch) const {
    // WebGPU has no group for rays
    if (program.groups.size() < 2 || program.groups[0].entries.size() != 7 ||
        program.groups[1].entries.size() != 11 || program.paramsBytes == 0 ||
        program.pushConstantBytes != sizeof(Draw::rows) ||
        !findParam(program, "lightTurn", sf::ParamType::Float, &programs->lightTurnOffset) ||
        !findParam(program, "lightHeight", sf::ParamType::Float, &programs->lightHeightOffset) ||
        (hasRays_ &&
         (program.groups.size() != 3 || program.groups[2].entries.size() != 4 ||
          !findParam(program, "rayShadows", sf::ParamType::Bool, &programs->rayShadowsOffset)))) {
        return sf::Result::InvalidArgument;
    }
    programs->encodeSrgb =
        format != sf::Format::RGBA8UnormSrgb && format != sf::Format::BGRA8UnormSrgb;
    Pipelines* out = &programs->main;
    sf::Result result = out->layout.init(device, program);
    if (result != sf::Result::Ok) return result;

    sf::BindGroupEntry entries[7];
    for (uint32_t i = 0; i < 7; ++i) entries[i].slot = i;
    entries[0].buffer = device.transientBuffer();
    entries[0].size = program.paramsBytes;
    entries[1].buffer = device.transientBuffer();
    entries[1].size = sizeof(ViewConstants);
    entries[2].texture = shadows_.view;
    entries[3].sampler = shadowSampler_;
    entries[4].texture = environment_.cube();
    entries[5].texture = environment_.picture();
    entries[6].sampler = environment_.sampler();
    sf::BindGroupDesc group;
    group.name = "gltf scene";
    group.layout = out->layout.group(0);
    group.entries = entries;
    result = device.createBindGroup(group, &out->shared);
    if (result == sf::Result::Ok) result = createMaterialGroups(device, false, out);
    if (result == sf::Result::Ok && hasRays_) {
        result = rayScene_.createBindGroup(device, out->layout.group(2), &out->rays);
    }
    if (result != sf::Result::Ok) return result;

    sf::VertexBufferLayout buffers[1];
    buffers[0].stride = sizeof(SceneVertex);
    sf::VertexAttribute attributes[4];
    attributes[0].format = sf::Format::RGB32Float;
    attributes[0].offset = offsetof(SceneVertex, position);
    attributes[0].semantic = "POSITION";
    attributes[1].location = 1;
    attributes[1].format = sf::Format::RGB32Float;
    attributes[1].offset = offsetof(SceneVertex, normal);
    attributes[1].semantic = "NORMAL";
    attributes[2].location = 2;
    attributes[2].format = sf::Format::RGBA32Float;
    attributes[2].offset = offsetof(SceneVertex, tangent);
    attributes[2].semantic = "TANGENT";
    attributes[3].location = 3;
    attributes[3].format = sf::Format::RG32Float;
    attributes[3].offset = offsetof(SceneVertex, uv);
    attributes[3].semantic = "TEXCOORD";
    sf::ColorTargetState targets[1];
    targets[0].format = format;
    sf::RenderPipelineDesc desc;
    desc.vertex = shaderCode(program, "vertexMain");
    desc.layout = out->layout.pipelineLayout();
    desc.vertexBuffers = buffers;
    desc.vertexAttributes = attributes;
    desc.colorTargets = targets;
    desc.depthFormat = sf::Format::Depth32Float;
    desc.depthCompare = sf::CompareOp::Greater;
    std::array<bool, kVariants> added = {};
    for (const Draw& draw : draws_) {
        if (added[draw.variant]) continue;
        added[draw.variant] = true;
        const bool blended = (draw.variant & kBlended) != 0;
        targets[0].blend = blended ? sf::BlendMode::Alpha : sf::BlendMode::Opaque;
        desc.depthWrite = !blended;
        desc.cull = (draw.variant & kDoubleSided) != 0 ? sf::CullMode::None : sf::CullMode::Back;
        desc.frontCounterClockwise = (draw.variant & kMirrored) == 0;
        desc.name = "gltf";
        desc.fragment = shaderCode(program, "fragmentMain");
        batch->add(desc, &out->variants[draw.variant]);
        if (hasRays_) {
            desc.name = "gltf with rays";
            desc.fragment = shaderCode(program, "fragmentRays");
            // the depth pass has already found what's in front
            desc.depthWrite = false;
            desc.depthCompare = blended ? sf::CompareOp::Greater : sf::CompareOp::Equal;
            batch->add(desc, &out->rayVariants[draw.variant]);
            desc.depthCompare = sf::CompareOp::Greater;
        }
    }
    if (hasRays_) {
        sf::RenderPipelineDesc depth = desc;
        depth.name = "gltf depth";
        depth.colorTargets = {};
        depth.depthWrite = true;
        added = {};
        for (size_t i = 0; i < opaqueCount_; ++i) {
            const size_t variant = draws_[i].shadowVariant;
            if (added[variant]) continue;
            added[variant] = true;
            depth.fragment = {};
            if ((variant & kMasked) != 0) depth.fragment = shaderCode(program, "fragmentHoles");
            depth.cull = (variant & kDoubleSided) != 0 ? sf::CullMode::None : sf::CullMode::Back;
            depth.frontCounterClockwise = (variant & kMirrored) == 0;
            batch->add(depth, &out->depthVariants[variant]);
        }
    }

    const sf::BindGroupLayoutHandle skyGroups[] = {out->layout.group(0)};
    targets[0].blend = sf::BlendMode::Opaque;
    desc.name = "sky";
    desc.vertex = shaderCode(program, "skyVertex");
    desc.fragment = shaderCode(program, "skyFragment");
    desc.layout.groups = skyGroups;
    desc.vertexBuffers = {};
    desc.vertexAttributes = {};
    desc.cull = sf::CullMode::None;
    desc.depthWrite = false;
    desc.depthCompare = sf::CompareOp::GreaterEqual;
    batch->add(desc, &programs->sky);
    return sf::Result::Ok;
}

sf::Result GltfDemo::createMaterialGroups(sf::Device& device, bool forShadow,
                                          Pipelines* out) const {
    for (size_t i = 0; i < scene_->materials.size(); ++i) {
        const SceneMaterial& material = scene_->materials[i];
        const SceneTexture textures[] = {material.baseColorTexture,
                                         material.metallicRoughnessTexture, material.normalTexture,
                                         material.occlusionTexture, material.emissiveTexture};
        sf::BindGroupEntry entries[11];
        entries[0].buffer = materials_;
        entries[0].offset = i * sf::kUniformAlignment;
        entries[0].size = sizeof(MaterialConstants);
        const uint32_t count = forShadow ? 1 : 5;
        for (uint32_t k = 0; k < count; ++k) {
            const int image = textures[k].image;
            entries[k + 1].slot = k + 1;
            entries[k + 1].texture =
                image < 0 ? textures_.back().view : textures_[static_cast<size_t>(image)].view;
            entries[k + 1 + count].slot = k + 1 + count;
            entries[k + 1 + count].sampler = samplers_[static_cast<size_t>(textures[k].sampler)];
        }
        sf::BindGroupDesc group;
        group.name = "gltf material";
        group.layout = out->layout.group(1);
        group.entries = {entries, 1 + size_t{count} * 2};
        const sf::Result result = device.createBindGroup(group, &out->materials.emplace_back());
        if (result != sf::Result::Ok) return result;
    }
    return sf::Result::Ok;
}

sf::Result GltfDemo::resize(sf::Device& device, uint32_t width, uint32_t height) {
    destroyDepth(device);
    sf::TextureDesc desc;
    desc.name = "gltf depth";
    desc.format = sf::Format::Depth32Float;
    desc.size = {width, height, 1};
    desc.usage = sf::TextureUsage::RenderTarget;
    const sf::Result result = device.createTexture(desc, &depth_.texture);
    if (result != sf::Result::Ok) return result;
    sf::TextureViewDesc view;
    view.texture = depth_.texture;
    return device.createTextureView(view, &depth_.view);
}

void GltfDemo::destroyDepth(sf::Device& device) {
    device.destroy(depth_.view);
    device.destroy(depth_.texture);
    depth_ = {};
}

void GltfDemo::shutdown(sf::Device& device) {
    destroyDepth(device);
    destroy(device, programs_);
    rayScene_.shutdown(device);
    environment_.shutdown(device);
    for (sf::TextureViewHandle& layer : shadowLayers_) device.destroy(std::exchange(layer, {}));
    device.destroy(shadows_.view);
    device.destroy(shadows_.texture);
    device.destroy(shadowSampler_);
    shadows_ = {};
    shadowSampler_ = {};
    shadowsDrawn_ = false;
    for (const Texture& texture : textures_) {
        device.destroy(texture.view);
        device.destroy(texture.texture);
    }
    textures_.clear();
    for (const sf::SamplerHandle sampler : samplers_) device.destroy(sampler);
    samplers_.clear();
    device.destroy(materials_);
    device.destroy(indices_);
    device.destroy(vertices_);
    materials_ = {};
    indices_ = {};
    vertices_ = {};
}

void GltfDemo::record(sf::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target) {
    const std::vector<uint8_t>& values = target.params[0];
    const sf::Camera& camera = frame.camera;
    const float aspect = static_cast<float>(target.width) / static_cast<float>(target.height);
    const sf::Vec3 light =
        lightDirection(values, programs_.lightTurnOffset, programs_.lightHeightOffset);
    const std::array<Cascade, kCascades> cascades = fitCascades(camera, aspect, light, sphere_);
    uint32_t rayShadows = 0;
    if (hasRays_) {
        std::memcpy(&rayShadows, &values[programs_.rayShadowsOffset], sizeof(rayShadows));
    }
    const DrawKind kind = rayShadows != 0 ? DrawKind::Traced : DrawKind::Mapped;
    // the maps are always bound, so they're drawn once even if rays are on
    if (kind == DrawKind::Mapped || !shadowsDrawn_) recordShadows(cmd, cascades, *target.timer);
    shadowsDrawn_ = true;

    ViewConstants constants;
    constants.clipFromWorld = sf::cameraMatrices(camera, aspect).viewProj;
    constants.cameraPosition = sf::vec4(camera.position, 1.0f);
    constants.lightDirection = sf::vec4(light, 0.0f);
    for (size_t i = 0; i < kCascades; ++i) {
        constants.shadowFromWorld[i] = cascades[i].clipFromWorld;
        constants.shadowTexels.Elements[i] = cascades[i].texel;
    }
    constants.shadowTexels.W = 1.0f / static_cast<float>(kShadowSize);
    const float up = std::tan(camera.fovY * 0.5f);
    constants.rayRight = sf::vec4(camera.right() * (up * aspect), 0.0f);
    constants.rayUp = sf::vec4(camera.up() * up, 0.0f);
    constants.rayForward = sf::vec4(camera.forward(), 0.0f);
    std::copy(environment_.irradiance().begin(), environment_.irradiance().end(),
              constants.irradiance);
    const float skyTurn = std::atan2(light.X, light.Z) - environment_.sunTurn();
    constants.skyTurn[0] = std::sin(skyTurn);
    constants.skyTurn[1] = std::cos(skyTurn);
    constants.skyMaxMip = static_cast<float>(Environment::kMips - 1);
    constants.encodeSrgb = programs_.encodeSrgb ? 1 : 0;
    const sf::TransientAlloc params = cmd.allocTransient(values.size());
    const sf::TransientAlloc view = cmd.allocTransient(sizeof(ViewConstants));
    if (params.cpu) std::memcpy(params.cpu, values.data(), values.size());
    if (view.cpu) std::memcpy(view.cpu, &constants, sizeof(constants));

    // blended draws go last, from back to front
    std::sort(draws_.begin() + static_cast<std::ptrdiff_t>(opaqueCount_), draws_.end(),
              [&](const Draw& a, const Draw& b) {
                  return sf::length(a.center - camera.position) >
                         sf::length(b.center - camera.position);
              });

    sf::TextureBarrier toTarget[2];
    toTarget[0].texture = target.texture;
    toTarget[0].after = sf::Access::ColorTarget;
    toTarget[1].texture = depth_.texture;
    toTarget[1].after = sf::Access::DepthWrite;
    cmd.barrier({}, toTarget);
    const uint32_t offsets[] = {static_cast<uint32_t>(params.offset),
                                static_cast<uint32_t>(view.offset)};
    const bool hasDepth = kind == DrawKind::Traced && params.cpu && view.cpu;
    if (hasDepth) recordDepth(cmd, *target.timer, offsets);
    sf::ColorAttachment colors[1];
    colors[0].view = target.view;
    colors[0].clear[3] = 1.0f;
    sf::RenderPassDesc pass;
    pass.name = "gltf";
    pass.colors = colors;
    pass.depth.view = depth_.view;
    if (hasDepth) pass.depth.load = sf::LoadOp::Load;
    pass.timestamps = target.timer->pass(pass.name);
    cmd.beginRenderPass(pass);
    if (params.cpu && view.cpu) {
        recordDraws(cmd, programs_.main, kind, 0, opaqueCount_, offsets);
        cmd.setPipeline(programs_.sky);
        cmd.setBindGroup(0, programs_.main.shared, offsets);
        sf::DrawArgs sky;
        sky.vertexCount = 3;
        cmd.draw(sky);
        recordDraws(cmd, programs_.main, kind, opaqueCount_, draws_.size(), offsets);
    }
    cmd.endRenderPass();
}

// so that rays are only traced for what ends up in the picture
void GltfDemo::recordDepth(sf::CommandList& cmd, GpuTimer& timer,
                           sf::Span<const uint32_t> offsets) const {
    sf::RenderPassDesc pass;
    pass.name = "gltf depth";
    pass.depth.view = depth_.view;
    pass.depth.store = sf::StoreOp::Store;
    pass.timestamps = timer.pass(pass.name);
    cmd.beginRenderPass(pass);
    recordDraws(cmd, programs_.main, DrawKind::Depth, 0, opaqueCount_, offsets);
    cmd.endRenderPass();
    sf::TextureBarrier barrier[1];
    barrier[0].texture = depth_.texture;
    barrier[0].before = sf::Access::DepthWrite;
    barrier[0].after = sf::Access::DepthWrite;
    cmd.barrier({}, barrier);
}

void GltfDemo::recordShadows(sf::CommandList& cmd, const std::array<Cascade, kCascades>& cascades,
                             GpuTimer& timer) {
    constexpr const char* kNames[] = {"shadows near", "shadows middle", "shadows far"};
    static_assert(std::size(kNames) == kCascades);
    sf::TextureBarrier barrier[1];
    barrier[0].texture = shadows_.texture;
    barrier[0].after = sf::Access::DepthWrite;
    cmd.barrier({}, barrier);
    for (size_t i = 0; i < kCascades; ++i) {
        sf::RenderPassDesc pass;
        pass.name = kNames[i];
        pass.depth.view = shadowLayers_[i];
        pass.depth.store = sf::StoreOp::Store;
        pass.timestamps = timer.pass(pass.name);
        const sf::TransientAlloc view = cmd.allocTransient(sizeof(sf::Mat4));
        cmd.beginRenderPass(pass);
        if (view.cpu) {
            std::memcpy(view.cpu, &cascades[i].clipFromWorld, sizeof(sf::Mat4));
            const uint32_t offsets[] = {static_cast<uint32_t>(view.offset)};
            recordDraws(cmd, programs_.shadow, DrawKind::Shadow, 0, opaqueCount_, offsets);
        }
        cmd.endRenderPass();
    }
    barrier[0].before = sf::Access::DepthWrite;
    barrier[0].after = sf::Access::GraphicsRead;
    cmd.barrier({}, barrier);
}

void GltfDemo::recordDraws(sf::CommandList& cmd, const Pipelines& pipelines, DrawKind kind,
                           size_t first, size_t last, sf::Span<const uint32_t> offsets) const {
    const auto& handles = kind == DrawKind::Traced  ? pipelines.rayVariants
                          : kind == DrawKind::Depth ? pipelines.depthVariants
                                                    : pipelines.variants;
    const bool byShadow = kind == DrawKind::Shadow || kind == DrawKind::Depth;
    cmd.setVertexBuffer(0, vertices_, 0);
    cmd.setIndexBuffer(indices_, 0, sf::IndexType::Uint32);
    size_t variant = kVariants;
    uint32_t material = 0;
    for (size_t i = first; i < last; ++i) {
        const Draw& draw = draws_[i];
        const size_t wanted = byShadow ? draw.shadowVariant : draw.variant;
        const bool newPipeline = wanted != variant;
        if (newPipeline) {
            cmd.setPipeline(handles[wanted]);
            cmd.setBindGroup(0, pipelines.shared, offsets);
            if (kind == DrawKind::Traced) cmd.setBindGroup(2, pipelines.rays, {});
        }
        if (newPipeline || draw.mesh.material != material) {
            const uint32_t materialOffsets[] = {0};
            cmd.setBindGroup(1, pipelines.materials[draw.mesh.material], materialOffsets);
        }
        variant = wanted;
        material = draw.mesh.material;
        cmd.setPushConstants(draw.rows, sizeof(draw.rows));
        sf::DrawIndexedArgs args;
        args.indexCount = draw.mesh.indexCount;
        args.firstIndex = draw.mesh.firstIndex;
        args.baseVertex = draw.mesh.baseVertex;
        cmd.drawIndexed(args);
    }
}
