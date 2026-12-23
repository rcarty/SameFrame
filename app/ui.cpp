#include "ui.h"

#include <imgui.h>
#include <imgui_impl_sdl3.h>

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace sf = sameframe;

namespace {

struct Transform {
    float scale[2];
    float offset[2];
};

ImTextureID textureId(int id) { return static_cast<ImTextureID>(id) + 1; }

uint32_t clampTo(float value, uint32_t max) {
    return static_cast<uint32_t>(std::clamp(value, 0.0f, static_cast<float>(max)));
}

sf::Result makePipeline(sf::Device& device, const sf::ShaderProgram& program,
                        const ProgramLayout& layout, sf::Format format, sf::PipelineHandle* out) {
    sf::VertexBufferLayout buffers[1];
    buffers[0].stride = sizeof(ImDrawVert);
    sf::VertexAttribute attributes[3];
    attributes[0].format = sf::Format::RG32Float;
    attributes[0].offset = offsetof(ImDrawVert, pos);
    attributes[0].semantic = "POSITION";
    attributes[1].location = 1;
    attributes[1].format = sf::Format::RG32Float;
    attributes[1].offset = offsetof(ImDrawVert, uv);
    attributes[1].semantic = "TEXCOORD";
    attributes[2].location = 2;
    attributes[2].format = sf::Format::RGBA8Unorm;
    attributes[2].offset = offsetof(ImDrawVert, col);
    attributes[2].semantic = "COLOR";
    sf::ColorTargetState targets[1];
    targets[0].format = format;
    targets[0].blend = sf::BlendMode::Alpha;
    sf::RenderPipelineDesc desc;
    desc.name = "imgui";
    desc.vertex = shaderCode(program, sf::ShaderStage::Vertex);
    desc.fragment = shaderCode(program, sf::ShaderStage::Fragment);
    desc.layout = layout.pipelineLayout();
    desc.vertexBuffers = buffers;
    desc.vertexAttributes = attributes;
    desc.cull = sf::CullMode::None;
    desc.colorTargets = targets;
    return device.createRenderPipeline(desc, out);
}

}

bool Ui::init(SDL_Window* window) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.BackendFlags |=
        ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
    const float scale = SDL_GetWindowDisplayScale(window) / SDL_GetWindowPixelDensity(window);
    ImGui::GetStyle().ScaleAllSizes(scale);
    ImGui::GetStyle().FontScaleDpi = scale;
    // left to itself, ImGui can change its mind about the font while the window resizes
    if (scale > 1.0f) {
        io.Fonts->AddFontDefaultVector();
    } else {
        io.Fonts->AddFontDefaultBitmap();
    }
    return ImGui_ImplSDL3_InitForOther(window);
}

void Ui::shutdown() {
    if (!ImGui::GetCurrentContext()) return;
    for (ImTextureData* texture : ImGui::GetPlatformIO().Textures) {
        texture->SetTexID(ImTextureID_Invalid);
        texture->SetStatus(ImTextureStatus_Destroyed);
    }
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    textures_.clear();
}

bool Ui::handleEvent(const SDL_Event& event) {
    ImGui_ImplSDL3_ProcessEvent(&event);
    const ImGuiIO& io = ImGui::GetIO();
    switch (event.type) {
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_MOTION:
        case SDL_EVENT_MOUSE_WHEEL:
            return io.WantCaptureMouse;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_TEXT_INPUT:
            return io.WantCaptureKeyboard;
        default:
            return false;
    }
}

void Ui::beginFrame() {
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
}

void Ui::endFrame() {
    ImGui::Render();
    for (ImTextureData* texture : ImGui::GetPlatformIO().Textures) {
        if (texture->Status == ImTextureStatus_WantCreate ||
            texture->Status == ImTextureStatus_WantUpdates) {
            ++textures_[texture->UniqueID];
            texture->SetTexID(textureId(texture->UniqueID));
            texture->SetStatus(ImTextureStatus_OK);
        } else if (texture->Status == ImTextureStatus_WantDestroy && texture->UnusedFrames > 0) {
            textures_.erase(texture->UniqueID);
            texture->SetTexID(ImTextureID_Invalid);
            texture->SetStatus(ImTextureStatus_Destroyed);
        }
    }
}

uint32_t Ui::textureVersion(int id) const {
    const auto found = textures_.find(id);
    return found == textures_.end() ? 0 : found->second;
}

sf::Result UiRenderer::init(sf::Device& device, const sf::ShaderProgram& program,
                            sf::Format format) {
    sf::Result result = layout_.init(device, program);
    sf::SamplerDesc sampler;
    sampler.addressU = sf::AddressMode::ClampToEdge;
    sampler.addressV = sf::AddressMode::ClampToEdge;
    if (result == sf::Result::Ok) result = device.createSampler(sampler, &sampler_);
    if (result == sf::Result::Ok) {
        result = makePipeline(device, program, layout_, format, &pipeline_);
    }
    if (result != sf::Result::Ok) shutdown(device);
    return result;
}

void UiRenderer::shutdown(sf::Device& device) {
    for (const auto& [id, texture] : textures_) destroy(device, texture);
    textures_.clear();
    device.destroy(pipeline_);
    device.destroy(sampler_);
    pipeline_ = {};
    sampler_ = {};
    layout_.shutdown(device);
}

void UiRenderer::destroy(sf::Device& device, const Texture& texture) {
    device.destroy(texture.group);
    device.destroy(texture.view);
    device.destroy(texture.texture);
}

bool UiRenderer::updateTextures(sf::Device& device, sf::CommandList& cmd, const Ui& ui) {
    for (auto it = textures_.begin(); it != textures_.end();) {
        if (ui.textureVersion(it->first) == 0) {
            destroy(device, it->second);
            it = textures_.erase(it);
        } else {
            ++it;
        }
    }
    for (ImTextureData* source : ImGui::GetPlatformIO().Textures) {
        const uint32_t version = ui.textureVersion(source->UniqueID);
        Texture& texture = textures_[source->UniqueID];
        if (version == texture.version) continue;
        const sf::Extent3D size = {static_cast<uint32_t>(source->Width),
                                   static_cast<uint32_t>(source->Height), 1};
        if (!texture.texture) {
            sf::TextureDesc desc;
            desc.name = "imgui";
            desc.format = sf::Format::RGBA8Unorm;
            desc.size = size;
            desc.usage = sf::TextureUsage::Sampled | sf::TextureUsage::CopyDst;
            if (device.createTexture(desc, &texture.texture) != sf::Result::Ok) return false;
            sf::TextureViewDesc view;
            view.texture = texture.texture;
            if (device.createTextureView(view, &texture.view) != sf::Result::Ok) return false;
            sf::BindGroupEntry entries[2];
            entries[0].texture = texture.view;
            entries[1].slot = 1;
            entries[1].sampler = sampler_;
            sf::BindGroupDesc group;
            group.name = "imgui";
            group.layout = layout_.group(0);
            group.entries = entries;
            if (device.createBindGroup(group, &texture.group) != sf::Result::Ok) return false;
        }
        const uint32_t rowBytes = size.width * 4;
        const uint32_t pitch = (rowBytes + sf::kTextureRowAlignment - 1) /
                               sf::kTextureRowAlignment * sf::kTextureRowAlignment;
        const sf::TransientAlloc pixels =
            cmd.allocTransient(uint64_t{pitch} * size.height, sf::kTextureOffsetAlignment);
        if (!pixels.cpu) return false;
        for (uint32_t y = 0; y < size.height; ++y) {
            std::memcpy(static_cast<uint8_t*>(pixels.cpu) + size_t{y} * pitch,
                        source->GetPixelsAt(0, static_cast<int>(y)), rowBytes);
        }
        sf::TextureBarrier barrier[1];
        barrier[0].texture = texture.texture;
        barrier[0].before = texture.version == 0 ? sf::Access::None : sf::Access::GraphicsRead;
        barrier[0].after = sf::Access::CopyWrite;
        cmd.barrier({}, barrier);
        sf::BufferTextureCopy copy;
        copy.buffer = pixels.buffer;
        copy.bufferOffset = pixels.offset;
        copy.bytesPerRow = pitch;
        copy.rowsPerImage = size.height;
        copy.texture = texture.texture;
        copy.size = size;
        cmd.copyBufferToTexture(copy);
        barrier[0].before = sf::Access::CopyWrite;
        barrier[0].after = sf::Access::GraphicsRead;
        cmd.barrier({}, barrier);
        texture.version = version;
    }
    return true;
}

void UiRenderer::record(sf::Device& device, sf::CommandList& cmd, const Ui& ui,
                        sf::TextureViewHandle target, const UiArea& area) {
    const ImDrawData* data = ImGui::GetDrawData();
    if (!data || data->TotalIdxCount == 0 || area.width == 0 || area.height == 0) return;
    if (!updateTextures(device, cmd, ui)) return;

    sf::ColorAttachment colors[1];
    colors[0].view = target;
    colors[0].load = sf::LoadOp::Load;
    sf::RenderPassDesc pass;
    pass.name = "imgui";
    pass.colors = colors;
    cmd.beginRenderPass(pass);
    cmd.setPipeline(pipeline_);
    const ImVec2 scale = data->FramebufferScale;
    const float originX = data->DisplayPos.x * scale.x + static_cast<float>(area.x);
    const float originY = data->DisplayPos.y * scale.y + static_cast<float>(area.y);
    Transform transform;
    transform.scale[0] = 2.0f * scale.x / static_cast<float>(area.width);
    transform.scale[1] = -2.0f * scale.y / static_cast<float>(area.height);
    transform.offset[0] = -1.0f - originX * 2.0f / static_cast<float>(area.width);
    transform.offset[1] = 1.0f + originY * 2.0f / static_cast<float>(area.height);
    cmd.setPushConstants(&transform, sizeof(transform));

    for (const ImDrawList* list : data->CmdLists) {
        const uint64_t vertexBytes = static_cast<uint64_t>(list->VtxBuffer.size_in_bytes());
        const uint64_t indexBytes = static_cast<uint64_t>(list->IdxBuffer.size_in_bytes());
        const sf::TransientAlloc vertices = cmd.allocTransient(vertexBytes);
        const sf::TransientAlloc indices = cmd.allocTransient(indexBytes);
        if (!vertices.cpu || !indices.cpu) break;
        std::memcpy(vertices.cpu, list->VtxBuffer.Data, vertexBytes);
        std::memcpy(indices.cpu, list->IdxBuffer.Data, indexBytes);
        cmd.setVertexBuffer(0, vertices.buffer, vertices.offset);
        cmd.setIndexBuffer(indices.buffer, indices.offset, sf::IndexType::Uint16);
        for (const ImDrawCmd& draw : list->CmdBuffer) {
            if (draw.UserCallback) continue;
            const uint32_t left = clampTo(draw.ClipRect.x * scale.x - originX, area.width);
            const uint32_t top = clampTo(draw.ClipRect.y * scale.y - originY, area.height);
            const uint32_t right = clampTo(draw.ClipRect.z * scale.x - originX, area.width);
            const uint32_t bottom = clampTo(draw.ClipRect.w * scale.y - originY, area.height);
            const auto texture = textures_.find(static_cast<int>(draw.GetTexID() - 1));
            if (right <= left || bottom <= top || texture == textures_.end()) continue;
            cmd.setScissor(left, top, right - left, bottom - top);
            cmd.setBindGroup(0, texture->second.group, {});
            sf::DrawIndexedArgs args;
            args.indexCount = draw.ElemCount;
            args.firstIndex = draw.IdxOffset;
            args.baseVertex = static_cast<int32_t>(draw.VtxOffset);
            cmd.drawIndexed(args);
        }
    }
    cmd.endRenderPass();
}
