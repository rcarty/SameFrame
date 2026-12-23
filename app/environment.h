#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <string>

#include "maths.h"
#include "sameframe/rhi.h"
#include "shader/shader_compiler.h"

struct SkyPicture;

// the sky around a scene, for reflections and soft light
class Environment {
public:
    static constexpr uint32_t kMips = 7;

    // reads a Radiance .hdr file that wraps around the whole sky
    sameframe::Result init(sameframe::Device& device, const std::string& path);
    // makes the blurred copies, outside a frame
    sameframe::Result blur(sameframe::Device& device, const sameframe::ShaderProgram& program);
    void shutdown(sameframe::Device& device);

    sameframe::TextureViewHandle cube() const { return cubeView_; }
    sameframe::TextureViewHandle picture() const { return pictureView_; }
    sameframe::SamplerHandle sampler() const { return sampler_; }
    // where the sun is, as an angle around Y from +Z towards +X
    float sunTurn() const;
    // spherical harmonics, already blurred for a matt surface
    const std::array<sameframe::Vec4, 9>& irradiance() const;

private:
    std::shared_ptr<const SkyPicture> source_;
    sameframe::TextureHandle picture_;
    sameframe::TextureViewHandle pictureView_;
    sameframe::TextureHandle cube_;
    sameframe::TextureViewHandle cubeView_;
    sameframe::SamplerHandle sampler_;
};
