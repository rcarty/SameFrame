#include "environment.h"

#include <stb/stb_image.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "files.h"
#include "gpu_upload.h"
#include "program_layout.h"

namespace sf = sameframe;

struct SkyPicture {
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t mipCount = 0;
    std::vector<uint16_t> pixels;  // RGBA half floats, one mip after another
    std::array<sf::Vec4, 9> irradiance = {};
    float sunTurn = 0.0f;
};

namespace {

constexpr uint32_t kFaceSize = 256;
// the light stands in for the sun, so the picture's own one is cut down
constexpr float kBrightest = 16.0f;

struct PushConstants {
    uint32_t face = 0;
    float roughness = 0.0f;
    float pictureWidth = 0.0f;
};

// only for values from 0 to 65504, and tiny ones become 0
uint16_t toHalf(float value) {
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    constexpr uint32_t kSmallest = 113u << 23;
    if (bits < kSmallest) return 0;
    return static_cast<uint16_t>((bits - (112u << 23) + (1u << 12)) >> 13);
}

sf::Vec3 directionOf(float u, float v) {
    const float turn = (u - 0.5f) * 2.0f * sf::kPi;
    const float down = v * sf::kPi;
    return sf::vec3(std::sin(turn) * std::sin(down), std::cos(down),
                    -std::cos(turn) * std::sin(down));
}

void findSun(const std::vector<float>& pixels, SkyPicture* out) {
    size_t brightest = 0;
    float most = 0.0f;
    for (size_t i = 0; i < pixels.size(); i += 3) {
        const float light = pixels[i] + pixels[i + 1] + pixels[i + 2];
        if (light <= most) continue;
        most = light;
        brightest = i / 3;
    }
    const float u =
        (static_cast<float>(brightest % out->width) + 0.5f) / static_cast<float>(out->width);
    const sf::Vec3 sun = directionOf(u, 0.5f);
    out->sunTurn = std::atan2(sun.X, sun.Z);
}

// https://graphics.stanford.edu/papers/envmap/envmap.pdf
void findIrradiance(const float* pixels, uint32_t pictureWidth, uint32_t pictureHeight,
                    SkyPicture* out) {
    // each basis function's constant squared, times how much a matt surface blurs it
    constexpr float kScale[9] = {0.282095f * 0.282095f,
                                 0.488603f * 0.488603f * 2.0f / 3.0f,
                                 0.488603f * 0.488603f * 2.0f / 3.0f,
                                 0.488603f * 0.488603f * 2.0f / 3.0f,
                                 1.092548f * 1.092548f / 4.0f,
                                 1.092548f * 1.092548f / 4.0f,
                                 0.315392f * 0.315392f / 4.0f,
                                 1.092548f * 1.092548f / 4.0f,
                                 0.546274f * 0.546274f / 4.0f};
    const float width = static_cast<float>(pictureWidth);
    const float height = static_cast<float>(pictureHeight);
    for (uint32_t y = 0; y < pictureHeight; ++y) {
        const float v = (static_cast<float>(y) + 0.5f) / height;
        const float area = 2.0f * sf::kPi * sf::kPi * std::sin(v * sf::kPi) / (width * height);
        for (uint32_t x = 0; x < pictureWidth; ++x) {
            const sf::Vec3 n = directionOf((static_cast<float>(x) + 0.5f) / width, v);
            const float basis[9] = {1.0f,
                                    n.Y,
                                    n.Z,
                                    n.X,
                                    n.X * n.Y,
                                    n.Y * n.Z,
                                    3.0f * n.Z * n.Z - 1.0f,
                                    n.X * n.Z,
                                    n.X * n.X - n.Y * n.Y};
            const float* pixel = pixels + (size_t{y} * pictureWidth + x) * 3;
            for (size_t i = 0; i < 9; ++i) {
                for (int c = 0; c < 3; ++c) {
                    out->irradiance[i].Elements[c] += pixel[c] * basis[i] * kScale[i] * area;
                }
            }
        }
    }
}

// plain pointers, because vectors are slow in debug builds
void addMips(std::vector<float> pixels, SkyPicture* out) {
    uint32_t width = out->width;
    uint32_t height = out->height;
    for (;;) {
        ++out->mipCount;
        // soft light changes too slowly to need the full size
        if (width <= 256 && out->irradiance[0].X == 0.0f) {
            findIrradiance(pixels.data(), width, height, out);
        }
        const size_t count = size_t{width} * height;
        const size_t start = out->pixels.size();
        out->pixels.resize(start + count * 4);
        uint16_t* half = out->pixels.data() + start;
        const float* from = pixels.data();
        for (size_t i = 0; i < count; ++i, half += 4, from += 3) {
            for (int c = 0; c < 3; ++c) half[c] = toHalf(from[c]);
            half[3] = toHalf(1.0f);
        }
        if (width == 1 && height == 1) return;
        const uint32_t nextWidth = std::max(width / 2, 1u);
        const uint32_t nextHeight = std::max(height / 2, 1u);
        std::vector<float> next(size_t{nextWidth} * nextHeight * 3);
        float* to = next.data();
        for (uint32_t y = 0; y < nextHeight; ++y) {
            const float* top = pixels.data() + size_t{std::min(y * 2, height - 1)} * width * 3;
            const float* bottom =
                pixels.data() + size_t{std::min(y * 2 + 1, height - 1)} * width * 3;
            for (uint32_t x = 0; x < nextWidth; ++x) {
                const size_t left = size_t{std::min(x * 2, width - 1)} * 3;
                const size_t right = size_t{std::min(x * 2 + 1, width - 1)} * 3;
                for (size_t c = 0; c < 3; ++c) {
                    *to++ =
                        (top[left + c] + top[right + c] + bottom[left + c] + bottom[right + c]) *
                        0.25f;
                }
            }
        }
        pixels.swap(next);
        width = nextWidth;
        height = nextHeight;
    }
}

// panes share one copy
std::shared_ptr<const SkyPicture> sharedPicture(const std::string& path) {
    static std::string lastPath;
    static std::weak_ptr<const SkyPicture> last;
    std::shared_ptr<const SkyPicture> found = last.lock();
    if (found && path == lastPath) return found;
    std::vector<uint8_t> file;
    if (!readFile(path, &file) || file.size() > INT_MAX) return nullptr;
    int width = 0;
    int height = 0;
    float* loaded = stbi_loadf_from_memory(file.data(), static_cast<int>(file.size()), &width,
                                           &height, nullptr, 3);
    if (!loaded) {
        std::fprintf(stderr, "%s: this isn't a .hdr picture\n", path.c_str());
        return nullptr;
    }
    auto picture = std::make_shared<SkyPicture>();
    picture->width = static_cast<uint32_t>(width);
    picture->height = static_cast<uint32_t>(height);
    std::vector<float> pixels(loaded, loaded + size_t{picture->width} * picture->height * 3);
    stbi_image_free(loaded);
    findSun(pixels, picture.get());
    for (float& value : pixels) value = std::clamp(value, 0.0f, kBrightest);
    addMips(std::move(pixels), picture.get());
    lastPath = path;
    last = picture;
    return picture;
}

}

float Environment::sunTurn() const { return source_->sunTurn; }

const std::array<sf::Vec4, 9>& Environment::irradiance() const { return source_->irradiance; }

sf::Result Environment::init(sf::Device& device, const std::string& path) {
    source_ = sharedPicture(path);
    if (!source_) return sf::Result::InvalidArgument;
    sf::TextureDesc picture;
    picture.name = "sky picture";
    picture.format = sf::Format::RGBA16Float;
    picture.size = {source_->width, source_->height, 1};
    picture.mipCount = source_->mipCount;
    picture.usage = sf::TextureUsage::Sampled | sf::TextureUsage::CopyDst;
    sf::TextureDesc cube;
    cube.name = "sky cube";
    cube.kind = sf::TextureKind::TexCube;
    cube.format = sf::Format::RGBA16Float;
    cube.size = {kFaceSize, kFaceSize, 6};
    cube.mipCount = kMips;
    cube.usage = sf::TextureUsage::Sampled | sf::TextureUsage::RenderTarget;
    sf::SamplerDesc sampler;
    sampler.addressV = sf::AddressMode::ClampToEdge;

    sf::Result result = device.createTexture(picture, &picture_);
    if (result == sf::Result::Ok) result = device.createTexture(cube, &cube_);
    if (result == sf::Result::Ok) result = device.createSampler(sampler, &sampler_);
    if (result != sf::Result::Ok) return result;
    sf::TextureViewDesc view;
    view.texture = picture_;
    result = device.createTextureView(view, &pictureView_);
    view.texture = cube_;
    view.kind = sf::TextureKind::TexCube;
    if (result == sf::Result::Ok) result = device.createTextureView(view, &cubeView_);
    if (result != sf::Result::Ok) return result;

    GpuUpload upload(device);
    result = upload.texture(picture_, reinterpret_cast<const uint8_t*>(source_->pixels.data()),
                            source_->width, source_->height, source_->mipCount, 0, 8);
    return result == sf::Result::Ok ? upload.finish() : result;
}

sf::Result Environment::blur(sf::Device& device, const sf::ShaderProgram& program) {
    if (program.groups.size() != 1 || program.pushConstantBytes != sizeof(PushConstants)) {
        return sf::Result::InvalidArgument;
    }
    ProgramLayout layout;
    sf::BindGroupHandle group;
    sf::PipelineHandle pipeline;
    std::vector<sf::TextureViewHandle> views;
    sf::Result result = layout.init(device, program);
    if (result == sf::Result::Ok) {
        sf::BindGroupEntry entries[2];
        entries[0].texture = pictureView_;
        entries[1].slot = 1;
        entries[1].sampler = sampler_;
        sf::BindGroupDesc desc;
        desc.name = "sky blur";
        desc.layout = layout.group(0);
        desc.entries = entries;
        result = device.createBindGroup(desc, &group);
    }
    if (result == sf::Result::Ok) {
        sf::ColorTargetState targets[1];
        targets[0].format = sf::Format::RGBA16Float;
        sf::RenderPipelineDesc desc;
        desc.name = "sky blur";
        desc.vertex = shaderCode(program, sf::ShaderStage::Vertex);
        desc.fragment = shaderCode(program, sf::ShaderStage::Fragment);
        desc.layout = layout.pipelineLayout();
        desc.cull = sf::CullMode::None;
        desc.colorTargets = targets;
        result = device.createRenderPipeline(desc, &pipeline);
    }
    for (uint32_t i = 0; i < kMips * 6 && result == sf::Result::Ok; ++i) {
        sf::TextureViewDesc desc;
        desc.texture = cube_;
        desc.baseMip = i / 6;
        desc.mipCount = 1;
        desc.baseLayer = i % 6;
        desc.layerCount = 1;
        result = device.createTextureView(desc, &views.emplace_back());
    }
    if (result == sf::Result::Ok) result = device.beginFrame();
    if (result == sf::Result::Ok) {
        sf::CommandList* cmd = device.beginCommands("sky blur");
        if (cmd) {
            sf::TextureBarrier barrier[1];
            barrier[0].texture = cube_;
            barrier[0].after = sf::Access::ColorTarget;
            cmd->barrier({}, barrier);
            for (uint32_t i = 0; i < views.size(); ++i) {
                sf::ColorAttachment colors[1];
                colors[0].view = views[i];
                sf::RenderPassDesc pass;
                pass.name = "sky blur";
                pass.colors = colors;
                cmd->beginRenderPass(pass);
                cmd->setPipeline(pipeline);
                cmd->setBindGroup(0, group);
                PushConstants push;
                const uint32_t mip = i / 6;
                push.face = i % 6;
                push.roughness = static_cast<float>(mip) / static_cast<float>(kMips - 1);
                push.pictureWidth = static_cast<float>(source_->width);
                cmd->setPushConstants(&push, sizeof(push));
                sf::DrawArgs args;
                args.vertexCount = 3;
                cmd->draw(args);
                cmd->endRenderPass();
            }
            barrier[0].before = sf::Access::ColorTarget;
            barrier[0].after = sf::Access::GraphicsRead;
            cmd->barrier({}, barrier);
            sf::CommandList* const lists[] = {cmd};
            result = device.submit(lists);
        } else {
            result = sf::Result::OutOfMemory;
        }
        device.endFrame();
    }
    for (const sf::TextureViewHandle view : views) device.destroy(view);
    device.destroy(pipeline);
    device.destroy(group);
    layout.shutdown(device);
    return result;
}

void Environment::shutdown(sf::Device& device) {
    device.destroy(cubeView_);
    device.destroy(cube_);
    device.destroy(pictureView_);
    device.destroy(picture_);
    device.destroy(sampler_);
    *this = {};
}
