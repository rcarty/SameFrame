#include <spirv_cross_c.h>

#include <algorithm>
#include <cctype>
#include <cstring>

#include "opengl/opengl_internal.h"

namespace sameframe {

namespace {

const char* prefix(ShaderStage stage) {
    if (stage == ShaderStage::Vertex) return "vertex_";
    return stage == ShaderStage::Fragment ? "fragment_" : "compute_";
}

// its acos() is 16 times less accurate than its asin(), and it can mix up a uint and its int
constexpr const char* kNvidiaFixes = R"(
#define acos(x) (1.57079633 - asin(x))
#define SIGNED(I, U, F, B) \
    I asSigned(U x) { return I(x ^ 0x80000000u) ^ int(0x80000000u); } \
    I asSigned(I x) { return x; } \
    I asSigned(F x) { return I(x); } \
    I asSigned(B x) { return I(x); }
SIGNED(int, uint, float, bool)
SIGNED(ivec2, uvec2, vec2, bvec2)
SIGNED(ivec3, uvec3, vec3, bvec3)
SIGNED(ivec4, uvec4, vec4, bvec4)
)";

// whether there's a comma before the bracket that closes these
bool hasManyArguments(const std::string& glsl, size_t at) {
    for (int depth = 0; at < glsl.size() && depth >= 0; ++at) {
        const char c = glsl[at];
        if (c == ',' && depth == 0) return true;
        if (c == '(' || c == '[') ++depth;
        if (c == ')' || c == ']') --depth;
    }
    return false;
}

void useSignedCasts(std::string* glsl) {
    for (const std::string cast : {"float(int(", "vec2(ivec2(", "vec3(ivec3(", "vec4(ivec4("}) {
        const size_t outer = cast.find('(') + 1;
        for (size_t at = glsl->find(cast); at != std::string::npos; at = glsl->find(cast, at)) {
            const size_t arguments = at + cast.size();
            // uvec4(ivec4()) ends the same way, but has no floats in it
            const bool isOther =
                at > 0 && std::isalnum(static_cast<unsigned char>((*glsl)[at - 1]));
            if (isOther || hasManyArguments(*glsl, arguments)) {
                at = arguments;
                continue;
            }
            glsl->replace(at + outer, cast.size() - outer, "asSigned(");
        }
    }
}

class Translator {
public:
    Translator(ShaderStage stage, std::vector<OpenglSlot>* slots) : stage_(stage), slots_(slots) {
        spvc_context_create(&context_);
    }
    ~Translator() { spvc_context_destroy(context_); }
    Translator(const Translator&) = delete;
    Translator& operator=(const Translator&) = delete;

    bool run(const std::vector<SpvId>& code, const GlslOptions& options, std::string* glsl) {
        const char* text = nullptr;
        if (!load(code) || !combineSamplers() || !numberResources() ||
            // without it, level 0 of a shadow map array becomes textureGrad(), which is slow
            (options.hasShadowLod &&
             spvc_compiler_require_extension(compiler_, kShadowLod) != SPVC_SUCCESS) ||
            spvc_compiler_add_header_line(compiler_, options.isNvidia ? kNvidiaFixes : "") !=
                SPVC_SUCCESS ||
            spvc_compiler_compile(compiler_, &text) != SPVC_SUCCESS) {
            return false;
        }
        *glsl = text;
        if (options.isNvidia) useSignedCasts(glsl);
        return true;
    }

    const char* error() const { return spvc_context_get_last_error_string(context_); }

private:
    bool load(const std::vector<SpvId>& code) {
        spvc_parsed_ir parsed = nullptr;
        spvc_compiler_options options = nullptr;
        spvc_set active = nullptr;
        if (spvc_context_parse_spirv(context_, code.data(), code.size(), &parsed) != SPVC_SUCCESS ||
            spvc_context_create_compiler(context_, SPVC_BACKEND_GLSL, parsed,
                                         SPVC_CAPTURE_MODE_TAKE_OWNERSHIP,
                                         &compiler_) != SPVC_SUCCESS ||
            spvc_compiler_create_compiler_options(compiler_, &options) != SPVC_SUCCESS) {
            return false;
        }
        spvc_compiler_options_set_uint(options, SPVC_COMPILER_OPTION_GLSL_VERSION, 450);
        spvc_compiler_options_set_bool(options, SPVC_COMPILER_OPTION_GLSL_ES, SPVC_FALSE);
        spvc_compiler_options_set_bool(
            options, SPVC_COMPILER_OPTION_GLSL_EMIT_PUSH_CONSTANT_AS_UNIFORM_BUFFER, SPVC_TRUE);
        // glClipControl() can flip too, but then Mesa fills the wrong side of some edges
        spvc_compiler_options_set_bool(options, SPVC_COMPILER_OPTION_FLIP_VERTEX_Y, SPVC_TRUE);
        return spvc_compiler_install_compiler_options(compiler_, options) == SPVC_SUCCESS &&
               spvc_compiler_get_active_interface_variables(compiler_, &active) == SPVC_SUCCESS &&
               spvc_compiler_create_shader_resources_for_active_variables(compiler_, &resources_,
                                                                          active) == SPVC_SUCCESS &&
               spvc_compiler_set_enabled_interface_variables(compiler_, active) == SPVC_SUCCESS;
    }

    // OpenGL has no separate textures and samplers
    bool combineSamplers() {
        spvc_variable_id none = 0;
        const spvc_combined_image_sampler* pairs = nullptr;
        size_t count = 0;
        if (spvc_compiler_build_dummy_sampler_for_combined_images(compiler_, &none) !=
                SPVC_SUCCESS ||
            spvc_compiler_build_combined_image_samplers(compiler_) != SPVC_SUCCESS ||
            spvc_compiler_get_combined_image_samplers(compiler_, &pairs, &count) != SPVC_SUCCESS) {
            return false;
        }
        for (size_t i = 0; i < count; ++i) {
            OpenglSlot slot = slotOf(OpenglSlotKind::Texture, pairs[i].image_id);
            if (pairs[i].sampler_id != none) {
                const OpenglSlot sampler = slotOf(OpenglSlotKind::Texture, pairs[i].sampler_id);
                slot.samplerSet = sampler.set;
                slot.samplerBinding = sampler.binding;
            }
            const std::string name = "texture" + std::to_string(number(slot, pairs[i].combined_id));
            rename(pairs[i].combined_id, name.c_str());
        }
        return true;
    }

    bool numberResources() {
        return numberAll(SPVC_RESOURCE_TYPE_PUSH_CONSTANT, OpenglSlotKind::PushConstants) &&
               numberAll(SPVC_RESOURCE_TYPE_UNIFORM_BUFFER, OpenglSlotKind::Uniform) &&
               numberAll(SPVC_RESOURCE_TYPE_STORAGE_BUFFER, OpenglSlotKind::Storage) &&
               numberAll(SPVC_RESOURCE_TYPE_STORAGE_IMAGE, OpenglSlotKind::Image);
    }

    bool numberAll(spvc_resource_type type, OpenglSlotKind kind) {
        const spvc_reflected_resource* list = nullptr;
        size_t count = 0;
        if (spvc_resources_get_resource_list_for_type(resources_, type, &list, &count) !=
            SPVC_SUCCESS) {
            return false;
        }
        for (size_t i = 0; i < count; ++i) {
            const OpenglSlot slot =
                kind == OpenglSlotKind::PushConstants ? OpenglSlot{kind} : slotOf(kind, list[i].id);
            number(slot, list[i].id);
            // stages share one set of names, and may not agree on what's inside a block
            rename(list[i].id, list[i].name);
            if (kind != OpenglSlotKind::Image) rename(list[i].base_type_id, list[i].name);
        }
        return true;
    }

    OpenglSlot slotOf(OpenglSlotKind kind, spvc_variable_id id) const {
        OpenglSlot slot;
        slot.kind = kind;
        slot.set = spvc_compiler_get_decoration(compiler_, id, SpvDecorationDescriptorSet);
        slot.binding = spvc_compiler_get_decoration(compiler_, id, SpvDecorationBinding);
        return slot;
    }

    GLuint number(OpenglSlot slot, spvc_variable_id id) {
        // push constants are uniforms too
        const auto space = [](OpenglSlotKind kind) {
            return kind == OpenglSlotKind::PushConstants ? OpenglSlotKind::Uniform : kind;
        };
        const auto same = [&](const OpenglSlot& other) {
            return other.kind == slot.kind && other.set == slot.set &&
                   other.binding == slot.binding && other.samplerSet == slot.samplerSet &&
                   other.samplerBinding == slot.samplerBinding;
        };
        const auto found = std::find_if(slots_->begin(), slots_->end(), same);
        if (found == slots_->end()) {
            slot.index = static_cast<GLuint>(std::count_if(
                slots_->begin(), slots_->end(),
                [&](const OpenglSlot& other) { return space(other.kind) == space(slot.kind); }));
            slots_->push_back(slot);
        } else {
            slot.index = found->index;
        }
        spvc_compiler_set_decoration(compiler_, id, SpvDecorationBinding, slot.index);
        return slot.index;
    }

    void rename(SpvId id, const char* name) {
        spvc_compiler_set_name(compiler_, id, (std::string(prefix(stage_)) + name).c_str());
    }

    ShaderStage stage_;
    std::vector<OpenglSlot>* slots_;
    spvc_context context_ = nullptr;
    spvc_compiler compiler_ = nullptr;
    spvc_resources resources_ = nullptr;
};

}

bool translateShader(const ShaderCode& shader, ShaderStage stage, const GlslOptions& options,
                     std::vector<OpenglSlot>* slots, std::string* glsl, std::string* error) {
    if (shader.code.count == 0 || shader.code.count % sizeof(SpvId) != 0) {
        *error = "it has no SPIR-V";
        return false;
    }
    std::vector<SpvId> code(shader.code.count / sizeof(SpvId));
    std::memcpy(code.data(), shader.code.data, shader.code.count);
    Translator translator(stage, slots);
    if (translator.run(avoidTranslatorBugs(code), options, glsl)) return true;
    *error = translator.error();
    return false;
}

}
