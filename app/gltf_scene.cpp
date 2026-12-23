#include "gltf_scene.h"

#include <cgltf/cgltf.h>
#include <stb/stb_image.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <thread>
#include <utility>

#include "files.h"

namespace sf = sameframe;

namespace {

struct FreeGltf {
    void operator()(cgltf_data* data) const { cgltf_free(data); }
};
using GltfPointer = std::unique_ptr<cgltf_data, FreeGltf>;

const char* resultText(cgltf_result result) {
    switch (result) {
        case cgltf_result_unknown_format:
        case cgltf_result_invalid_json:
        case cgltf_result_invalid_gltf:
            return "this isn't a valid glTF file";
        case cgltf_result_data_too_short:
            return "the file is cut short";
        case cgltf_result_file_not_found:
            return "a file is missing";
        case cgltf_result_io_error:
            return "a file can't be read";
        case cgltf_result_out_of_memory:
            return "out of memory";
        case cgltf_result_legacy_gltf:
            return "glTF 1.0 isn't supported";
        default:
            return "the file can't be loaded";
    }
}

float srgbToLinear(float value) {
    return value <= 0.04045f ? value / 12.92f : std::pow((value + 0.055f) / 1.055f, 2.4f);
}

float linearToSrgb(float value) {
    return value <= 0.0031308f ? value * 12.92f : 1.055f * std::pow(value, 1.0f / 2.4f) - 0.055f;
}

// lookup tables, as pow() for every texel is too slow
struct SrgbTables {
    static constexpr int kSteps = 8192;
    float toLinear[256];
    uint8_t toSrgb[kSteps + 1];

    SrgbTables() {
        for (int i = 0; i < 256; ++i) toLinear[i] = srgbToLinear(static_cast<float>(i) / 255.0f);
        for (int i = 0; i <= kSteps; ++i) {
            const float value = linearToSrgb(static_cast<float>(i) / kSteps);
            toSrgb[i] = static_cast<uint8_t>(std::lround(value * 255.0f));
        }
    }
};

void downsample(const uint8_t* source, uint32_t width, uint32_t height, bool srgb, uint8_t* out) {
    static const SrgbTables tables;
    const uint32_t outWidth = std::max(width / 2, 1u);
    const uint32_t outHeight = std::max(height / 2, 1u);
    for (uint32_t y = 0; y < outHeight; ++y) {
        const uint8_t* top = source + size_t{y} * 2 * width * 4;
        const uint8_t* bottom = height > 1 ? top + size_t{width} * 4 : top;
        for (uint32_t x = 0; x < outWidth; ++x) {
            const size_t left = size_t{x} * 8;
            const size_t right = width > 1 ? left + 4 : left;
            for (size_t c = 0; c < 4; ++c) {
                const uint8_t a = top[left + c];
                const uint8_t b = top[right + c];
                const uint8_t d = bottom[left + c];
                const uint8_t e = bottom[right + c];
                if (srgb && c < 3) {
                    const float sum = tables.toLinear[a] + tables.toLinear[b] + tables.toLinear[d] +
                                      tables.toLinear[e];
                    const float index = sum * 0.25f * SrgbTables::kSteps + 0.5f;
                    *out++ = tables.toSrgb[static_cast<int>(index)];
                } else {
                    *out++ = static_cast<uint8_t>((a + b + d + e + 2) / 4);
                }
            }
        }
    }
}

void addMips(SceneImage* image) {
    size_t total = 0;
    uint32_t width = image->width;
    uint32_t height = image->height;
    image->mipCount = 0;
    for (;;) {
        total += size_t{width} * height * 4;
        ++image->mipCount;
        if (width == 1 && height == 1) break;
        width = std::max(width / 2, 1u);
        height = std::max(height / 2, 1u);
    }
    image->pixels.resize(total);
    uint8_t* source = image->pixels.data();
    width = image->width;
    height = image->height;
    for (uint32_t mip = 1; mip < image->mipCount; ++mip) {
        uint8_t* next = source + size_t{width} * height * 4;
        downsample(source, width, height, image->srgb, next);
        source = next;
        width = std::max(width / 2, 1u);
        height = std::max(height / 2, 1u);
    }
}

sf::AddressMode addressMode(cgltf_wrap_mode mode) {
    switch (mode) {
        case cgltf_wrap_mode_clamp_to_edge:
            return sf::AddressMode::ClampToEdge;
        case cgltf_wrap_mode_mirrored_repeat:
            return sf::AddressMode::MirrorRepeat;
        default:
            return sf::AddressMode::Repeat;
    }
}

sf::SamplerDesc samplerDesc(const cgltf_sampler& sampler) {
    const cgltf_filter_type min = sampler.min_filter;
    sf::SamplerDesc desc;
    if (sampler.mag_filter == cgltf_filter_type_nearest) desc.magFilter = sf::Filter::Nearest;
    if (min == cgltf_filter_type_nearest || min == cgltf_filter_type_nearest_mipmap_nearest ||
        min == cgltf_filter_type_nearest_mipmap_linear) {
        desc.minFilter = sf::Filter::Nearest;
    }
    if (min == cgltf_filter_type_nearest_mipmap_nearest ||
        min == cgltf_filter_type_linear_mipmap_nearest) {
        desc.mipFilter = sf::Filter::Nearest;
    }
    desc.addressU = addressMode(sampler.wrap_s);
    desc.addressV = addressMode(sampler.wrap_t);
    return desc;
}

class Loader {
public:
    Loader(std::string path, Scene* out, std::string* messages)
        : path_(std::move(path)), out_(out), messages_(messages) {}

    bool load();

private:
    bool fail(const std::string& problem) {
        note(problem);
        return false;
    }
    void note(const std::string& text) {
        const std::string line = path_ + ": " + text + "\n";
        if (messages_->find(line) == std::string::npos) *messages_ += line;
    }

    bool checkExtensions();
    bool readImageFile(const cgltf_image& image, std::vector<uint8_t>* out) const;
    int addImage(const cgltf_image& image, bool srgb);
    const char* decodeImage(const cgltf_image& image, SceneImage* out) const;
    bool decodeImages();
    void addTexture(const cgltf_texture_view& view, bool srgb, SceneTexture* out);
    void addMaterial(const cgltf_material& material);
    bool addPrimitive(const cgltf_primitive& primitive);
    bool addMeshes();
    void addNode(const cgltf_node& node);
    bool readFloats(const cgltf_accessor& accessor, size_t components, std::vector<float>* out);
    void makeFlat(std::vector<SceneVertex>* vertices, std::vector<uint32_t>* indices);
    void findBounds();

    std::string path_;
    Scene* out_;
    std::string* messages_;
    GltfPointer data_;
    std::vector<int> imageIndices_;  // a linear and an sRGB copy for each image in the file
    std::vector<const cgltf_image*> imageSources_;
    std::vector<std::pair<uint32_t, uint32_t>> meshRanges_;
};

bool Loader::load() {
    const cgltf_options options = {};
    cgltf_data* data = nullptr;
    cgltf_result result = cgltf_parse_file(&options, path_.c_str(), &data);
    data_.reset(data);
    if (result != cgltf_result_success) return fail(resultText(result));
    if (!checkExtensions()) return false;
    result = cgltf_load_buffers(&options, data, path_.c_str());
    if (result == cgltf_result_success) result = cgltf_validate(data);
    if (result != cgltf_result_success) return fail(resultText(result));

    if (data->skins_count > 0) note("skins aren't supported, so it stays in its rest pose");
    if (data->animations_count > 0) note("animations aren't supported");
    imageIndices_.assign(data->images_count * 2, -1);
    out_->samplers.resize(1);
    for (size_t i = 0; i < data->samplers_count; ++i) {
        out_->samplers.push_back(samplerDesc(data->samplers[i]));
    }
    out_->materials.resize(1);
    for (size_t i = 0; i < data->materials_count; ++i) {
        addMaterial(data->materials[i]);
    }
    if (!decodeImages() || !addMeshes()) return false;

    const cgltf_scene* scene = data->scene ? data->scene : data->scenes;
    if (scene) {
        for (size_t i = 0; i < scene->nodes_count; ++i) addNode(*scene->nodes[i]);
    } else {
        for (size_t i = 0; i < data->nodes_count; ++i) {
            if (!data->nodes[i].parent) addNode(data->nodes[i]);
        }
    }
    if (out_->draws.empty()) return fail("there's nothing to draw");
    findBounds();
    return true;
}

bool Loader::checkExtensions() {
    constexpr const char* kSupported[] = {"KHR_materials_emissive_strength"};
    for (size_t i = 0; i < data_->extensions_required_count; ++i) {
        const char* name = data_->extensions_required[i];
        const bool known = std::any_of(std::begin(kSupported), std::end(kSupported),
                                       [&](const char* s) { return std::strcmp(s, name) == 0; });
        if (!known) return fail(std::string("it needs ") + name + ", which isn't supported");
    }
    return true;
}

bool Loader::readImageFile(const cgltf_image& image, std::vector<uint8_t>* out) const {
    if (image.buffer_view) {
        const uint8_t* bytes = cgltf_buffer_view_data(image.buffer_view);
        if (!bytes) return false;
        out->assign(bytes, bytes + image.buffer_view->size);
        return true;
    }
    if (!image.uri) return false;
    if (std::strncmp(image.uri, "data:", 5) == 0) {
        const char* comma = std::strchr(image.uri, ',');
        if (!comma || comma - image.uri < 7 || std::strncmp(comma - 7, ";base64", 7) != 0) {
            return false;
        }
        const char* text = comma + 1;
        size_t length = std::strlen(text);
        while (length > 0 && text[length - 1] == '=') --length;
        const size_t size = length * 3 / 4;
        const cgltf_options options = {};
        void* bytes = nullptr;
        if (cgltf_load_buffer_base64(&options, size, text, &bytes) != cgltf_result_success) {
            return false;
        }
        out->assign(static_cast<uint8_t*>(bytes), static_cast<uint8_t*>(bytes) + size);
        std::free(bytes);
        return true;
    }
    std::string name = image.uri;
    name.resize(cgltf_decode_uri(name.data()));
    const size_t slash = path_.find_last_of("/\\");
    return readFile(slash == std::string::npos ? name : path_.substr(0, slash + 1) + name, out);
}

int Loader::addImage(const cgltf_image& image, bool srgb) {
    const size_t source = cgltf_image_index(data_.get(), &image);
    int& index = imageIndices_[source * 2 + (srgb ? 1 : 0)];
    if (index < 0) {
        index = static_cast<int>(out_->images.size());
        out_->images.emplace_back().srgb = srgb;
        imageSources_.push_back(&image);
    }
    return index;
}

// returns what went wrong, or null
const char* Loader::decodeImage(const cgltf_image& image, SceneImage* out) const {
    std::vector<uint8_t> file;
    if (!readImageFile(image, &file) || file.size() > INT_MAX) return " can't be read";
    int width = 0;
    int height = 0;
    stbi_uc* pixels = stbi_load_from_memory(file.data(), static_cast<int>(file.size()), &width,
                                            &height, nullptr, 4);
    if (!pixels) return " isn't a PNG or JPEG that can be read";
    out->width = static_cast<uint32_t>(width);
    out->height = static_cast<uint32_t>(height);
    out->pixels.assign(pixels, pixels + size_t{out->width} * out->height * 4);
    stbi_image_free(pixels);
    addMips(out);
    return nullptr;
}

bool Loader::decodeImages() {
    const size_t count = imageSources_.size();
    std::vector<const char*> problems(count, nullptr);
    std::atomic<size_t> next{0};
    const auto work = [&] {
        for (size_t i = next++; i < count; i = next++) {
            problems[i] = decodeImage(*imageSources_[i], &out_->images[i]);
        }
    };
    std::vector<std::thread> threads;
#if !defined(__EMSCRIPTEN__)
    const size_t wanted = std::min<size_t>(std::thread::hardware_concurrency(), count);
    for (size_t i = 1; i < wanted; ++i) threads.emplace_back(work);
#endif
    work();
    for (std::thread& thread : threads) thread.join();
    for (size_t i = 0; i < count; ++i) {
        if (!problems[i]) continue;
        const size_t source = cgltf_image_index(data_.get(), imageSources_[i]);
        return fail("image " + std::to_string(source) + problems[i]);
    }
    return true;
}

void Loader::addTexture(const cgltf_texture_view& view, bool srgb, SceneTexture* out) {
    if (!view.texture) return;
    if (!view.texture->image) {
        note("a texture has no PNG or JPEG, so it's drawn white");
        return;
    }
    if (view.texcoord != 0) note("only the first set of texture coordinates is used");
    if (view.has_transform) note("texture transforms aren't supported");
    if (view.texture->sampler) {
        out->sampler =
            static_cast<int>(cgltf_sampler_index(data_.get(), view.texture->sampler)) + 1;
    }
    out->image = addImage(*view.texture->image, srgb);
}

void Loader::addMaterial(const cgltf_material& material) {
    SceneMaterial result;
    if (material.has_pbr_metallic_roughness) {
        const cgltf_pbr_metallic_roughness& pbr = material.pbr_metallic_roughness;
        std::copy(std::begin(pbr.base_color_factor), std::end(pbr.base_color_factor),
                  result.baseColor);
        result.metallic = pbr.metallic_factor;
        result.roughness = pbr.roughness_factor;
        addTexture(pbr.base_color_texture, true, &result.baseColorTexture);
        addTexture(pbr.metallic_roughness_texture, false, &result.metallicRoughnessTexture);
    } else if (material.has_pbr_specular_glossiness) {
        note("specular-glossiness materials aren't supported");
    }
    addTexture(material.normal_texture, false, &result.normalTexture);
    addTexture(material.occlusion_texture, false, &result.occlusionTexture);
    addTexture(material.emissive_texture, true, &result.emissiveTexture);
    if (result.normalTexture.image >= 0) result.normalScale = material.normal_texture.scale;
    if (result.occlusionTexture.image >= 0) {
        result.occlusionStrength = material.occlusion_texture.scale;
    }
    const float strength =
        material.has_emissive_strength ? material.emissive_strength.emissive_strength : 1.0f;
    for (int i = 0; i < 3; ++i) result.emissive[i] = material.emissive_factor[i] * strength;
    result.alphaCutoff = material.alpha_cutoff;
    if (material.alpha_mode == cgltf_alpha_mode_mask) result.alphaMode = AlphaMode::Mask;
    if (material.alpha_mode == cgltf_alpha_mode_blend) result.alphaMode = AlphaMode::Blend;
    result.doubleSided = material.double_sided != 0;
    out_->materials.push_back(result);
}

bool Loader::readFloats(const cgltf_accessor& accessor, size_t components,
                        std::vector<float>* out) {
    if (cgltf_num_components(accessor.type) != components) return false;
    out->resize(accessor.count * components);
    return cgltf_accessor_unpack_floats(&accessor, out->data(), out->size()) == out->size();
}

// glTF asks for flat normals when there are none
void Loader::makeFlat(std::vector<SceneVertex>* vertices, std::vector<uint32_t>* indices) {
    std::vector<SceneVertex> flat;
    flat.reserve(indices->size());
    for (const uint32_t index : *indices) flat.push_back((*vertices)[index]);
    for (size_t i = 0; i < flat.size(); i += 3) {
        const auto position = [&](size_t k) {
            const float* p = flat[i + k].position;
            return sf::vec3(p[0], p[1], p[2]);
        };
        const sf::Vec3 normal =
            sf::normalize(sf::cross(position(1) - position(0), position(2) - position(0)));
        for (size_t k = 0; k < 3; ++k) {
            std::copy(std::begin(normal.Elements), std::end(normal.Elements), flat[i + k].normal);
            flat[i + k].tangent[3] = 0.0f;
        }
    }
    for (size_t i = 0; i < indices->size(); ++i) (*indices)[i] = static_cast<uint32_t>(i);
    *vertices = std::move(flat);
}

bool Loader::addPrimitive(const cgltf_primitive& primitive) {
    if (primitive.type != cgltf_primitive_type_triangles) {
        note("only triangle lists are supported, so some shapes are missing");
        return true;
    }
    if (primitive.has_draco_mesh_compression) return fail("Draco meshes aren't supported");
    if (primitive.targets_count > 0) note("morph targets aren't supported");
    if (cgltf_find_accessor(&primitive, cgltf_attribute_type_color, 0)) {
        note("vertex colours aren't supported");
    }
    const cgltf_accessor* position =
        cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0);
    if (!position || position->count == 0) return true;

    std::vector<SceneVertex> vertices(position->count);
    const auto read = [&](cgltf_attribute_type type, size_t components, size_t offset,
                          bool* found) {
        const cgltf_accessor* accessor = cgltf_find_accessor(&primitive, type, 0);
        *found = accessor != nullptr;
        if (!accessor) return true;
        std::vector<float> values;
        if (accessor->count != vertices.size() || !readFloats(*accessor, components, &values)) {
            return false;
        }
        for (size_t i = 0; i < vertices.size(); ++i) {
            std::memcpy(reinterpret_cast<char*>(&vertices[i]) + offset, &values[i * components],
                        components * sizeof(float));
        }
        return true;
    };
    bool found = false;
    bool hasNormals = false;
    if (!read(cgltf_attribute_type_position, 3, offsetof(SceneVertex, position), &found) ||
        !read(cgltf_attribute_type_normal, 3, offsetof(SceneVertex, normal), &hasNormals) ||
        !read(cgltf_attribute_type_tangent, 4, offsetof(SceneVertex, tangent), &found) ||
        !read(cgltf_attribute_type_texcoord, 2, offsetof(SceneVertex, uv), &found)) {
        return fail("a mesh has vertex data that can't be read");
    }

    std::vector<uint32_t> indices;
    if (primitive.indices) {
        indices.resize(primitive.indices->count);
        if (cgltf_accessor_unpack_indices(primitive.indices, indices.data(), sizeof(uint32_t),
                                          indices.size()) != indices.size()) {
            return fail("a mesh has indices that can't be read");
        }
    } else {
        indices.resize(vertices.size());
        for (size_t i = 0; i < indices.size(); ++i) indices[i] = static_cast<uint32_t>(i);
    }
    indices.resize(indices.size() / 3 * 3);
    if (indices.empty()) return true;
    for (const uint32_t index : indices) {
        if (index >= vertices.size()) return fail("a mesh has an index that's out of range");
    }
    if (!hasNormals) makeFlat(&vertices, &indices);
    if (out_->vertices.size() + vertices.size() > INT32_MAX ||
        out_->indices.size() + indices.size() > UINT32_MAX) {
        return fail("it has too many vertices");
    }

    SceneMesh mesh;
    mesh.firstIndex = static_cast<uint32_t>(out_->indices.size());
    mesh.indexCount = static_cast<uint32_t>(indices.size());
    mesh.baseVertex = static_cast<int32_t>(out_->vertices.size());
    if (primitive.material) {
        mesh.material =
            static_cast<uint32_t>(cgltf_material_index(data_.get(), primitive.material)) + 1;
    }
    sf::Vec3 low = sf::vec3(FLT_MAX, FLT_MAX, FLT_MAX);
    sf::Vec3 high = sf::vec3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (const SceneVertex& vertex : vertices) {
        for (int i = 0; i < 3; ++i) {
            low.Elements[i] = std::min(low.Elements[i], vertex.position[i]);
            high.Elements[i] = std::max(high.Elements[i], vertex.position[i]);
        }
    }
    mesh.center = (low + high) * 0.5f;
    out_->meshes.push_back(mesh);
    out_->vertices.insert(out_->vertices.end(), vertices.begin(), vertices.end());
    out_->indices.insert(out_->indices.end(), indices.begin(), indices.end());
    return true;
}

bool Loader::addMeshes() {
    for (size_t i = 0; i < data_->meshes_count; ++i) {
        const auto first = static_cast<uint32_t>(out_->meshes.size());
        for (size_t k = 0; k < data_->meshes[i].primitives_count; ++k) {
            if (!addPrimitive(data_->meshes[i].primitives[k])) return false;
        }
        meshRanges_.emplace_back(first, static_cast<uint32_t>(out_->meshes.size()));
    }
    return true;
}

void Loader::addNode(const cgltf_node& root) {
    std::vector<const cgltf_node*> stack = {&root};
    while (!stack.empty()) {
        const cgltf_node& node = *stack.back();
        stack.pop_back();
        for (size_t i = node.children_count; i > 0; --i) stack.push_back(node.children[i - 1]);
        if (!node.mesh) continue;
        if (node.has_mesh_gpu_instancing) note("GPU instancing isn't supported");
        SceneDraw draw;
        cgltf_node_transform_world(&node, &draw.worldFromLocal.Elements[0][0]);
        const auto [first, last] = meshRanges_[cgltf_mesh_index(data_.get(), node.mesh)];
        for (draw.mesh = first; draw.mesh < last; ++draw.mesh) out_->draws.push_back(draw);
    }
}

void Loader::findBounds() {
    sf::Vec3 low = sf::vec3(FLT_MAX, FLT_MAX, FLT_MAX);
    sf::Vec3 high = sf::vec3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (const SceneDraw& draw : out_->draws) {
        const SceneMesh& mesh = out_->meshes[draw.mesh];
        for (uint32_t i = 0; i < mesh.indexCount; ++i) {
            const uint32_t index = out_->indices[mesh.firstIndex + i];
            const float* p = out_->vertices[static_cast<size_t>(mesh.baseVertex) + index].position;
            const sf::Vec4 world = draw.worldFromLocal * sf::vec4(sf::vec3(p[0], p[1], p[2]), 1.0f);
            for (int k = 0; k < 3; ++k) {
                low.Elements[k] = std::min(low.Elements[k], world.Elements[k]);
                high.Elements[k] = std::max(high.Elements[k], world.Elements[k]);
            }
        }
    }
    out_->boundsMin = low;
    out_->boundsMax = high;
}

}

bool loadGltf(const std::string& path, Scene* out, std::string* messages) {
    *out = {};
    messages->clear();
    return Loader(path, out, messages).load();
}
