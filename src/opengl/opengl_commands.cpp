#include <algorithm>
#include <cstdio>

#include "opengl/opengl_internal.h"

namespace sameframe {

namespace {

// GL takes buffer offsets as pointers
// NOLINTNEXTLINE(performance-no-int-to-ptr)
const void* toPointer(uint64_t offset) { return reinterpret_cast<const void*>(offset); }

// a copy, as the caller's text might not last until submit()
struct Label {
    char text[64] = {};

    explicit Label(const char* name) {
        std::snprintf(text, sizeof(text), "%s", name ? name : "");
        // an empty one is an error
        if (text[0] == 0) text[0] = '?';
    }
};

GLbitfield barrierBits(Access after) {
    GLbitfield bits = 0;
    if (hasAny(after, Access::CopyRead | Access::CopyWrite)) {
        bits |= GL_BUFFER_UPDATE_BARRIER_BIT | GL_PIXEL_BUFFER_BARRIER_BIT |
                GL_TEXTURE_UPDATE_BARRIER_BIT;
    }
    if (hasAny(after, Access::IndirectRead)) bits |= GL_COMMAND_BARRIER_BIT;
    if (hasAny(after, Access::VertexRead)) bits |= GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT;
    if (hasAny(after, Access::IndexRead)) bits |= GL_ELEMENT_ARRAY_BARRIER_BIT;
    if (hasAny(after, Access::ComputeRead | Access::ComputeWrite | Access::GraphicsRead |
                          Access::GraphicsWrite)) {
        bits |= GL_SHADER_STORAGE_BARRIER_BIT | GL_UNIFORM_BARRIER_BIT |
                GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT;
    }
    if (hasAny(after,
               Access::ColorTarget | Access::DepthRead | Access::DepthWrite | Access::Present)) {
        bits |= GL_FRAMEBUFFER_BARRIER_BIT;
    }
    return bits;
}

void setBlend(GLuint target, BlendMode mode) {
    if (mode == BlendMode::Opaque) {
        glDisablei(GL_BLEND, target);
        return;
    }
    const GLenum source = mode == BlendMode::Alpha ? GL_SRC_ALPHA : GL_ONE;
    const GLenum dest = mode == BlendMode::Additive ? GL_ONE : GL_ONE_MINUS_SRC_ALPHA;
    glEnablei(GL_BLEND, target);
    glBlendFuncSeparatei(target, source, dest, GL_ONE, dest);
}

void setEnabled(GLenum option, bool on) { on ? glEnable(option) : glDisable(option); }

void setRenderState(const OpenglPipeline& pipeline) {
    glBindVertexArray(pipeline.vertexArray);
    setEnabled(GL_PRIMITIVE_RESTART_FIXED_INDEX, pipeline.topology == GL_TRIANGLE_STRIP);
    setEnabled(GL_CULL_FACE, pipeline.cull != CullMode::None);
    glCullFace(pipeline.cull == CullMode::Front ? GL_FRONT : GL_BACK);
    // the shader's flip turns triangles over
    glFrontFace(pipeline.frontCounterClockwise ? GL_CW : GL_CCW);
    setEnabled(GL_DEPTH_TEST, pipeline.depthTest);
    glDepthMask(pipeline.depthWrite ? GL_TRUE : GL_FALSE);
    glDepthFunc(pipeline.depthCompare);
    for (uint32_t i = 0; i < pipeline.colorCount; ++i) setBlend(i, pipeline.blends[i]);
}

struct PassStart {
    struct Color {
        bool clears = false;
        bool integer = false;
        float clear[4] = {};
    };

    Label label{""};
    Color colors[kMaxColorTargets];
    uint32_t colorCount = 0;
    OpenglFramebuffers::Targets targets;
    bool clearsDepth = false;
    float depthClear = 0.0f;
    uint32_t width = 0;
    uint32_t height = 0;
};

void startPass(const PassStart& pass, GLuint framebuffer) {
    glPushDebugGroup(GL_DEBUG_SOURCE_APPLICATION, 0, -1, pass.label.text);
    // without this too, NVIDIA can still test against old depth
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, framebuffer);
    const auto width = static_cast<GLsizei>(pass.width);
    const auto height = static_cast<GLsizei>(pass.height);
    glViewport(0, 0, width, height);
    // clears stay inside the scissor
    glScissor(0, 0, width, height);
    for (uint32_t i = 0; i < pass.colorCount; ++i) {
        const PassStart::Color& color = pass.colors[i];
        if (!color.clears) continue;
        const auto index = static_cast<GLint>(i);
        if (color.integer) {
            GLuint values[4];
            std::transform(std::begin(color.clear), std::end(color.clear), values,
                           [](float value) { return static_cast<GLuint>(value); });
            glClearNamedFramebufferuiv(framebuffer, GL_COLOR, index, values);
        } else {
            glClearNamedFramebufferfv(framebuffer, GL_COLOR, index, color.clear);
        }
    }
    if (!pass.clearsDepth) return;
    glDepthMask(GL_TRUE);
    glClearNamedFramebufferfv(framebuffer, GL_DEPTH, 0, &pass.depthClear);
}

}

GLuint OpenglFramebuffers::get(const Targets& targets) {
    for (const Item& item : items_) {
        if (std::equal(std::begin(targets.colors), std::end(targets.colors),
                       std::begin(item.targets.colors)) &&
            targets.depth == item.targets.depth) {
            return item.framebuffer;
        }
    }
    Item item;
    item.targets = targets;
    glCreateFramebuffers(1, &item.framebuffer);
    GLenum buffers[kMaxColorTargets] = {};
    for (uint32_t i = 0; i < kMaxColorTargets; ++i) {
        if (targets.colors[i] == 0) continue;
        buffers[i] = GL_COLOR_ATTACHMENT0 + i;
        glNamedFramebufferTexture(item.framebuffer, buffers[i], targets.colors[i], 0);
    }
    glNamedFramebufferTexture(item.framebuffer, GL_DEPTH_ATTACHMENT, targets.depth, 0);
    glNamedFramebufferDrawBuffers(item.framebuffer, kMaxColorTargets, buffers);
    items_.push_back(item);
    return item.framebuffer;
}

void OpenglFramebuffers::forget(const std::vector<GLuint>& textures) {
    const auto isGone = [&](GLuint texture) {
        return texture != 0 &&
               std::find(textures.begin(), textures.end(), texture) != textures.end();
    };
    const auto gone = std::remove_if(items_.begin(), items_.end(), [&](const Item& item) {
        const Targets& targets = item.targets;
        if (!isGone(targets.depth) &&
            std::none_of(std::begin(targets.colors), std::end(targets.colors), isGone)) {
            return false;
        }
        glDeleteFramebuffers(1, &item.framebuffer);
        return true;
    });
    items_.erase(gone, items_.end());
}

void OpenglState::bindGroups() {
    for (const OpenglSlot& slot : pipeline->slots) {
        if (slot.kind == OpenglSlotKind::PushConstants || !groups[slot.set]) continue;
        const bool sampled = slot.samplerSet != OpenglSlot::kNone;
        if (!groupChanged[slot.set] && !(sampled && groupChanged[slot.samplerSet])) continue;
        const OpenglBinding& item = groups[slot.set]->bindings[slot.binding];
        const auto size = static_cast<GLsizeiptr>(item.size);
        uint64_t offset = item.offset;
        if (item.type == BindingType::UniformBufferDynamic) {
            offset += dynamicOffsets[slot.set][item.dynamicIndex];
        }
        switch (slot.kind) {
            case OpenglSlotKind::PushConstants:
                break;
            case OpenglSlotKind::Uniform:
                glBindBufferRange(GL_UNIFORM_BUFFER, slot.index, item.object,
                                  static_cast<GLintptr>(offset), size);
                break;
            case OpenglSlotKind::Storage:
                glBindBufferRange(GL_SHADER_STORAGE_BUFFER, slot.index, item.object,
                                  static_cast<GLintptr>(offset), size);
                break;
            case OpenglSlotKind::Image:
                glBindImageTexture(
                    slot.index, item.object, 0, GL_TRUE, 0,
                    item.type == BindingType::StorageTextureWrite ? GL_WRITE_ONLY : GL_READ_WRITE,
                    item.format);
                break;
            case OpenglSlotKind::Texture:
                glBindTextureUnit(slot.index, item.object);
                if (!sampled) {
                    glBindSampler(slot.index, noSampler);
                } else if (groups[slot.samplerSet]) {
                    glBindSampler(slot.index,
                                  groups[slot.samplerSet]->bindings[slot.samplerBinding].object);
                }
                break;
        }
    }
    std::fill(std::begin(groupChanged), std::end(groupChanged), false);
}

void OpenglCommandList::begin(const char* name) {
    commands_.clear();
    state_ = State::Recording;
    failed_ = false;
    endQuery_ = 0;
    clearBindings();
    const Label label(name);
    commands_.add(
        [=](OpenglState&) { glPushDebugGroup(GL_DEBUG_SOURCE_APPLICATION, 0, -1, label.text); });
}

Result OpenglCommandList::finish() {
    if (state_ != State::Recording) {
        error("a list can only be submitted once, with every pass ended");
        return Result::InvalidArgument;
    }
    commands_.add([](OpenglState&) { glPopDebugGroup(); });
    state_ = State::Idle;
    return failed_ ? Result::InvalidArgument : Result::Ok;
}

void OpenglCommandList::error(const char* message) {
    failed_ = true;
    device_.log(LogLevel::Error, "command list: %s", message);
}

bool OpenglCommandList::require(State state, const char* call) {
    if (state_ == state) return true;
    failed_ = true;
    device_.log(LogLevel::Error, "command list: %s called in the wrong kind of pass", call);
    return false;
}

bool OpenglCommandList::requireDraw(const char* call) {
    if (!require(State::RenderPass, call)) return false;
    if (!pipeline_) {
        error("drawing needs a pipeline first");
        return false;
    }
    bindVertices();
    return true;
}

const OpenglBuffer* OpenglCommandList::buffer(BufferHandle handle, const char* call) {
    const OpenglBuffer* found = device_.buffers.get(handle);
    if (found) return found;
    failed_ = true;
    device_.log(LogLevel::Error, "command list: %s got a buffer that doesn't exist", call);
    return nullptr;
}

void OpenglCommandList::copyBuffer(BufferHandle dst, uint64_t dstOffset, BufferHandle src,
                                   uint64_t srcOffset, uint64_t size) {
    if (!require(State::Recording, "copyBuffer()")) return;
    const OpenglBuffer* from = buffer(src, "copyBuffer()");
    const OpenglBuffer* to = buffer(dst, "copyBuffer()");
    if (!from || !to) return;
    commands_.add([=, from = from->buffer, to = to->buffer](OpenglState&) {
        glCopyNamedBufferSubData(from, to, static_cast<GLintptr>(srcOffset),
                                 static_cast<GLintptr>(dstOffset), static_cast<GLsizeiptr>(size));
    });
}

const OpenglTexture* OpenglCommandList::textureCopy(const BufferTextureCopy& copy,
                                                    const OpenglBuffer** data) {
    if (!require(State::Recording, "a texture copy")) return nullptr;
    const OpenglTexture* texture = device_.textures.get(copy.texture);
    if (!texture) error("a texture copy got a texture that doesn't exist");
    *data = buffer(copy.buffer, "a texture copy");
    return *data ? texture : nullptr;
}

void OpenglCommandList::copyBufferToTexture(const BufferTextureCopy& copy) {
    const OpenglBuffer* data = nullptr;
    const OpenglTexture* texture = textureCopy(copy, &data);
    if (!texture) return;
    commands_.add([=, to = texture->texture, flat = texture->target == GL_TEXTURE_2D,
                   format = toOpengl(texture->format), from = data->buffer](OpenglState&) {
        const auto level = static_cast<GLint>(copy.mip);
        const auto x = static_cast<GLint>(copy.origin.x);
        const auto y = static_cast<GLint>(copy.origin.y);
        const auto width = static_cast<GLsizei>(copy.size.width);
        const auto height = static_cast<GLsizei>(copy.size.height);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, static_cast<GLint>(copy.bytesPerRow / format.bytes));
        glPixelStorei(GL_UNPACK_IMAGE_HEIGHT, static_cast<GLint>(copy.rowsPerImage));
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, from);
        if (flat) {
            glTextureSubImage2D(to, level, x, y, width, height, format.layout, format.type,
                                toPointer(copy.bufferOffset));
        } else {
            glTextureSubImage3D(to, level, x, y, static_cast<GLint>(copy.origin.zOrLayer), width,
                                height, static_cast<GLsizei>(copy.size.depthOrLayers),
                                format.layout, format.type, toPointer(copy.bufferOffset));
        }
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    });
}

void OpenglCommandList::copyTextureToBuffer(const BufferTextureCopy& copy) {
    const OpenglBuffer* data = nullptr;
    const OpenglTexture* texture = textureCopy(copy, &data);
    if (!texture) return;
    if (copy.bufferOffset > data->size) {
        error("a texture copy starts past the end of its buffer");
        return;
    }
    const uint64_t space = std::min<uint64_t>(data->size - copy.bufferOffset, INT32_MAX);
    commands_.add([=, from = texture->texture, format = toOpengl(texture->format),
                   to = data->buffer](OpenglState&) {
        glPixelStorei(GL_PACK_ROW_LENGTH, static_cast<GLint>(copy.bytesPerRow / format.bytes));
        glPixelStorei(GL_PACK_IMAGE_HEIGHT, static_cast<GLint>(copy.rowsPerImage));
        glBindBuffer(GL_PIXEL_PACK_BUFFER, to);
        glGetTextureSubImage(
            from, static_cast<GLint>(copy.mip), static_cast<GLint>(copy.origin.x),
            static_cast<GLint>(copy.origin.y), static_cast<GLint>(copy.origin.zOrLayer),
            static_cast<GLsizei>(copy.size.width), static_cast<GLsizei>(copy.size.height),
            static_cast<GLsizei>(copy.size.depthOrLayers), format.layout, format.type,
            static_cast<GLsizei>(space), const_cast<void*>(toPointer(copy.bufferOffset)));
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    });
}

void OpenglCommandList::buildAccelStructs(Span<const AccelBuild> /*builds*/) {
    error("OpenGL has no ray tracing");
}

// OpenGL orders everything itself, apart from what shaders write to storage
void OpenglCommandList::barrier(Span<const BufferBarrier> buffers,
                                Span<const TextureBarrier> textures) {
    if (state_ != State::Recording && state_ != State::ComputePass) {
        error("barrier() isn't allowed inside a render pass");
        return;
    }
    constexpr Access kWrites = Access::ComputeWrite | Access::GraphicsWrite;
    GLbitfield bits = 0;
    for (const BufferBarrier& item : buffers) {
        buffer(item.buffer, "barrier()");
        if (hasAny(item.before, kWrites)) bits |= barrierBits(item.after);
    }
    for (const TextureBarrier& item : textures) {
        if (!device_.textures.get(item.texture)) {
            error("barrier() got a texture that doesn't exist");
        }
        if (hasAny(item.before, kWrites)) bits |= barrierBits(item.after);
    }
    if (bits != 0) commands_.add([=](OpenglState&) { glMemoryBarrier(bits); });
}

bool OpenglCommandList::beginTimestamps(const PassTimestamps& timestamps) {
    endQuery_ = 0;
    if (!timestamps.heap) return true;
    const OpenglTimestampHeap* heap = device_.timestampHeaps.get(timestamps.heap);
    if (!heap || timestamps.beginIndex >= heap->queries.size() ||
        timestamps.endIndex >= heap->queries.size()) {
        error("pass timestamps are outside their heap");
        return false;
    }
    endQuery_ = heap->queries[timestamps.endIndex];
    commands_.add([query = heap->queries[timestamps.beginIndex]](OpenglState&) {
        glQueryCounter(query, GL_TIMESTAMP);
    });
    return true;
}

void OpenglCommandList::endTimestamps() {
    if (endQuery_ == 0) return;
    commands_.add([query = endQuery_](OpenglState&) { glQueryCounter(query, GL_TIMESTAMP); });
}

void OpenglCommandList::clearBindings() {
    pipeline_ = nullptr;
    std::fill(std::begin(vertexBuffers_), std::end(vertexBuffers_), VertexSource{});
    indexBuffer_ = {};
    commands_.add([](OpenglState& state) {
        state.pipeline = nullptr;
        std::fill(std::begin(state.groups), std::end(state.groups), nullptr);
    });
}

void OpenglCommandList::beginComputePass(const ComputePassDesc& desc) {
    if (!require(State::Recording, "beginComputePass()")) return;
    if (!beginTimestamps(desc.timestamps)) return;
    clearBindings();
    const Label label(desc.name);
    commands_.add(
        [=](OpenglState&) { glPushDebugGroup(GL_DEBUG_SOURCE_APPLICATION, 0, -1, label.text); });
    state_ = State::ComputePass;
}

void OpenglCommandList::endComputePass() {
    if (!require(State::ComputePass, "endComputePass()")) return;
    commands_.add([](OpenglState&) { glPopDebugGroup(); });
    endTimestamps();
    state_ = State::Recording;
}

void OpenglCommandList::beginRenderPass(const RenderPassDesc& desc) {
    if (!require(State::Recording, "beginRenderPass()")) return;
    if (desc.colors.count > kMaxColorTargets) {
        error("a render pass has too many colour targets");
        return;
    }
    PassStart pass;
    pass.label = Label(desc.name);
    pass.colorCount = static_cast<uint32_t>(desc.colors.count);
    passEnd_ = {};
    passEnd_.colorCount = pass.colorCount;
    const OpenglTextureView* size = nullptr;
    for (uint32_t i = 0; i < pass.colorCount; ++i) {
        const ColorAttachment& item = desc.colors[i];
        const OpenglTextureView* view = device_.views.get(item.view);
        const OpenglTextureView* resolve = device_.views.get(item.resolve);
        if (!view || (item.resolve && !resolve)) {
            error("a render pass got a view that doesn't exist");
            return;
        }
        size = view;
        pass.targets.colors[i] = view->texture;
        pass.colors[i].clears = item.load == LoadOp::Clear;
        pass.colors[i].integer = isInteger(view->format);
        std::copy(std::begin(item.clear), std::end(item.clear), pass.colors[i].clear);
        if (resolve) passEnd_.resolves[i] = resolve->texture;
        if (item.store == StoreOp::DontCare) {
            passEnd_.discards[passEnd_.discardCount++] = GL_COLOR_ATTACHMENT0 + i;
        }
    }
    const OpenglTextureView* depth = device_.views.get(desc.depth.view);
    if (desc.depth.view && !depth) {
        error("a render pass got a depth view that doesn't exist");
        return;
    }
    if (depth) {
        size = depth;
        pass.targets.depth = depth->texture;
        pass.clearsDepth = desc.depth.load == LoadOp::Clear && !desc.depth.readOnly;
        pass.depthClear = desc.depth.clear;
        if (desc.depth.store == StoreOp::DontCare && !desc.depth.readOnly) {
            passEnd_.discards[passEnd_.discardCount++] = GL_DEPTH_ATTACHMENT;
        }
    }
    if (!size) {
        error("a render pass needs at least one target");
        return;
    }
    pass.width = passEnd_.width = size->width;
    pass.height = passEnd_.height = size->height;
    if (!beginTimestamps(desc.timestamps)) return;
    clearBindings();
    commands_.add([=](OpenglState& state) {
        state.drawFramebuffer = state.framebuffers->get(pass.targets);
        startPass(pass, state.drawFramebuffer);
    });
    state_ = State::RenderPass;
}

void OpenglCommandList::endRenderPass() {
    if (!require(State::RenderPass, "endRenderPass()")) return;
    commands_.add([end = passEnd_](OpenglState& state) {
        const auto width = static_cast<GLint>(end.width);
        const auto height = static_cast<GLint>(end.height);
        glScissor(0, 0, width, height);
        for (uint32_t i = 0; i < end.colorCount; ++i) {
            if (end.resolves[i] == 0) continue;
            glNamedFramebufferReadBuffer(state.drawFramebuffer, GL_COLOR_ATTACHMENT0 + i);
            glNamedFramebufferTexture(state.copyFramebuffer, GL_COLOR_ATTACHMENT0, end.resolves[i],
                                      0);
            glBlitNamedFramebuffer(state.drawFramebuffer, state.copyFramebuffer, 0, 0, width,
                                   height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
        if (end.discardCount > 0) {
            glInvalidateNamedFramebufferData(state.drawFramebuffer,
                                             static_cast<GLsizei>(end.discardCount), end.discards);
        }
        glPopDebugGroup();
    });
    endTimestamps();
    state_ = State::Recording;
}

void OpenglCommandList::setPipeline(PipelineHandle pipeline) {
    const auto* found = device_.pipelines.get(pipeline);
    if (!found) {
        error("setPipeline() got a pipeline that doesn't exist");
        return;
    }
    const OpenglPipeline* next = found->get();
    const State needed = next->vertexArray != 0 ? State::RenderPass : State::ComputePass;
    if (!require(needed, "setPipeline()")) return;
    pipeline_ = next;
    verticesChanged_ = true;
    commands_.add([=](OpenglState& state) {
        state.pipeline = next;
        std::fill(std::begin(state.groupChanged), std::end(state.groupChanged), true);
        glUseProgram(next->program);
        if (next->vertexArray != 0) setRenderState(*next);
    });
}

void OpenglCommandList::setBindGroup(uint32_t index, BindGroupHandle group,
                                     Span<const uint32_t> dynamicOffsets) {
    const auto* found = device_.groups.get(group);
    if (!found || !pipeline_ || index >= kMaxBindGroups ||
        (*found)->dynamicCount != dynamicOffsets.count) {
        error("setBindGroup() needs a pipeline, a live group and one offset per dynamic buffer");
        return;
    }
    struct Offsets {
        uint32_t values[kMaxDynamicOffsets] = {};
    } offsets;
    std::copy(dynamicOffsets.begin(), dynamicOffsets.end(), offsets.values);
    commands_.add([=, next = found->get()](OpenglState& state) {
        state.groups[index] = next;
        state.groupChanged[index] = true;
        std::copy(std::begin(offsets.values), std::end(offsets.values),
                  state.dynamicOffsets[index]);
    });
}

void OpenglCommandList::setPushConstants(const void* data, uint32_t size) {
    if (!pipeline_ || size > kMaxPushConstantBytes) {
        error("setPushConstants() needs a pipeline first, and has a limit of 64 bytes");
        return;
    }
    const auto slot = std::find_if(
        pipeline_->slots.begin(), pipeline_->slots.end(),
        [](const OpenglSlot& item) { return item.kind == OpenglSlotKind::PushConstants; });
    if (slot == pipeline_->slots.end()) return;
    const TransientAlloc memory = device_.allocTransient(kMaxPushConstantBytes, kUniformAlignment);
    const OpenglBuffer* source = device_.buffers.get(memory.buffer);
    if (!source) {
        error("setPushConstants() ran out of the frame's memory");
        return;
    }
    std::memcpy(memory.cpu, data, size);
    commands_.add([index = slot->index, buffer = source->buffer,
                   offset = static_cast<GLintptr>(memory.offset)](OpenglState&) {
        glBindBufferRange(GL_UNIFORM_BUFFER, index, buffer, offset, kMaxPushConstantBytes);
    });
}

void OpenglCommandList::dispatch(uint32_t x, uint32_t y, uint32_t z) {
    if (!require(State::ComputePass, "dispatch()")) return;
    if (!pipeline_) {
        error("dispatch() needs a pipeline first");
        return;
    }
    commands_.add([=](OpenglState& state) {
        state.bindGroups();
        glDispatchCompute(x, y, z);
    });
}

void OpenglCommandList::dispatchIndirect(BufferHandle args, uint64_t offset) {
    if (!require(State::ComputePass, "dispatchIndirect()")) return;
    const OpenglBuffer* source = buffer(args, "dispatchIndirect()");
    if (!source || !pipeline_) {
        error("dispatchIndirect() needs a pipeline and a buffer");
        return;
    }
    commands_.add([=, from = source->buffer](OpenglState& state) {
        state.bindGroups();
        glBindBuffer(GL_DISPATCH_INDIRECT_BUFFER, from);
        glDispatchComputeIndirect(static_cast<GLintptr>(offset));
    });
}

void OpenglCommandList::setViewport(float x, float y, float width, float height) {
    if (!require(State::RenderPass, "setViewport()")) return;
    commands_.add([=](OpenglState&) { glViewportIndexedf(0, x, y, width, height); });
}

void OpenglCommandList::setScissor(uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
    if (!require(State::RenderPass, "setScissor()")) return;
    commands_.add([=](OpenglState&) {
        glScissor(static_cast<GLint>(x), static_cast<GLint>(y), static_cast<GLsizei>(width),
                  static_cast<GLsizei>(height));
    });
}

void OpenglCommandList::setVertexBuffer(uint32_t slot, BufferHandle handle, uint64_t offset) {
    if (!require(State::RenderPass, "setVertexBuffer()")) return;
    const OpenglBuffer* source = buffer(handle, "setVertexBuffer()");
    if (!source || slot >= kMaxVertexBuffers) {
        error("setVertexBuffer() needs a buffer, and a slot below 8");
        return;
    }
    vertexBuffers_[slot] = {source->buffer, offset};
    verticesChanged_ = true;
}

void OpenglCommandList::setIndexBuffer(BufferHandle handle, uint64_t offset, IndexType type) {
    if (!require(State::RenderPass, "setIndexBuffer()")) return;
    const OpenglBuffer* source = buffer(handle, "setIndexBuffer()");
    if (!source) return;
    indexBuffer_ = {source->buffer, offset};
    indexEnd_ = handle == device_.transientBuffer() ? device_.transientEnd() : source->size;
    verticesChanged_ = true;
    commands_.add([=](OpenglState& state) {
        state.indexType = type == IndexType::Uint16 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
        state.indexOffset = offset;
    });
}

void OpenglCommandList::bindVertices() {
    if (!verticesChanged_) return;
    verticesChanged_ = false;
    for (uint32_t i = 0; i < pipeline_->vertexBufferCount; ++i) {
        const VertexSource& source = vertexBuffers_[i];
        if (source.buffer == 0) continue;
        commands_.add([=](OpenglState& state) {
            glVertexArrayVertexBuffer(state.pipeline->vertexArray, i, source.buffer,
                                      static_cast<GLintptr>(source.offset),
                                      state.pipeline->strides[i]);
        });
    }
    if (indexBuffer_.buffer == 0) return;
    commands_.add([indices = indexBuffer_.buffer](OpenglState& state) {
        glVertexArrayElementBuffer(state.pipeline->vertexArray, indices);
    });
}

void OpenglCommandList::draw(const DrawArgs& args) {
    if (!requireDraw("draw()")) return;
    commands_.add([=](OpenglState& state) {
        state.bindGroups();
        glDrawArraysInstancedBaseInstance(
            state.pipeline->topology, static_cast<GLint>(args.firstVertex),
            static_cast<GLsizei>(args.vertexCount), static_cast<GLsizei>(args.instanceCount),
            args.firstInstance);
    });
}

void OpenglCommandList::drawIndexed(const DrawIndexedArgs& args) {
    if (!requireDraw("drawIndexed()")) return;
    commands_.add([=](OpenglState& state) {
        state.bindGroups();
        const uint64_t bytes = state.indexType == GL_UNSIGNED_SHORT ? 2 : 4;
        glDrawElementsInstancedBaseVertexBaseInstance(
            state.pipeline->topology, static_cast<GLsizei>(args.indexCount), state.indexType,
            toPointer(state.indexOffset + args.firstIndex * bytes),
            static_cast<GLsizei>(args.instanceCount), args.baseVertex, args.firstInstance);
    });
}

// OpenGL ignores the index buffer's offset here, so move the indices to the start of another one
void OpenglCommandList::moveIndices() {
    if (indexBuffer_.offset == 0) return;
    commands_.add([source = indexBuffer_, end = indexEnd_](OpenglState& state) {
        const auto size = static_cast<GLsizeiptr>(end - source.offset);
        glNamedBufferData(state.indexCopy, size, nullptr, GL_STREAM_COPY);
        glCopyNamedBufferSubData(source.buffer, state.indexCopy,
                                 static_cast<GLintptr>(source.offset), 0, size);
        glVertexArrayElementBuffer(state.pipeline->vertexArray, state.indexCopy);
    });
    verticesChanged_ = true;
}

void OpenglCommandList::drawIndexedIndirect(BufferHandle args, uint64_t offset,
                                            uint32_t drawCount) {
    const OpenglBuffer* source = buffer(args, "drawIndexedIndirect()");
    if (!source || !requireDraw("drawIndexedIndirect()")) return;
    moveIndices();
    commands_.add([=, from = source->buffer](OpenglState& state) {
        state.bindGroups();
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, from);
        glMultiDrawElementsIndirect(state.pipeline->topology, state.indexType, toPointer(offset),
                                    static_cast<GLsizei>(drawCount), sizeof(DrawIndexedArgs));
    });
}

void OpenglCommandList::drawIndexedIndirectCount(BufferHandle args, uint64_t offset,
                                                 BufferHandle count, uint64_t countOffset,
                                                 uint32_t maxDraws) {
    const OpenglBuffer* source = buffer(args, "drawIndexedIndirectCount()");
    const OpenglBuffer* counts = buffer(count, "drawIndexedIndirectCount()");
    if (!source || !counts || !requireDraw("drawIndexedIndirectCount()")) return;
    moveIndices();
    commands_.add([=, from = source->buffer, counts = counts->buffer](OpenglState& state) {
        state.bindGroups();
        glBindBuffer(GL_DRAW_INDIRECT_BUFFER, from);
        glBindBuffer(GL_PARAMETER_BUFFER, counts);
        const auto multiDraw = glMultiDrawElementsIndirectCount
                                   ? glMultiDrawElementsIndirectCount
                                   : glMultiDrawElementsIndirectCountARB;
        multiDraw(state.pipeline->topology, state.indexType, toPointer(offset),
                  static_cast<GLintptr>(countOffset), static_cast<GLsizei>(maxDraws),
                  sizeof(DrawIndexedArgs));
    });
}

void OpenglCommandList::drawMesh(const DispatchArgs& /*args*/) {
    error("OpenGL has no mesh shaders");
}

void OpenglCommandList::drawMeshIndirect(BufferHandle /*args*/, uint64_t /*offset*/,
                                         uint32_t /*drawCount*/) {
    error("OpenGL has no mesh shaders");
}

void OpenglCommandList::drawMeshIndirectCount(BufferHandle /*args*/, uint64_t /*offset*/,
                                              BufferHandle /*count*/, uint64_t /*countOffset*/,
                                              uint32_t /*maxDraws*/) {
    error("OpenGL has no mesh shaders");
}

TransientAlloc OpenglCommandList::allocTransient(uint64_t size, uint32_t alignment) {
    return device_.allocTransient(size, std::max(alignment, 4u));
}

void OpenglCommandList::pushDebugGroup(const char* name) {
    const Label label(name);
    commands_.add(
        [=](OpenglState&) { glPushDebugGroup(GL_DEBUG_SOURCE_APPLICATION, 0, -1, label.text); });
}

void OpenglCommandList::popDebugGroup() {
    commands_.add([](OpenglState&) { glPopDebugGroup(); });
}

}
