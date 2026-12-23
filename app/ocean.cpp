#include "ocean.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>
#include <utility>

#include "gpu_upload.h"

namespace sf = sameframe;

namespace {

// the first ones match OceanWaves::Shader
constexpr const char* kShaders[] = {"ocean_waves", "ocean_maps", "ocean_mips", "ocean_sky",
                                    "ocean_draw"};
enum Shader : uint32_t { DrawSky = OceanWaves::ShaderCount, DrawWater };

// these match the shaders
constexpr uint32_t kSkyWidth = 192;
constexpr uint32_t kSkyHeight = 128;
constexpr uint32_t kLightBytes = 32;
constexpr uint32_t kFanColumns = 512;
constexpr uint32_t kFanRows = 768;
constexpr uint32_t kFanIndices = kFanColumns * (kFanRows - 1) * 6;

constexpr uint32_t kNoiseSize = 512;
constexpr uint32_t kSamples = 4;
constexpr uint32_t kSkyGroupSize = 8;

// matches View in ocean_draw.slang
struct View {
    sf::Mat4 clipFromWorld;
    sf::Vec4 eye;
    sf::Vec4 rayRight;
    sf::Vec4 rayUp;
    sf::Vec4 rayForward;
    sf::Vec4 sun;
    float fanCenter[2] = {};
    float fanStart = 0.0f;
    float fanAngle = 0.0f;
    float fanFirst = 0.0f;
    float fanReach = 0.0f;
    float pixelAngle = 0.0f;
    uint32_t encodeSrgb = 0;
};
static_assert(sizeof(View) == 176, "must match the shader");

float readFloat(const std::vector<uint8_t>& params, uint32_t offset) {
    float value = 0.0f;
    std::memcpy(&value, &params[offset], sizeof(value));
    return value;
}

bool findFloat(const sf::ShaderProgram& program, const char* name, uint32_t* offset) {
    for (const sf::ShaderParam& param : program.params) {
        if (param.name != name || param.type != sf::ParamType::Float) continue;
        *offset = param.offset;
        return true;
    }
    return false;
}

// covers what the camera can see of the sea, and a bit more, as waves lean in from the sides
void aimFan(const sf::Camera& camera, float aspect, View* out) {
    constexpr float kSpare = 15.0f;
    const sf::Vec3 forward = camera.forward();
    const float up = std::tan(camera.fovY * 0.5f);
    const float level = std::sqrt(forward.X * forward.X + forward.Z * forward.Z);
    const float turn = std::atan2(forward.X, forward.Z);
    const float corner = std::atan(up * std::sqrt(1.0f + aspect * aspect));
    float half = sf::kPi;
    // looking nearly straight down needs a whole circle
    if (std::asin(std::min(level, 1.0f)) > corner + 0.1f) {
        half = 0.0f;
        for (const float x : {-1.0f, 1.0f}) {
            for (const float y : {-1.0f, 1.0f}) {
                const sf::Vec3 ray =
                    forward + camera.right() * (x * up * aspect) + camera.up() * (y * up);
                const float angle = std::acos(std::clamp(
                    (ray.X * forward.X + ray.Z * forward.Z) / (level * std::hypot(ray.X, ray.Z)),
                    -1.0f, 1.0f));
                half = std::max(half, angle + 0.05f);
            }
        }
    }
    const float back = half < sf::kPi * 0.5f ? kSpare / std::sin(half) : 0.0f;
    out->fanCenter[0] = camera.position.X - std::sin(turn) * back;
    out->fanCenter[1] = camera.position.Z - std::cos(turn) * back;
    out->fanStart = turn - half;
    out->fanAngle = half * 2.0f;
    out->fanFirst = std::max(camera.position.Y * 0.05f, 0.4f);
    out->fanReach = std::max(camera.position.Y * 300.0f, 25000.0f);
}

sf::Vec3 sunDirection(float turn, float height) {
    return sf::vec3(std::sin(turn) * std::cos(height), std::sin(height),
                    std::cos(turn) * std::cos(height));
}

// bubbles that repeat at the edges, brighter near the walls between them
std::vector<uint8_t> makeBubbles(uint32_t cells, uint32_t seed) {
    struct Point {
        float x, y;
    };
    std::mt19937 random(seed);
    std::vector<Point> points(size_t{cells} * cells);
    for (Point& point : points) {
        point.x = static_cast<float>(random() >> 8) / 16777216.0f;
        point.y = static_cast<float>(random() >> 8) / 16777216.0f;
    }
    std::vector<uint8_t> pixels(size_t{kNoiseSize} * kNoiseSize);
    const float scale = static_cast<float>(cells) / static_cast<float>(kNoiseSize);
    for (uint32_t i = 0; i < pixels.size(); ++i) {
        const uint32_t down = i / kNoiseSize;
        const float x = (static_cast<float>(i % kNoiseSize) + 0.5f) * scale;
        const float y = (static_cast<float>(down) + 0.5f) * scale;
        const auto cellX = static_cast<uint32_t>(x);
        const auto cellY = static_cast<uint32_t>(y);
        float nearest = 9.0f;
        float second = 9.0f;
        for (uint32_t k = 0; k < 9; ++k) {
            const uint32_t nextX = cellX + k % 3;
            const uint32_t nextY = cellY + k / 3;
            const Point& point =
                points[(nextY + cells - 1) % cells * size_t{cells} + (nextX + cells - 1) % cells];
            const float distance = std::hypot(static_cast<float>(nextX) - 1.0f + point.x - x,
                                              static_cast<float>(nextY) - 1.0f + point.y - y);
            second = std::min(second, std::max(distance, nearest));
            nearest = std::min(nearest, distance);
        }
        const float wall = std::clamp((second - nearest) * 1.6f, 0.0f, 1.0f);
        pixels[i] = static_cast<uint8_t>(std::lround(255.0f * (1.0f - wall)));
    }
    return pixels;
}

// layers of smooth noise that repeat at the edges
std::vector<uint8_t> makeClouds(uint32_t seed) {
    constexpr uint32_t kFirstCells = 4;
    constexpr uint32_t kLayers = 7;
    std::vector<float> sum(size_t{kNoiseSize} * kNoiseSize);
    std::mt19937 random(seed);
    float weight = 0.5f;
    for (uint32_t cells = kFirstCells; cells < kFirstCells << kLayers; cells *= 2) {
        std::vector<float> corners(size_t{cells} * cells);
        for (float& corner : corners) corner = static_cast<float>(random() >> 8) / 16777216.0f;
        const float scale = static_cast<float>(cells) / static_cast<float>(kNoiseSize);
        for (uint32_t i = 0; i < sum.size(); ++i) {
            const uint32_t down = i / kNoiseSize;
            const float x = (static_cast<float>(i % kNoiseSize) + 0.5f) * scale;
            const float y = (static_cast<float>(down) + 0.5f) * scale;
            const auto left = static_cast<uint32_t>(x);
            const auto top = static_cast<uint32_t>(y);
            const auto smooth = [](float t) { return t * t * (3.0f - 2.0f * t); };
            const float u = smooth(x - static_cast<float>(left));
            const float v = smooth(y - static_cast<float>(top));
            const auto row = [&](uint32_t cellY) {
                const float* from = &corners[size_t{cellY % cells} * cells];
                return from[left] + (from[(left + 1) % cells] - from[left]) * u;
            };
            const float upper = row(top);
            sum[i] += weight * (upper + (row(top + 1) - upper) * v);
        }
        weight *= 0.55f;
    }
    const auto range = std::minmax_element(sum.begin(), sum.end());
    const float low = *range.first;
    const float scale = 255.0f / (*range.second - low);
    std::vector<uint8_t> pixels(sum.size());
    for (size_t i = 0; i < sum.size(); ++i) {
        pixels[i] = static_cast<uint8_t>(std::lround((sum[i] - low) * scale));
    }
    return pixels;
}

// for two channels
void addMips(std::vector<uint8_t>* pixels, uint32_t size) {
    size_t from = 0;
    for (; size > 1; size /= 2) {
        const size_t down = size_t{size} * 2;
        for (uint32_t y = 0; y < size; y += 2) {
            for (uint32_t x = 0; x < size * 2; ++x) {
                if (x % 4 > 1) continue;
                const size_t at = from + y * down + x;
                const int sum = (*pixels)[at] + (*pixels)[at + 2] + (*pixels)[at + down] +
                                (*pixels)[at + down + 2];
                pixels->push_back(static_cast<uint8_t>((sum + 2) / 4));
            }
        }
        from += size * down;
    }
}

}

sf::Span<const char* const> Ocean::shaders() const { return kShaders; }

void Ocean::startCamera(sf::OrbitController& orbit, sf::Camera& camera) const {
    camera.fovY = sf::radians(50.0f);
    camera.nearPlane = 0.3f;
    sf::lookAt(camera, camera.position + sf::vec3(0.18f, -0.1f, 1.0f));
    orbit.focus(camera, sf::vec3(0.0f, 2.0f, 0.0f), 60.0f);
}

sf::Result Ocean::createTexture(sf::Device& device, const sf::TextureDesc& desc, Texture* out) {
    const sf::Result result = device.createTexture(desc, &out->texture);
    if (result != sf::Result::Ok) return result;
    sf::TextureViewDesc view;
    view.texture = out->texture;
    return device.createTextureView(view, &out->view);
}

void Ocean::destroy(sf::Device& device, Texture& texture) {
    device.destroy(texture.view);
    device.destroy(texture.texture);
    texture = {};
}

sf::Result Ocean::init(sf::Device& device) {
    sf::Result result = waves_.init(device);
    if (result == sf::Result::Ok) result = createNoise(device);
    if (result == sf::Result::Ok) result = createFan(device);
    if (result != sf::Result::Ok) return result;

    sf::TextureDesc sky;
    sky.name = "ocean sky";
    sky.format = sf::Format::RGBA16Float;
    sky.size = {kSkyWidth, kSkyHeight, 1};
    sky.usage = sf::TextureUsage::Sampled | sf::TextureUsage::Storage;
    sf::BufferDesc light;
    light.name = "ocean light";
    light.size = kLightBytes;
    light.usage = sf::BufferUsage::Storage;
    sf::SamplerDesc sampler;
    result = createTexture(device, sky, &sky_);
    if (result == sf::Result::Ok) result = device.createBuffer(light, &light_);
    if (result == sf::Result::Ok) result = device.createSampler(sampler, &wrapped_);
    sampler.addressU = sf::AddressMode::ClampToEdge;
    sampler.addressV = sf::AddressMode::ClampToEdge;
    return result == sf::Result::Ok ? device.createSampler(sampler, &clamped_) : result;
}

sf::Result Ocean::createNoise(sf::Device& device) {
    const std::vector<uint8_t> large = makeBubbles(22, 1);
    const std::vector<uint8_t> small = makeBubbles(61, 2);
    const std::vector<uint8_t> clouds = makeClouds(3);
    std::vector<uint8_t> pixels(clouds.size() * 2);
    for (size_t i = 0; i < clouds.size(); ++i) {
        pixels[i * 2] = static_cast<uint8_t>((large[i] * 3 + small[i] * 2) / 5);
        pixels[i * 2 + 1] = clouds[i];
    }
    addMips(&pixels, kNoiseSize);
    sf::TextureDesc desc;
    desc.name = "ocean noise";
    desc.format = sf::Format::RG8Unorm;
    desc.size = {kNoiseSize, kNoiseSize, 1};
    desc.mipCount = 10;
    desc.usage = sf::TextureUsage::Sampled | sf::TextureUsage::CopyDst;
    sf::Result result = createTexture(device, desc, &noise_);
    if (result != sf::Result::Ok) return result;
    GpuUpload upload(device);
    result =
        upload.texture(noise_.texture, pixels.data(), kNoiseSize, kNoiseSize, desc.mipCount, 0, 2);
    return result == sf::Result::Ok ? upload.finish() : result;
}

sf::Result Ocean::createFan(sf::Device& device) {
    std::vector<uint32_t> indices;
    indices.reserve(kFanIndices);
    // near rows go first, so they hide the ones behind
    for (uint32_t row = 0; row + 1 < kFanRows; ++row) {
        for (uint32_t column = 0; column < kFanColumns; ++column) {
            const uint32_t a = row * (kFanColumns + 1) + column;
            const uint32_t b = a + kFanColumns + 1;
            for (const uint32_t index : {a, b, a + 1, a + 1, b, b + 1}) indices.push_back(index);
        }
    }
    sf::BufferDesc desc;
    desc.name = "ocean indices";
    desc.size = indices.size() * sizeof(uint32_t);
    desc.usage = sf::BufferUsage::Index | sf::BufferUsage::CopyDst;
    sf::Result result = device.createBuffer(desc, &indices_);
    if (result != sf::Result::Ok) return result;
    GpuUpload upload(device);
    result = upload.buffer(indices_, indices.data(), desc.size, sf::Access::IndexRead);
    return result == sf::Result::Ok ? upload.finish() : result;
}

sf::Result Ocean::setShaders(sf::Device& device, sf::Span<const sf::ShaderProgram> programs,
                             sf::Format format) {
    Pipelines next;
    sf::Result result = createSky(device, programs[DrawSky], &next);
    if (result == sf::Result::Ok) {
        result = createDrawing(device, programs[DrawWater], format, &next);
    }
    if (result == sf::Result::Ok) {
        result = waves_.setShaders(device, {programs.data, OceanWaves::ShaderCount});
    }
    destroy(device, result == sf::Result::Ok ? pipelines_ : next);
    if (result != sf::Result::Ok) return result;
    pipelines_ = std::move(next);
    skyParams_.clear();
    if (format == format_) return result;
    format_ = format;
    return width_ == 0 ? result : resize(device, width_, height_);
}

sf::Result Ocean::createSky(sf::Device& device, const sf::ShaderProgram& program,
                            Pipelines* out) const {
    sf::Result result = out->skyLayout.init(device, program);
    if (result != sf::Result::Ok) return result;
    sf::BindGroupEntry entries[3];
    entries[0].buffer = device.transientBuffer();
    entries[0].size = program.paramsBytes;
    entries[1].texture = sky_.view;
    entries[2].buffer = light_;
    result = createGroup(device, program, out->skyLayout, entries, &out->skyGroup);
    if (result == sf::Result::Ok) {
        result = createKernel(device, program, out->skyLayout, "drawSky", &out->drawSky);
    }
    if (result == sf::Result::Ok) {
        result = createKernel(device, program, out->skyLayout, "measureLight", &out->measureLight);
    }
    return result;
}

sf::Result Ocean::createDrawing(sf::Device& device, const sf::ShaderProgram& program,
                                sf::Format format, Pipelines* out) const {
    if (!findFloat(program, "sunTurn", &out->sunTurnOffset) ||
        !findFloat(program, "sunHeight", &out->sunHeightOffset)) {
        return sf::Result::InvalidArgument;
    }
    out->encodeSrgb = format != sf::Format::RGBA8UnormSrgb && format != sf::Format::BGRA8UnormSrgb;
    sf::Result result = out->drawLayout.init(device, program);
    if (result != sf::Result::Ok) return result;
    sf::BindGroupEntry entries[10];
    entries[0].buffer = device.transientBuffer();
    entries[0].size = program.paramsBytes;
    entries[1].buffer = device.transientBuffer();
    entries[1].size = sizeof(View);
    for (size_t i = 0; i < OceanWaves::kMaps; ++i) entries[2 + i].texture = waves_.map(i);
    entries[5].texture = noise_.view;
    entries[6].sampler = wrapped_;
    entries[7].texture = sky_.view;
    entries[8].sampler = clamped_;
    entries[9].buffer = light_;
    result = createGroup(device, program, out->drawLayout, entries, &out->drawGroup);
    if (result != sf::Result::Ok) return result;

    sf::ColorTargetState targets[1];
    targets[0].format = format;
    sf::RenderPipelineDesc desc;
    desc.name = "ocean water";
    desc.vertex = shaderCode(program, "waterVertex");
    desc.fragment = shaderCode(program, "waterFragment");
    desc.layout = out->drawLayout.pipelineLayout();
    desc.cull = sf::CullMode::None;
    desc.colorTargets = targets;
    desc.depthFormat = sf::Format::Depth32Float;
    desc.depthWrite = true;
    desc.depthCompare = sf::CompareOp::Greater;
    desc.sampleCount = kSamples;
    result = device.createRenderPipeline(desc, &out->water);
    if (result != sf::Result::Ok) return result;
    desc.name = "ocean sky";
    desc.vertex = shaderCode(program, "skyVertex");
    desc.fragment = shaderCode(program, "skyFragment");
    desc.depthWrite = false;
    desc.depthCompare = sf::CompareOp::GreaterEqual;
    return device.createRenderPipeline(desc, &out->background);
}

void Ocean::destroy(sf::Device& device, Pipelines& pipelines) {
    for (const sf::PipelineHandle pipeline :
         {pipelines.drawSky, pipelines.measureLight, pipelines.water, pipelines.background}) {
        device.destroy(pipeline);
    }
    device.destroy(pipelines.skyGroup);
    device.destroy(pipelines.drawGroup);
    pipelines.skyLayout.shutdown(device);
    pipelines.drawLayout.shutdown(device);
}

sf::Result Ocean::resize(sf::Device& device, uint32_t width, uint32_t height) {
    width_ = width;
    height_ = height;
    destroy(device, color_);
    destroy(device, depth_);
    sf::TextureDesc desc;
    desc.name = "ocean colour";
    desc.format = format_;
    desc.size = {width, height, 1};
    desc.sampleCount = kSamples;
    desc.usage = sf::TextureUsage::RenderTarget;
    const sf::Result result = createTexture(device, desc, &color_);
    if (result != sf::Result::Ok) return result;
    desc.name = "ocean depth";
    desc.format = sf::Format::Depth32Float;
    return createTexture(device, desc, &depth_);
}

void Ocean::shutdown(sf::Device& device) {
    destroy(device, pipelines_);
    for (Texture* texture : {&noise_, &sky_, &color_, &depth_}) destroy(device, *texture);
    device.destroy(light_);
    device.destroy(indices_);
    device.destroy(wrapped_);
    device.destroy(clamped_);
    waves_.shutdown(device);
    *this = {};
}

void Ocean::updateSky(sf::CommandList& cmd, const DemoTarget& target) {
    const std::vector<uint8_t>& values = target.params[DrawSky];
    if (values == skyParams_) return;
    const sf::TransientAlloc params = cmd.allocTransient(values.size());
    if (!params.cpu) return;
    std::memcpy(params.cpu, values.data(), values.size());
    skyParams_ = values;
    sf::BufferBarrier light[] = {{light_, sf::Access::None, sf::Access::ComputeWrite}};
    sf::TextureBarrier picture[1];
    picture[0].texture = sky_.texture;
    picture[0].after = sf::Access::ComputeWrite;
    cmd.barrier(light, picture);
    sf::ComputePassDesc pass;
    pass.name = "ocean sky";
    pass.timestamps = target.timer->pass(pass.name);
    const auto offset = static_cast<uint32_t>(params.offset);
    cmd.beginComputePass(pass);
    cmd.setPipeline(pipelines_.drawSky);
    cmd.setBindGroup(0, pipelines_.skyGroup, {&offset, 1});
    cmd.dispatch(kSkyWidth / kSkyGroupSize, kSkyHeight / kSkyGroupSize, 1);
    light[0].before = sf::Access::ComputeWrite;
    cmd.barrier(light, {});
    cmd.setPipeline(pipelines_.measureLight);
    cmd.setBindGroup(0, pipelines_.skyGroup, {&offset, 1});
    cmd.dispatch(1, 1, 1);
    cmd.endComputePass();
    light[0] = {light_, sf::Access::ComputeWrite, sf::Access::GraphicsRead};
    picture[0].before = sf::Access::ComputeWrite;
    picture[0].after = sf::Access::GraphicsRead;
    cmd.barrier(light, picture);
}

void Ocean::record(sf::CommandList& cmd, const DemoFrame& frame, const DemoTarget& target) {
    waves_.record(cmd, frame.number, {target.params.data, OceanWaves::ShaderCount}, *target.timer);
    updateSky(cmd, target);

    // there's nothing to see under water
    constexpr float kLowest = 2.5f;
    sf::Camera camera = frame.camera;
    camera.position.Y = std::max(camera.position.Y, kLowest);
    const std::vector<uint8_t>& values = target.params[DrawWater];
    const float aspect = static_cast<float>(target.width) / static_cast<float>(target.height);
    const float up = std::tan(camera.fovY * 0.5f);
    View view;
    view.clipFromWorld = sf::cameraMatrices(camera, aspect).viewProj;
    view.eye = sf::vec4(camera.position, 1.0f);
    view.rayRight = sf::vec4(camera.right() * (up * aspect), 0.0f);
    view.rayUp = sf::vec4(camera.up() * up, 0.0f);
    view.rayForward = sf::vec4(camera.forward(), 0.0f);
    view.sun = sf::vec4(sunDirection(sf::radians(readFloat(values, pipelines_.sunTurnOffset)),
                                     sf::radians(readFloat(values, pipelines_.sunHeightOffset))),
                        static_cast<float>(frame.number % kOceanTurn) / float{kOceanTurn});
    aimFan(camera, aspect, &view);
    view.pixelAngle = 2.0f * up / static_cast<float>(target.height);
    view.encodeSrgb = pipelines_.encodeSrgb ? 1 : 0;
    const sf::TransientAlloc params = cmd.allocTransient(values.size());
    const sf::TransientAlloc constants = cmd.allocTransient(sizeof(view));
    if (params.cpu) std::memcpy(params.cpu, values.data(), values.size());
    if (constants.cpu) std::memcpy(constants.cpu, &view, sizeof(view));

    sf::TextureBarrier toTarget[3];
    toTarget[0].texture = target.texture;
    toTarget[0].after = sf::Access::ColorTarget;
    toTarget[1].texture = depth_.texture;
    toTarget[1].after = sf::Access::DepthWrite;
    toTarget[2].texture = color_.texture;
    toTarget[2].after = sf::Access::ColorTarget;
    cmd.barrier({}, toTarget);
    sf::ColorAttachment colors[1];
    colors[0].view = color_.view;
    colors[0].resolve = target.view;
    colors[0].store = sf::StoreOp::DontCare;
    colors[0].clear[3] = 1.0f;
    sf::RenderPassDesc pass;
    pass.name = "ocean draw";
    pass.colors = colors;
    pass.depth.view = depth_.view;
    pass.timestamps = target.timer->pass(pass.name);
    cmd.beginRenderPass(pass);
    if (params.cpu && constants.cpu) {
        const uint32_t offsets[] = {static_cast<uint32_t>(params.offset),
                                    static_cast<uint32_t>(constants.offset)};
        cmd.setPipeline(pipelines_.water);
        cmd.setBindGroup(0, pipelines_.drawGroup, offsets);
        cmd.setIndexBuffer(indices_, 0, sf::IndexType::Uint32);
        sf::DrawIndexedArgs water;
        water.indexCount = kFanIndices;
        cmd.drawIndexed(water);
        cmd.setPipeline(pipelines_.background);
        cmd.setBindGroup(0, pipelines_.drawGroup, offsets);
        sf::DrawArgs sky;
        sky.vertexCount = 3;
        cmd.draw(sky);
    }
    cmd.endRenderPass();
}
