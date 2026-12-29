#include "shader/shader_compiler.h"

#include <slang-com-ptr.h>
#include <slang.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>
#include <utility>

#include "shader/shader_text.h"

namespace sameframe {

namespace {

using Kind = slang::TypeReflection::Kind;
using Scalar = slang::TypeReflection::ScalarType;
using Category = slang::ParameterCategory;

struct Target {
    SlangCompileTarget format = SLANG_TARGET_UNKNOWN;
    const char* profile = "";
};

Target targetFor(Backend backend) {
    switch (backend) {
        case Backend::Vulkan:
        case Backend::OpenGL:
            return {SLANG_SPIRV, "spirv_1_5"};
        case Backend::D3D12:
            return {SLANG_DXIL, "sm_6_6"};
        case Backend::WebGPU:
            return {SLANG_WGSL, ""};
        case Backend::Metal:
            return {SLANG_METAL, ""};
    }
    return {};
}

ShaderStage stageOf(SlangStage stage) {
    switch (stage) {
        case SLANG_STAGE_VERTEX:
            return ShaderStage::Vertex;
        case SLANG_STAGE_FRAGMENT:
            return ShaderStage::Fragment;
        case SLANG_STAGE_COMPUTE:
            return ShaderStage::Compute;
        case SLANG_STAGE_AMPLIFICATION:
            return ShaderStage::Task;
        case SLANG_STAGE_MESH:
            return ShaderStage::Mesh;
        default:
            return ShaderStage::None;
    }
}

ShaderStage without(ShaderStage stages, ShaderStage unwanted) {
    return static_cast<ShaderStage>(static_cast<uint32_t>(stages) &
                                    ~static_cast<uint32_t>(unwanted));
}

bool isFile(const std::string& name) { return std::filesystem::path(name).extension() == ".slang"; }

std::string folderOf(const std::string& file) {
    const std::string folder = std::filesystem::path(file).parent_path().string();
    return folder.empty() ? "." : folder;
}

void makeWriteOnly(std::vector<uint8_t>* wgsl) {
    std::string text(wgsl->begin(), wgsl->end());
    replaceAll(&text, "<rgba32float, read_write>", "<rgba32float, write>");
    wgsl->assign(text.begin(), text.end());
}

void append(std::string* messages, slang::IBlob* blob) {
    if (!blob) return;
    messages->append(static_cast<const char*>(blob->getBufferPointer()), blob->getBufferSize());
}

bool fail(std::string* messages, const char* name, const char* problem) {
    *messages += std::string(name ? name : "?") + ": " + problem + "\n";
    return false;
}

struct MetalSize {
    uint32_t bytes = 0;
    uint32_t alignment = 1;
};

uint32_t alignTo(uint32_t size, uint32_t alignment) {
    return (size + alignment - 1) / alignment * alignment;
}

// fixMetal() changes constant buffers, but Slang doesn't count handles in either kind
MetalSize metalSize(slang::TypeLayoutReflection* type, bool isUniform) {
    const MetalSize known = {static_cast<uint32_t>(type->getSize()),
                             static_cast<uint32_t>(std::max(type->getAlignment(), 1))};
    switch (type->getKind()) {
        case Kind::Scalar:
            if (!isUniform) return known;
            return {std::max(known.bytes, 4u), std::max(known.alignment, 4u)};
        case Kind::Vector:
            if (!isUniform || type->getColumnCount() != 3) return known;
            return {known.bytes / 4 * 3, known.alignment};
        case Kind::Matrix:
        case Kind::Array:
            return known;
        case Kind::Struct:
            break;
        default:  // bindless handles
            return {8, 8};
    }
    MetalSize total;
    for (unsigned i = 0; i < type->getFieldCount(); ++i) {
        const MetalSize field = metalSize(type->getFieldByIndex(i)->getTypeLayout(), isUniform);
        total.bytes = alignTo(total.bytes, field.alignment) + field.bytes;
        total.alignment = std::max(total.alignment, field.alignment);
    }
    total.bytes = alignTo(total.bytes, total.alignment);
    return total;
}

bool holdsHandle(slang::TypeLayoutReflection* type) {
    const Kind kind = type->getKind();
    if (kind == Kind::Resource || kind == Kind::SamplerState) return true;
    if (kind == Kind::Array) return holdsHandle(type->getElementTypeLayout());
    if (kind != Kind::Struct) return false;
    for (unsigned i = 0; i < type->getFieldCount(); ++i) {
        if (holdsHandle(type->getFieldByIndex(i)->getTypeLayout())) return true;
    }
    return false;
}

uint32_t uniformBytes(slang::TypeLayoutReflection* type, Backend backend) {
    if (backend == Backend::Metal) return metalSize(type, true).bytes;
    return static_cast<uint32_t>(type->getSize());
}

bool readParam(slang::VariableLayoutReflection* field, ShaderParam* out) {
    slang::TypeReflection* type = field->getType();
    if (type->getKind() != Kind::Scalar && type->getKind() != Kind::Vector) return false;
    switch (type->getScalarType()) {
        case Scalar::Float32:
            out->type = ParamType::Float;
            break;
        case Scalar::Int32:
            out->type = ParamType::Int;
            break;
        case Scalar::UInt32:
            out->type = ParamType::Uint;
            break;
        case Scalar::Bool:
            out->type = ParamType::Bool;
            break;
        default:
            return false;
    }
    out->name = field->getName();
    out->components = type->getKind() == Kind::Vector ? type->getColumnCount() : 1;
    out->offset = static_cast<uint32_t>(field->getOffset());
    slang::VariableReflection* variable = field->getVariable();
    for (unsigned i = 0; i < variable->getUserAttributeCount(); ++i) {
        slang::Attribute* attribute = variable->getUserAttributeByIndex(i);
        float values[3] = {};
        for (uint32_t k = 0; k < std::min(attribute->getArgumentCount(), 3u); ++k) {
            attribute->getArgumentValueFloat(k, &values[k]);
        }
        if (std::strcmp(attribute->getName(), "Group") == 0) {
            size_t size = 0;
            const char* text = attribute->getArgumentValueString(0, &size);
            if (text) out->group.assign(text, size);
        } else if (std::strcmp(attribute->getName(), "Range") == 0) {
            out->hasRange = true;
            out->min = values[0];
            out->max = values[1];
            std::fill(std::begin(out->value), std::end(out->value), values[2]);
        } else if (std::strcmp(attribute->getName(), "Color") == 0) {
            out->isColor = out->type == ParamType::Float && out->components >= 3;
            std::copy(std::begin(values), std::end(values), out->value);
            out->value[3] = 1.0f;
        }
    }
    return true;
}

bool readParams(slang::VariableLayoutReflection* buffer, Backend backend, ShaderProgram* out,
                std::string* messages) {
    slang::TypeLayoutReflection* type = buffer->getTypeLayout()->getElementTypeLayout();
    if (type->getKind() != Kind::Struct) return fail(messages, buffer->getName(), "not a struct");
    // D3D12 leaves off the padding at the end
    out->paramsBytes = alignTo(uniformBytes(type, backend), 16);
    uint32_t metalEnd = 0;
    for (unsigned i = 0; i < type->getFieldCount(); ++i) {
        slang::VariableLayoutReflection* field = type->getFieldByIndex(i);
        ShaderParam param;
        if (!out->params.empty()) param.group = out->params.back().group;
        if (!readParam(field, &param)) {
            return fail(messages, field->getName(), "params can only be 32-bit values and vectors");
        }
        if (backend == Backend::Metal) {
            const MetalSize size = metalSize(field->getTypeLayout(), true);
            param.offset = alignTo(metalEnd, size.alignment);
            metalEnd = param.offset + size.bytes;
        }
        out->params.push_back(std::move(param));
    }
    return true;
}

bool readTexture(slang::TypeReflection* type, BindGroupLayoutEntry* out) {
    const unsigned shape = type->getResourceShape();
    const bool array = (shape & SLANG_TEXTURE_ARRAY_FLAG) != 0;
    switch (shape & SLANG_RESOURCE_BASE_SHAPE_MASK) {
        case SLANG_TEXTURE_2D:
            out->textureKind = array ? TextureKind::Tex2DArray : TextureKind::Tex2D;
            break;
        case SLANG_TEXTURE_3D:
            out->textureKind = TextureKind::Tex3D;
            break;
        case SLANG_TEXTURE_CUBE:
            out->textureKind = TextureKind::TexCube;
            break;
        default:
            return false;
    }
    out->type = BindingType::SampledTexture;
    const Scalar scalar = type->getResourceResultType()->getScalarType();
    if ((shape & SLANG_TEXTURE_SHADOW_FLAG) != 0) {
        out->sampleType = SampleType::Depth;
    } else if (scalar == Scalar::UInt32) {
        out->sampleType = SampleType::Uint;
    }
    return scalar == Scalar::Float32 || scalar == Scalar::UInt32;
}

// Slang calls an RWTexture2D read_write in WGSL, which only a few formats allow, so these are
// write-only
bool readStorageTexture(slang::VariableLayoutReflection* field, BindGroupLayoutEntry* out) {
    slang::TypeReflection* type = field->getType();
    slang::TypeReflection* element = type->getResourceResultType();
    const SlangImageFormat format = field->getImageFormat();
    if (!readTexture(type, out) || out->sampleType != SampleType::Float) return false;
    if (out->textureKind == TextureKind::TexCube || element->getColumnCount() != 4) return false;
    out->type = BindingType::StorageTextureWrite;
    out->storageFormat =
        format == SLANG_IMAGE_FORMAT_rgba16f ? Format::RGBA16Float : Format::RGBA32Float;
    return format == SLANG_IMAGE_FORMAT_unknown || format == SLANG_IMAGE_FORMAT_rgba32f ||
           format == SLANG_IMAGE_FORMAT_rgba16f;
}

bool readResource(slang::VariableLayoutReflection* field, BindGroupLayoutEntry* out) {
    slang::TypeLayoutReflection* layout = field->getTypeLayout();
    slang::TypeReflection* type = field->getType();
    if (type->getKind() == Kind::ConstantBuffer) {
        out->type = BindingType::UniformBufferDynamic;
        return true;
    }
    if (type->getKind() == Kind::SamplerState) {
        const bool compares = std::strcmp(type->getName(), "SamplerComparisonState") == 0;
        out->type = compares ? BindingType::ComparisonSampler : BindingType::Sampler;
        return true;
    }
    if (type->getKind() != Kind::Resource) return false;
    const bool writable = type->getResourceAccess() != SLANG_RESOURCE_ACCESS_READ;
    const unsigned shape = type->getResourceShape() & SLANG_RESOURCE_BASE_SHAPE_MASK;
    if (shape == SLANG_ACCELERATION_STRUCTURE) {
        out->type = BindingType::AccelStruct;
        return true;
    }
    if (shape != SLANG_STRUCTURED_BUFFER && shape != SLANG_BYTE_ADDRESS_BUFFER) {
        if (writable) return readStorageTexture(field, out);
        return readTexture(type, out);
    }
    out->type = writable ? BindingType::StorageBufferReadWrite : BindingType::StorageBufferRead;
    if (shape == SLANG_STRUCTURED_BUFFER) {
        out->structStride = static_cast<uint32_t>(layout->getElementTypeLayout()->getStride());
    }
    return true;
}

uint32_t intArgument(slang::Attribute* attribute, uint32_t index) {
    int value = 0;
    attribute->getArgumentValueInt(index, &value);
    return static_cast<uint32_t>(std::max(value, 0));
}

void readAttributes(slang::VariableReflection* variable, ShaderBinding* out) {
    for (unsigned i = 0; i < variable->getUserAttributeCount(); ++i) {
        slang::Attribute* attribute = variable->getUserAttributeByIndex(i);
        const std::string name = attribute->getName();
        if (name == "File") {
            size_t size = 0;
            const char* text = attribute->getArgumentValueString(0, &size);
            if (text) out->file.assign(text, size);
        }
        if (name == "Count") out->count = intArgument(attribute, 0);
        out->perPixel = out->perPixel || name == "PerPixel";
        out->nearest = out->nearest || name == "Nearest";
        out->clamp = out->clamp || name == "Clamp";
    }
}

void readThreads(slang::FunctionReflection* function, ShaderEntryPoint* out) {
    for (unsigned i = 0; i < function->getUserAttributeCount(); ++i) {
        slang::Attribute* attribute = function->getUserAttributeByIndex(i);
        if (std::strcmp(attribute->getName(), "Run") != 0) continue;
        for (uint32_t k = 0; k < 3; ++k) out->threads[k] = std::max(intArgument(attribute, k), 1u);
    }
}

// files stay next to the shader, so a test case can hold copies of them
bool findFiles(const std::string& folder, ShaderProgram* out, std::string* messages) {
    for (ShaderGroup& group : out->groups) {
        for (ShaderBinding& binding : group.bindings) {
            if (binding.file.empty()) continue;
            const std::filesystem::path path =
                std::filesystem::path(binding.file).lexically_normal();
            if (path.has_root_path() || *path.begin() == "..") {
                return fail(messages, binding.name.c_str(),
                            "keep its file in the shader's folder, or a folder inside it");
            }
            binding.file = (std::filesystem::path(folder) / path).string();
            if (std::find(out->files.begin(), out->files.end(), binding.file) == out->files.end()) {
                out->files.push_back(binding.file);
            }
        }
    }
    return true;
}

bool readGroup(slang::VariableLayoutReflection* block, Backend backend, ShaderStage stages,
               ShaderProgram* out, std::string* messages) {
    const bool isMetal = backend == Backend::Metal;
    ShaderGroup group;
    group.name = block->getName();
    group.nativeSpace =
        isMetal ? block->getBindingIndex()
                : static_cast<uint32_t>(block->getOffset(Category::SubElementRegisterSpace));
    slang::TypeLayoutReflection* type = block->getTypeLayout()->getElementTypeLayout();
    if (type->getKind() != Kind::Struct) return fail(messages, block->getName(), "not a struct");
    for (unsigned i = 0; i < type->getFieldCount(); ++i) {
        slang::VariableLayoutReflection* field = type->getFieldByIndex(i);
        BindGroupLayoutEntry entry;
        if ((!isMetal && field->getCategoryCount() != 1) || !readResource(field, &entry)) {
            return fail(messages, field->getName(), "this kind of binding isn't supported yet");
        }
        entry.slot = i;
        entry.nativeSlot = i;
        if (isMetal) {
            // these are the fields of a struct, where each takes 8 bytes
            slang::TypeLayoutReflection* element = field->getTypeLayout()->getElementTypeLayout();
            if (element && holdsHandle(element)) {
                out->bindless = true;
                if (entry.structStride > 0) entry.structStride = metalSize(element, false).bytes;
            }
        } else {
            const Category category = field->getCategoryByIndex(0);
            entry.nativeSlot = static_cast<uint32_t>(field->getOffset(category));
            if (category == Category::DescriptorTableSlot) entry.slot = entry.nativeSlot;
        }
        entry.stages = stages;
        // WebGPU won't show writable storage to a vertex shader
        if (entry.type == BindingType::StorageBufferReadWrite ||
            entry.type == BindingType::StorageTextureWrite) {
            entry.stages = without(stages, ShaderStage::Vertex);
        }
        group.entries.push_back(entry);
        ShaderBinding binding;
        binding.name = field->getName();
        if (entry.type == BindingType::UniformBufferDynamic) {
            binding.bytes = uniformBytes(field->getTypeLayout()->getElementTypeLayout(), backend);
        }
        readAttributes(field->getVariable(), &binding);
        group.bindings.push_back(std::move(binding));
        if (std::strcmp(field->getName(), "params") == 0 &&
            entry.type == BindingType::UniformBufferDynamic &&
            !readParams(field, backend, out, messages)) {
            return false;
        }
    }
    out->groups.push_back(std::move(group));
    return true;
}

// desktop Dawn lets these through, but browsers don't
bool holdsArray(slang::TypeReflection* type) {
    if (type->getKind() == Kind::Array || type->getKind() == Kind::Matrix) return true;
    if (type->getKind() != Kind::Struct) return false;
    for (unsigned i = 0; i < type->getFieldCount(); ++i) {
        if (holdsArray(type->getFieldByIndex(i)->getType())) return true;
    }
    return false;
}

bool readLayout(slang::ProgramLayout* layout, Backend backend, ShaderProgram* out,
                std::string* messages) {
    ShaderStage stages = ShaderStage::None;
    for (unsigned i = 0; i < layout->getEntryPointCount(); ++i) {
        slang::EntryPointReflection* reflection = layout->getEntryPointByIndex(i);
        ShaderEntryPoint entry;
        entry.name = reflection->getName();
        entry.stage = stageOf(reflection->getStage());
        if (entry.stage == ShaderStage::None) {
            return fail(messages, reflection->getName(), "this shader stage isn't supported");
        }
        const bool isMesh = hasAny(entry.stage, ShaderStage::Task | ShaderStage::Mesh);
        if (isMesh && (backend == Backend::WebGPU || backend == Backend::OpenGL)) {
            return fail(messages, reflection->getName(), "this backend has no mesh shaders");
        }
        if (isMesh || entry.stage == ShaderStage::Compute) {
            SlangUInt size[3] = {1, 1, 1};
            reflection->getComputeThreadGroupSize(3, size);
            for (int k = 0; k < 3; ++k) entry.workgroupSize[k] = static_cast<uint32_t>(size[k]);
            readThreads(reflection->getFunction(), &entry);
        }
        stages = stages | entry.stage;
        out->entryPoints.push_back(std::move(entry));
    }
    for (unsigned i = 0; i < layout->getParameterCount(); ++i) {
        slang::VariableLayoutReflection* parameter = layout->getParameterByIndex(i);
        slang::TypeLayoutReflection* type = parameter->getTypeLayout();
        if (type->getKind() == Kind::ParameterBlock) {
            if (!readGroup(parameter, backend, stages, out, messages)) return false;
        } else if (type->getKind() == Kind::ConstantBuffer) {
            if (backend == Backend::WebGPU && holdsArray(type->getElementTypeLayout()->getType())) {
                return fail(messages, parameter->getName(),
                            "WebGPU push constants can't hold matrices or arrays, use PushMatrix");
            }
            out->pushConstantBytes = uniformBytes(type->getElementTypeLayout(), backend);
            if (backend == Backend::Metal && holdsHandle(type->getElementTypeLayout())) {
                out->bindless = true;
            }
            out->pushConstantNativeSlot =
                backend == Backend::Metal
                    ? static_cast<uint32_t>(parameter->getOffset(Category::ConstantBuffer))
                    : parameter->getBindingIndex();
        } else {
            return fail(messages, parameter->getName(), "put this in a ParameterBlock");
        }
    }
    return true;
}

bool usesBindless(slang::IComponentType* program, SlangInt entry) {
    Slang::ComPtr<slang::IMetadata> metadata;
    if (SLANG_FAILED(program->getEntryPointMetadata(entry, 0, metadata.writeRef())) || !metadata) {
        return false;
    }
    auto* bindless = static_cast<slang::IBindlessResourceMetadata*>(
        metadata->castAs(slang::IBindlessResourceMetadata::getTypeGuid()));
    return bindless && bindless->usesBindlessResourceHeap();
}

}

struct ShaderCompiler::Impl {
    std::string directory;
    Slang::ComPtr<slang::IGlobalSession> global;
};

ShaderCompiler::ShaderCompiler(std::string directory) : impl_(std::make_unique<Impl>()) {
    impl_->directory = std::move(directory);
}

ShaderCompiler::~ShaderCompiler() = default;

std::string ShaderCompiler::path(const char* name) const {
    return isFile(name) ? name : impl_->directory + "/" + name + ".slang";
}

std::vector<std::string> ShaderCompiler::nearbyFiles(const char* name) const {
    std::vector<std::string> folders = {impl_->directory};
    if (isFile(name)) folders.push_back(folderOf(name));
    std::vector<std::string> files;
    for (const std::string& folder : folders) {
        std::error_code error;
        std::filesystem::directory_iterator file(folder, error);
        for (; !error && file != std::filesystem::directory_iterator(); file.increment(error)) {
            if (isFile(file->path().string())) files.push_back(file->path().string());
        }
    }
    return files;
}

std::string ShaderCompiler::version() { return spGetBuildTagString(); }

bool ShaderCompiler::compile(Backend backend, const char* name, ShaderProgram* out,
                             std::string* messages) {
    if (!impl_->global && SLANG_FAILED(slang::createGlobalSession(impl_->global.writeRef()))) {
        return fail(messages, name, "can't start Slang");
    }
    const Target format = targetFor(backend);
    slang::CompilerOptionEntry options[3];
    options[0].name = slang::CompilerOptionName::VulkanUseEntryPointName;
    options[0].value.intValue0 = 1;
    options[1].name = slang::CompilerOptionName::BindlessSpaceIndex;
    options[1].value.intValue0 = static_cast<int>(kMaxBindGroups);
    // without this, Slang warns about shaders that trace rays
    options[2].name = slang::CompilerOptionName::Capability;
    options[2].value.intValue0 = impl_->global->findCapability("spvRayQueryKHR");
    slang::TargetDesc target;
    target.format = format.format;
    target.profile = impl_->global->findProfile(format.profile);
    target.compilerOptionEntries = options;
    target.compilerOptionEntryCount = backend == Backend::Vulkan ? 3 : 2;
    // a file of your own finds the files next to it first
    const std::string folder = isFile(name) ? folderOf(name) : impl_->directory;
    const char* const paths[] = {folder.c_str(), impl_->directory.c_str()};
    // Slang adds what a shader needs to the profile, and has no "precise" for Metal
    slang::CompilerOptionEntry quiet[2];
    for (slang::CompilerOptionEntry& entry : quiet) {
        entry.name = slang::CompilerOptionName::DisableWarning;
        entry.value.kind = slang::CompilerOptionValueKind::String;
    }
    quiet[0].value.stringValue0 = "41012";
    quiet[1].value.stringValue0 = "56005";
    slang::SessionDesc desc;
    desc.compilerOptionEntries = quiet;
    desc.compilerOptionEntryCount = 2;
    desc.targets = &target;
    desc.targetCount = 1;
    desc.defaultMatrixLayoutMode = SLANG_MATRIX_LAYOUT_COLUMN_MAJOR;
    desc.searchPaths = paths;
    desc.searchPathCount = 2;
    // what the API has, though some GPUs don't
    const bool isBasic = backend == Backend::WebGPU || backend == Backend::OpenGL;
    const char* const hasExtras = isBasic ? "0" : "1";
    // Metal only has plain ddx(), which is the fine one on Apple's GPUs
    const slang::PreprocessorMacroDesc macros[] = {{"BINDLESS", hasExtras},
                                                   {"RAY_QUERY", hasExtras},
                                                   {"ddx_fine", "ddx"},
                                                   {"ddy_fine", "ddy"}};
    desc.preprocessorMacros = macros;
    desc.preprocessorMacroCount = backend == Backend::Metal ? 4 : 2;

    // a new session each time, because a session never rereads a file
    Slang::ComPtr<slang::ISession> session;
    if (SLANG_FAILED(impl_->global->createSession(desc, session.writeRef()))) {
        return fail(messages, name, "can't start a Slang session");
    }
    Slang::ComPtr<slang::IBlob> diagnostics;
    slang::IModule* module = nullptr;
    if (isFile(name)) {
        std::ifstream file(name, std::ios::binary);
        if (!file) return fail(messages, name, "can't open this file");
        const std::string source{std::istreambuf_iterator<char>(file), {}};
        const std::string stem = std::filesystem::path(name).stem().string();
        module = session->loadModuleFromSourceString(stem.c_str(), name, source.c_str(),
                                                     diagnostics.writeRef());
    } else {
        module = session->loadModule(name, diagnostics.writeRef());
    }
    append(messages, diagnostics);
    if (!module) return false;

    ShaderProgram program;
    for (SlangInt32 i = 0; i < module->getDependencyFileCount(); ++i) {
        program.files.emplace_back(module->getDependencyFilePath(i));
    }
    out->files = program.files;

    std::vector<Slang::ComPtr<slang::IEntryPoint>> entries(module->getDefinedEntryPointCount());
    std::vector<slang::IComponentType*> parts = {module};
    for (size_t i = 0; i < entries.size(); ++i) {
        module->getDefinedEntryPoint(static_cast<SlangInt32>(i), entries[i].writeRef());
        parts.push_back(entries[i]);
    }
    Slang::ComPtr<slang::IComponentType> composite;
    Slang::ComPtr<slang::IComponentType> linked;
    diagnostics.setNull();
    SlangResult result =
        session->createCompositeComponentType(parts.data(), static_cast<SlangInt>(parts.size()),
                                              composite.writeRef(), diagnostics.writeRef());
    append(messages, diagnostics);
    diagnostics.setNull();
    if (SLANG_SUCCEEDED(result))
        result = composite->link(linked.writeRef(), diagnostics.writeRef());
    append(messages, diagnostics);
    if (SLANG_FAILED(result)) return false;

    if (!readLayout(linked->getLayout(), backend, &program, messages)) return false;
    for (size_t i = 0; i < program.entryPoints.size(); ++i) {
        Slang::ComPtr<slang::IBlob> code;
        diagnostics.setNull();
        result = linked->getEntryPointCode(static_cast<SlangInt>(i), 0, code.writeRef(),
                                           diagnostics.writeRef());
        append(messages, diagnostics);
        if (SLANG_FAILED(result) || !code) return false;
        const auto* bytes = static_cast<const uint8_t*>(code->getBufferPointer());
        program.entryPoints[i].code.assign(bytes, bytes + code->getBufferSize());
        if (backend == Backend::WebGPU) makeWriteOnly(&program.entryPoints[i].code);
        if (backend == Backend::Metal) fixMetal(&program.entryPoints[i].code);
        // in Metal a handle is just an address, and Slang says that every shader uses them
        if (backend != Backend::Metal) {
            program.bindless = program.bindless || usesBindless(linked, static_cast<SlangInt>(i));
        }
    }
    if (program.bindless && isBasic) {
        return fail(messages, name,
                    "this backend has no bindless, so keep handles inside #if BINDLESS");
    }
    if (!findFiles(folder, &program, messages)) return false;
    *out = std::move(program);
    return true;
}

}
