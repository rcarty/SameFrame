#include "gltf_demo.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <utility>

#include "gpu_upload.h"

namespace sf = sameframe;

namespace {

constexpr const char* kShaders[] = {"gltf"};
constexpr const char* kDefaultScene = SAMEFRAME_ASSET_DIR "/materials.glb";

constexpr size_t kBlended = 1;
constexpr size_t kDoubleSided = 2;
constexpr size_t kMirrored = 4;

// these match gltf.slang
struct ViewConstants {
    sf::Mat4 clipFromWorld;
    sf::Vec4 cameraPosition;
    uint32_t encodeSrgb = 0;
    uint32_t padding[3] = {};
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
static_assert(sizeof(ViewConstants) == 96 && sizeof(MaterialConstants) == 64);

// panes and shader reloads share one copy
std::shared_ptr<const Scene> sharedScene(const std::string& path) {
    static std::string lastPath;
    static std::weak_ptr<const Scene> last;
    std::shared_ptr<const Scene> found = last.lock();
    if (found && path == lastPath) return found;
    auto scene = std::make_shared<Scene>();
    std::string messages;
    const bool loaded = loadGltf(path, scene.get(), &messages);
    std::fprintf(stderr, "%s", messages.c_str());
    if (!loaded) return nullptr;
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

}

GltfDemo::GltfDemo(const std::string& path)
    : scene_(sharedScene(path.empty() ? kDefaultScene : path)) {
    if (scene_) prepareDraws();
}

sf::Span<const char* const> GltfDemo::shaders() const { return kShaders; }

void GltfDemo::startCamera(sf::OrbitController& orbit, sf::Camera& camera) const {
    if (!scene_) return Demo::startCamera(orbit, camera);
    const float radius = std::max(sf::length(scene_->boundsMax - scene_->boundsMin) * 0.5f, 0.001f);
    camera.nearPlane = radius * 0.005f;
    sf::lookAt(camera, camera.position + sf::vec3(-0.35f, -0.35f, -1.0f));
    orbit.focus(camera, (scene_->boundsMin + scene_->boundsMax) * 0.5f, radius * 1.8f);
}

void GltfDemo::prepareDraws() {
    for (const SceneDraw& source : scene_->draws) {
        Draw draw;
        draw.mesh = scene_->meshes[source.mesh];
        const SceneMaterial& material = scene_->materials[draw.mesh.material];
        if (material.alphaMode == AlphaMode::Blend) draw.variant |= kBlended;
        if (material.doubleSided) draw.variant |= kDoubleSided;
        if (isMirrored(source.worldFromLocal)) draw.variant |= kMirrored;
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
    const sf::Result result = uploadMeshes(device);
    return result == sf::Result::Ok ? uploadMaterials(device) : result;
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
    sf::Result result = create("gltf vertices", scene_->vertices.data(),
                               scene_->vertices.size() * sizeof(SceneVertex),
                               sf::BufferUsage::Vertex, sf::Access::VertexRead, &vertices_);
    if (result != sf::Result::Ok) return result;
    result =
        create("gltf indices", scene_->indices.data(), scene_->indices.size() * sizeof(uint32_t),
               sf::BufferUsage::Index, sf::Access::IndexRead, &indices_);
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
    Pipelines next;
    const sf::Result result = create(device, programs[0], format, &next);
    destroy(device, result == sf::Result::Ok ? pipelines_ : next);
    if (result == sf::Result::Ok) pipelines_ = std::move(next);
    return result;
}

void GltfDemo::destroy(sf::Device& device, Pipelines& pipelines) {
    for (const sf::PipelineHandle pipeline : pipelines.variants) device.destroy(pipeline);
    for (const sf::BindGroupHandle group : pipelines.materials) device.destroy(group);
    device.destroy(pipelines.scene);
    pipelines.layout.shutdown(device);
    pipelines = {};
}

sf::Result GltfDemo::create(sf::Device& device, const sf::ShaderProgram& program, sf::Format format,
                            Pipelines* out) const {
    if (program.groups.size() != 2 || program.groups[0].entries.size() != 2 ||
        program.groups[1].entries.size() != 11 || program.paramsBytes == 0 ||
        program.pushConstantBytes != sizeof(Draw::rows)) {
        return sf::Result::InvalidArgument;
    }
    out->encodeSrgb = format != sf::Format::RGBA8UnormSrgb && format != sf::Format::BGRA8UnormSrgb;
    sf::Result result = out->layout.init(device, program);
    if (result != sf::Result::Ok) return result;

    sf::BindGroupEntry entries[2];
    entries[0].buffer = device.transientBuffer();
    entries[0].size = program.paramsBytes;
    entries[1].slot = 1;
    entries[1].buffer = device.transientBuffer();
    entries[1].size = sizeof(ViewConstants);
    sf::BindGroupDesc group;
    group.name = "gltf scene";
    group.layout = out->layout.group(0);
    group.entries = entries;
    result = device.createBindGroup(group, &out->scene);
    if (result == sf::Result::Ok) result = createMaterialGroups(device, out);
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
    desc.name = "gltf";
    desc.vertex = shaderCode(program, sf::ShaderStage::Vertex);
    desc.fragment = shaderCode(program, sf::ShaderStage::Fragment);
    desc.layout = out->layout.pipelineLayout();
    desc.vertexBuffers = buffers;
    desc.vertexAttributes = attributes;
    desc.colorTargets = targets;
    desc.depthFormat = sf::Format::Depth32Float;
    desc.depthCompare = sf::CompareOp::Greater;
    for (const Draw& draw : draws_) {
        sf::PipelineHandle& pipeline = out->variants[draw.variant];
        if (pipeline) continue;
        const bool blended = (draw.variant & kBlended) != 0;
        targets[0].blend = blended ? sf::BlendMode::Alpha : sf::BlendMode::Opaque;
        desc.depthWrite = !blended;
        desc.cull = (draw.variant & kDoubleSided) != 0 ? sf::CullMode::None : sf::CullMode::Back;
        desc.frontCounterClockwise = (draw.variant & kMirrored) == 0;
        result = device.createRenderPipeline(desc, &pipeline);
        if (result != sf::Result::Ok) return result;
    }
    return sf::Result::Ok;
}

sf::Result GltfDemo::createMaterialGroups(sf::Device& device, Pipelines* out) const {
    for (size_t i = 0; i < scene_->materials.size(); ++i) {
        const SceneMaterial& material = scene_->materials[i];
        const SceneTexture textures[] = {material.baseColorTexture,
                                         material.metallicRoughnessTexture, material.normalTexture,
                                         material.occlusionTexture, material.emissiveTexture};
        sf::BindGroupEntry entries[11];
        entries[0].buffer = materials_;
        entries[0].offset = i * sf::kUniformAlignment;
        entries[0].size = sizeof(MaterialConstants);
        for (uint32_t k = 0; k < 5; ++k) {
            const int image = textures[k].image;
            entries[k + 1].slot = k + 1;
            entries[k + 1].texture =
                image < 0 ? textures_.back().view : textures_[static_cast<size_t>(image)].view;
            entries[k + 6].slot = k + 6;
            entries[k + 6].sampler = samplers_[static_cast<size_t>(textures[k].sampler)];
        }
        sf::BindGroupDesc group;
        group.name = "gltf material";
        group.layout = out->layout.group(1);
        group.entries = entries;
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
    destroy(device, pipelines_);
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
    sf::TextureBarrier toTarget[2];
    toTarget[0].texture = target.texture;
    toTarget[0].after = sf::Access::ColorTarget;
    toTarget[1].texture = depth_.texture;
    toTarget[1].after = sf::Access::DepthWrite;
    cmd.barrier({}, toTarget);

    sf::ColorAttachment colors[1];
    colors[0].view = target.view;
    colors[0].clear[0] = 0.05f;
    colors[0].clear[1] = 0.05f;
    colors[0].clear[2] = 0.08f;
    colors[0].clear[3] = 1.0f;
    sf::RenderPassDesc pass;
    pass.name = "gltf";
    pass.colors = colors;
    pass.depth.view = depth_.view;
    pass.timestamps = target.timer->pass(pass.name);
    cmd.beginRenderPass(pass);
    recordDraws(cmd, frame, target);
    cmd.endRenderPass();
}

void GltfDemo::recordDraws(sf::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target) {
    const std::vector<uint8_t>& values = target.params[0];
    const sf::TransientAlloc params = cmd.allocTransient(values.size());
    const sf::TransientAlloc view = cmd.allocTransient(sizeof(ViewConstants));
    if (!params.cpu || !view.cpu) return;
    const float aspect = static_cast<float>(target.width) / static_cast<float>(target.height);
    ViewConstants constants;
    constants.clipFromWorld = sf::cameraMatrices(frame.camera, aspect).viewProj;
    constants.cameraPosition = sf::vec4(frame.camera.position, 1.0f);
    constants.encodeSrgb = pipelines_.encodeSrgb ? 1 : 0;
    std::memcpy(params.cpu, values.data(), values.size());
    std::memcpy(view.cpu, &constants, sizeof(constants));

    // blended draws go last, from back to front
    const sf::Vec3 eye = frame.camera.position;
    std::sort(draws_.begin() + static_cast<std::ptrdiff_t>(opaqueCount_), draws_.end(),
              [&](const Draw& a, const Draw& b) {
                  return sf::length(a.center - eye) > sf::length(b.center - eye);
              });

    cmd.setVertexBuffer(0, vertices_, 0);
    cmd.setIndexBuffer(indices_, 0, sf::IndexType::Uint32);
    size_t variant = kVariants;
    uint32_t material = 0;
    for (const Draw& draw : draws_) {
        const bool newPipeline = draw.variant != variant;
        if (newPipeline) {
            cmd.setPipeline(pipelines_.variants[draw.variant]);
            const uint32_t offsets[] = {static_cast<uint32_t>(params.offset),
                                        static_cast<uint32_t>(view.offset)};
            cmd.setBindGroup(0, pipelines_.scene, offsets);
        }
        if (newPipeline || draw.mesh.material != material) {
            const uint32_t offsets[] = {0};
            cmd.setBindGroup(1, pipelines_.materials[draw.mesh.material], offsets);
        }
        variant = draw.variant;
        material = draw.mesh.material;
        cmd.setPushConstants(draw.rows, sizeof(draw.rows));
        sf::DrawIndexedArgs args;
        args.indexCount = draw.mesh.indexCount;
        args.firstIndex = draw.mesh.firstIndex;
        args.baseVertex = draw.mesh.baseVertex;
        cmd.drawIndexed(args);
    }
}
