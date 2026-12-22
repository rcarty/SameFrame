#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <unordered_map>

#include "program_layout.h"
#include "sameframe/rhi.h"
#include "shader/shader_compiler.h"

// one ImGui frame covers the whole window, however many devices draw it
class Ui {
public:
    bool init(SDL_Window* window);
    void shutdown();

    // true if ImGui wants the event for itself
    bool handleEvent(const SDL_Event& event);
    void beginFrame();
    void endFrame();

    // goes up each time a texture's pixels change
    uint32_t textureVersion(int id) const;

private:
    std::unordered_map<int, uint32_t> textures_;
};

// a pane's place in the window, in pixels
struct UiArea {
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

class UiRenderer {
public:
    sameframe::Result init(sameframe::Device& device, const sameframe::ShaderProgram& program,
                           sameframe::Format format);
    void shutdown(sameframe::Device& device);

    // draws over what's there, call outside a render pass
    void record(sameframe::Device& device, sameframe::CommandList& cmd, const Ui& ui,
                sameframe::TextureViewHandle target, const UiArea& area);

private:
    struct Texture {
        sameframe::TextureHandle texture;
        sameframe::TextureViewHandle view;
        sameframe::BindGroupHandle group;
        uint32_t version = 0;
    };

    bool updateTextures(sameframe::Device& device, sameframe::CommandList& cmd, const Ui& ui);
    void destroy(sameframe::Device& device, const Texture& texture);

    ProgramLayout layout_;
    sameframe::PipelineHandle pipeline_;
    sameframe::SamplerHandle sampler_;
    std::unordered_map<int, Texture> textures_;
};
