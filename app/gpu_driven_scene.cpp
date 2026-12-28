#include "gpu_driven_scene.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <utility>

#include "maths.h"

namespace sf = sameframe;

namespace {

// these match gpu_driven_shading.slang
constexpr float kPlanetRadius = 60.0f;
constexpr float kRingInner = 78.0f;
constexpr float kRingOuter = 150.0f;

constexpr uint32_t kPlanetMesh = kRingMeshes - 1;
constexpr uint32_t kPlanetMaterial = kRingMaterials - 1;
constexpr uint32_t kRockDetail = 4;
constexpr uint32_t kPlanetDetail = 6;

uint32_t hash(uint32_t x, uint32_t y, uint32_t z) {
    uint32_t h = x * 0x8da6b343u ^ y * 0xd8163841u ^ z * 0xcb1ab31fu;
    h = (h ^ h >> 15) * 0x2c1b3c6du;
    h = (h ^ h >> 12) * 0x297a2d39u;
    return h ^ h >> 15;
}

// the same numbers everywhere, unlike the ones in <random>
class Random {
public:
    explicit Random(uint32_t seed) : seed_(seed) {}
    float next() { return static_cast<float>(hash(seed_, ++count_, 77) >> 8) / 16777216.0f; }
    float between(float low, float high) { return low + (high - low) * next(); }

private:
    uint32_t seed_ = 0;
    uint32_t count_ = 0;
};

float smooth(float t) { return t * t * (3.0f - 2.0f * t); }

float smoothstep(float low, float high, float x) {
    return smooth(std::clamp((x - low) / (high - low), 0.0f, 1.0f));
}

float mix(float a, float b, float t) { return a + (b - a) * t; }

float corner(int x, int y, int z, uint32_t seed) {
    const uint32_t h = hash(static_cast<uint32_t>(x), static_cast<uint32_t>(y),
                            static_cast<uint32_t>(z) + seed * 101);
    return static_cast<float>(h >> 8) / 16777216.0f;
}

// smooth noise from 0 to 1
float noise(sf::Vec3 p, uint32_t seed) {
    const float fx = std::floor(p.X);
    const float fy = std::floor(p.Y);
    const float fz = std::floor(p.Z);
    const int x = static_cast<int>(fx);
    const int y = static_cast<int>(fy);
    const int z = static_cast<int>(fz);
    const float tx = smooth(p.X - fx);
    const float ty = smooth(p.Y - fy);
    const float tz = smooth(p.Z - fz);
    const auto edge = [&](int dy, int dz) {
        return mix(corner(x, y + dy, z + dz, seed), corner(x + 1, y + dy, z + dz, seed), tx);
    };
    return mix(mix(edge(0, 0), edge(1, 0), ty), mix(edge(0, 1), edge(1, 1), ty), tz);
}

struct Sphere {
    std::vector<sf::Vec3> points;
    std::vector<uint32_t> indices;
};

Sphere icosahedron() {
    const float t = (1.0f + std::sqrt(5.0f)) * 0.5f;
    Sphere sphere;
    const sf::Vec3 corners[] = {
        sf::vec3(-1, t, 0), sf::vec3(1, t, 0), sf::vec3(-1, -t, 0), sf::vec3(1, -t, 0),
        sf::vec3(0, -1, t), sf::vec3(0, 1, t), sf::vec3(0, -1, -t), sf::vec3(0, 1, -t),
        sf::vec3(t, 0, -1), sf::vec3(t, 0, 1), sf::vec3(-t, 0, -1), sf::vec3(-t, 0, 1),
    };
    for (const sf::Vec3 point : corners) sphere.points.push_back(sf::normalize(point));
    sphere.indices = {0, 11, 5,  0, 5,  1, 0, 1, 7, 0, 7,  10, 0, 10, 11, 1, 5, 9, 5, 11,
                      4, 11, 10, 2, 10, 7, 6, 7, 1, 8, 3,  9,  4, 3,  4,  2, 3, 2, 6, 3,
                      6, 8,  3,  8, 9,  4, 9, 5, 2, 4, 11, 6,  2, 10, 8,  6, 7, 9, 8, 1};
    return sphere;
}

// splits each triangle into four
Sphere split(const Sphere& from) {
    Sphere to;
    to.points = from.points;
    std::unordered_map<uint64_t, uint32_t> middles;
    const auto middle = [&](uint32_t a, uint32_t b) {
        const uint64_t key = uint64_t{std::min(a, b)} << 32 | std::max(a, b);
        const auto added = middles.emplace(key, static_cast<uint32_t>(to.points.size()));
        if (added.second) to.points.push_back(sf::normalize(from.points[a] + from.points[b]));
        return added.first->second;
    };
    for (size_t i = 0; i < from.indices.size(); i += 3) {
        const uint32_t a = from.indices[i];
        const uint32_t b = from.indices[i + 1];
        const uint32_t c = from.indices[i + 2];
        const uint32_t ab = middle(a, b);
        const uint32_t bc = middle(b, c);
        const uint32_t ca = middle(c, a);
        for (const uint32_t index : {a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca}) {
            to.indices.push_back(index);
        }
    }
    return to;
}

struct Rock {
    uint32_t seed = 0;
    sf::Vec3 stretch;
    sf::Vec3 craters[7];
    float craterSizes[7] = {};
};

Rock makeRock(uint32_t seed) {
    Random random(seed);
    Rock rock;
    rock.seed = seed;
    rock.stretch = sf::vec3(1.0f, random.between(0.6f, 0.95f), random.between(0.65f, 1.0f));
    for (int i = 0; i < 7; ++i) {
        const float y = random.between(-1.0f, 1.0f);
        const float angle = random.between(0.0f, 2.0f * sf::kPi);
        const float flat = std::sqrt(1.0f - y * y);
        rock.craters[i] = sf::vec3(flat * std::cos(angle), y, flat * std::sin(angle));
        rock.craterSizes[i] = random.between(0.2f, 0.6f);
    }
    return rock;
}

sf::Vec3 rockPoint(const Rock& rock, sf::Vec3 direction) {
    const float broad = noise(direction * 1.4f + sf::vec3(9.0f, 5.0f, 7.0f), rock.seed);
    const float ridges = 1.0f - std::abs(noise(direction * 2.7f, rock.seed + 1) * 2.0f - 1.0f);
    const float fine = noise(direction * 6.5f, rock.seed + 2);
    float height = 0.55f + broad * 0.55f + ridges * 0.16f + fine * 0.07f;
    for (int i = 0; i < 7; ++i) {
        const float away = sf::length(direction - rock.craters[i]) / rock.craterSizes[i];
        // a bowl with a raised edge
        height -= 0.16f * rock.craterSizes[i] * (1.0f - smoothstep(0.3f, 1.0f, away));
        height += 0.05f * rock.craterSizes[i] * smoothstep(0.7f, 1.0f, away) *
                  (1.0f - smoothstep(1.0f, 1.3f, away));
    }
    return direction * height * rock.stretch;
}

sf::Vec3 rockNormal(const Rock& rock, sf::Vec3 direction) {
    const sf::Vec3 other =
        std::abs(direction.Y) < 0.9f ? sf::vec3(0.0f, 1.0f, 0.0f) : sf::vec3(1.0f, 0.0f, 0.0f);
    const sf::Vec3 u = sf::normalize(sf::cross(other, direction)) * 0.02f;
    const sf::Vec3 v = sf::cross(direction, u);
    const auto at = [&](sf::Vec3 offset) {
        return rockPoint(rock, sf::normalize(direction + offset));
    };
    return sf::normalize(sf::cross(at(u) - at(-u), at(v) - at(-v)));
}

void addMesh(RingScene& scene, const Sphere& sphere, const Rock* rock) {
    RingMesh mesh;
    mesh.indexCount = static_cast<uint32_t>(sphere.indices.size());
    mesh.firstIndex = static_cast<uint32_t>(scene.indices.size());
    mesh.baseVertex = static_cast<int32_t>(scene.vertices.size());
    scene.meshes.push_back(mesh);
    scene.indices.insert(scene.indices.end(), sphere.indices.begin(), sphere.indices.end());
    for (const sf::Vec3 direction : sphere.points) {
        const sf::Vec3 position = rock ? rockPoint(*rock, direction) : direction;
        const sf::Vec3 normal = rock ? rockNormal(*rock, direction) : direction;
        RingVertex vertex;
        std::copy(std::begin(position.Elements), std::end(position.Elements), vertex.position);
        std::copy(std::begin(normal.Elements), std::end(normal.Elements), vertex.normal);
        scene.vertices.push_back(vertex);
    }
}

// makes every point fit in a sphere of radius 1, by the same amount at each level of detail
void fitRock(RingScene& scene, size_t firstVertex) {
    float largest = 0.0f;
    const auto lengthOf = [](const RingVertex& vertex) {
        return sf::length(sf::vec3(vertex.position[0], vertex.position[1], vertex.position[2]));
    };
    for (size_t i = firstVertex; i < scene.vertices.size(); ++i) {
        largest = std::max(largest, lengthOf(scene.vertices[i]));
    }
    for (size_t i = firstVertex; i < scene.vertices.size(); ++i) {
        for (float& value : scene.vertices[i].position) value /= largest * 1.0001f;
    }
}

void makeMeshes(RingScene& scene) {
    std::vector<Sphere> spheres = {icosahedron()};
    while (spheres.size() <= kPlanetDetail) spheres.push_back(split(spheres.back()));
    for (uint32_t i = 0; i < kPlanetMesh; ++i) {
        const Rock rock = makeRock(i + 1);
        const size_t firstVertex = scene.vertices.size();
        for (uint32_t lod = 0; lod < kRingLods; ++lod) {
            addMesh(scene, spheres[kRockDetail - lod], &rock);
        }
        fitRock(scene, firstVertex);
    }
    for (uint32_t lod = 0; lod < kRingLods; ++lod) {
        addMesh(scene, spheres[kPlanetDetail - lod], nullptr);
    }
}

void makeMeshlets(RingScene& scene) {
    for (size_t i = 0; i < scene.meshes.size(); ++i) {
        const RingMesh& mesh = scene.meshes[i];
        const auto firstVertex = static_cast<uint32_t>(mesh.baseVertex);
        const size_t end = i + 1 < scene.meshes.size()
                               ? static_cast<size_t>(scene.meshes[i + 1].baseVertex)
                               : scene.vertices.size();
        std::vector<sf::Vec3> positions;
        for (size_t v = firstVertex; v < end; ++v) {
            const auto& p = scene.vertices[v].position;
            positions.push_back(sf::vec3(p[0], p[1], p[2]));
        }
        const auto firstIndex = scene.indices.begin() + mesh.firstIndex;
        RingMeshlets range;
        range.first = static_cast<uint32_t>(scene.meshlets.meshlets.size());
        addMeshlets(positions, {firstIndex, firstIndex + mesh.indexCount}, firstVertex,
                    &scene.meshlets);
        range.count = static_cast<uint32_t>(scene.meshlets.meshlets.size()) - range.first;
        scene.meshletsOf.push_back(range);
    }
}

// like ringDensity() in gpu_driven_shading.slang
float ringDensity(float t) {
    const float edges = smoothstep(0.0f, 0.04f, t) * (1.0f - smoothstep(0.9f, 1.0f, t));
    const float gap = 1.0f - 0.95f * (1.0f - smoothstep(0.02f, 0.035f, std::abs(t - 0.62f)));
    const float ripples = 0.75f + 0.25f * std::sin(t * 70.0f) * std::sin(t * 23.0f + 1.0f);
    return edges * gap * ripples;
}

RingObject makeRockObject(Random& random) {
    float t = 0.0f;
    float distance = 0.0f;
    // more room further out
    do {
        t = random.next();
        distance = mix(kRingInner, kRingOuter, t);
    } while (random.next() * kRingOuter > ringDensity(t) * distance);
    const float angle = random.between(0.0f, 2.0f * sf::kPi);
    const float side = random.next() + random.next() + random.next() - 1.5f;
    RingObject object;
    object.center[0] = std::cos(angle) * distance;
    object.center[1] = side * 1.1f;
    object.center[2] = std::sin(angle) * distance;
    // mostly small, with a few huge ones
    object.radius = std::min(0.035f * std::pow(random.next() + 1e-6f, -0.42f), 2.2f);
    object.axis[0] = random.between(-1.0f, 1.0f);
    object.axis[1] = random.between(-1.0f, 1.0f);
    object.turn = random.next();
    object.turnsPerSecond = random.between(-0.02f, 0.02f) / std::max(object.radius, 0.15f);
    object.mesh = std::min(static_cast<uint32_t>(random.next() * kPlanetMesh), kPlanetMesh - 1);
    object.material =
        std::min(static_cast<uint32_t>(random.next() * kPlanetMaterial), kPlanetMaterial - 1);
    object.band = std::min(static_cast<uint32_t>(t * kRingBands), kRingBands - 1);
    object.shade = random.between(0.65f, 1.15f);
    return object;
}

void makeObjects(RingScene& scene, uint32_t count) {
    Random random(2026);
    scene.objects.reserve(count);
    RingObject planet;
    planet.radius = kPlanetRadius;
    planet.turnsPerSecond = 0.002f;
    planet.mesh = kPlanetMesh;
    planet.material = kPlanetMaterial;
    scene.objects.push_back(planet);
    while (scene.objects.size() < count) scene.objects.push_back(makeRockObject(random));

    uint32_t counts[kRingMeshes] = {};
    for (const RingObject& object : scene.objects) ++counts[object.mesh];
    for (uint32_t i = 0; i < kRingMeshes * kRingLods; ++i) {
        scene.meshes[i].firstInstance = scene.instanceRoom;
        scene.instanceRoom += counts[i / kRingLods];
    }
    for (uint32_t i = 0; i < kRingBands; ++i) {
        const float distance =
            mix(kRingInner, kRingOuter, (static_cast<float>(i) + 0.5f) / kRingBands);
        scene.bandTurnsPerSecond[i] = 0.004f * std::pow(kRingInner / distance, 1.5f);
    }
}

// noise that repeats at the edges of the texture
std::vector<float> makeField(uint32_t seed, uint32_t cells, int octaves) {
    constexpr uint32_t kSize = kRingTextureSize;
    std::vector<float> field(size_t{kSize} * kSize);
    float weight = 0.5f;
    for (int octave = 0; octave < octaves; ++octave) {
        const uint32_t count = cells << octave;
        const float scale = static_cast<float>(count) / static_cast<float>(kSize);
        for (uint32_t y = 0; y < kSize; ++y) {
            const float fy = static_cast<float>(y) * scale;
            const auto cellY = static_cast<uint32_t>(fy);
            const float ty = smooth(fy - static_cast<float>(cellY));
            for (uint32_t x = 0; x < kSize; ++x) {
                const float fx = static_cast<float>(x) * scale;
                const auto cellX = static_cast<uint32_t>(fx);
                const float tx = smooth(fx - static_cast<float>(cellX));
                const auto value = [&](uint32_t dx, uint32_t dy) {
                    const uint32_t h = hash((cellX + dx) % count, (cellY + dy) % count,
                                            seed * 31 + static_cast<uint32_t>(octave));
                    return static_cast<float>(h >> 8) / 16777216.0f;
                };
                field[size_t{y} * kSize + x] += weight * mix(mix(value(0, 0), value(1, 0), tx),
                                                             mix(value(0, 1), value(1, 1), tx), ty);
            }
        }
        weight *= 0.5f;
    }
    return field;
}

uint8_t toByte(float value) {
    return static_cast<uint8_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

// averages the bytes, which is close enough for these soft textures
void addMips(std::vector<uint8_t>& pixels) {
    size_t from = 0;
    for (uint32_t size = kRingTextureSize; size > 1; size /= 2) {
        const uint32_t half = size / 2;
        for (uint32_t y = 0; y < half; ++y) {
            for (uint32_t x = 0; x < half; ++x) {
                const size_t top = from + (size_t{y} * 2 * size + size_t{x} * 2) * 4;
                const size_t bottom = top + size_t{size} * 4;
                for (size_t c = 0; c < 4; ++c) {
                    const uint32_t sum = uint32_t{pixels[top + c]} + pixels[top + 4 + c] +
                                         pixels[bottom + c] + pixels[bottom + 4 + c];
                    pixels.push_back(static_cast<uint8_t>((sum + 2) / 4));
                }
            }
        }
        from += size_t{size} * size * 4;
    }
}

struct Palette {
    sf::Vec3 dark;
    sf::Vec3 light;
    sf::Vec3 accent;
};

RingTexture makeRockTexture(uint32_t index, const std::vector<std::vector<float>>& fields) {
    constexpr uint32_t kSize = kRingTextureSize;
    // grey stone, brown stone, rust, sandstone, slate and ice
    const Palette palettes[] = {
        {sf::vec3(0.20f, 0.19f, 0.18f), sf::vec3(0.62f, 0.60f, 0.57f),
         sf::vec3(0.75f, 0.70f, 0.6f)},
        {sf::vec3(0.19f, 0.13f, 0.09f), sf::vec3(0.58f, 0.45f, 0.33f),
         sf::vec3(0.70f, 0.6f, 0.45f)},
        {sf::vec3(0.22f, 0.10f, 0.06f), sf::vec3(0.62f, 0.33f, 0.19f),
         sf::vec3(0.45f, 0.4f, 0.38f)},
        {sf::vec3(0.32f, 0.25f, 0.17f), sf::vec3(0.76f, 0.65f, 0.48f), sf::vec3(0.50f, 0.3f, 0.2f)},
        {sf::vec3(0.12f, 0.14f, 0.18f), sf::vec3(0.42f, 0.47f, 0.54f),
         sf::vec3(0.70f, 0.72f, 0.7f)},
        {sf::vec3(0.45f, 0.53f, 0.60f), sf::vec3(0.88f, 0.93f, 0.97f),
         sf::vec3(0.35f, 0.3f, 0.28f)},
    };
    Random random(index + 500);
    // mostly grey and brown
    const float pick = random.next();
    size_t kind = 0;
    for (const float limit : {0.35f, 0.62f, 0.69f, 0.82f, 0.95f}) kind += pick > limit ? 1 : 0;
    const Palette& palette = palettes[kind];
    const std::vector<float>& broad = fields[index % fields.size()];
    const std::vector<float>& fine = fields[(index * 3 + 1) % fields.size()];
    const std::vector<float>& spots = fields[(index * 5 + 2) % fields.size()];
    const auto offsetX = static_cast<uint32_t>(random.next() * kSize);
    const auto offsetY = static_cast<uint32_t>(random.next() * kSize);
    const float veins = random.between(3.0f, 9.0f);

    RingTexture texture;
    for (float& value : texture.tint) value = random.between(0.92f, 1.08f);
    texture.pixels.reserve(size_t{kSize} * kSize * 16 / 3 + 4);
    for (uint32_t y = 0; y < kSize; ++y) {
        for (uint32_t x = 0; x < kSize; ++x) {
            const size_t at = size_t{y} * kSize + x;
            const size_t moved = size_t{(y + offsetY) % kSize} * kSize + (x + offsetX) % kSize;
            const float wave = std::abs(std::sin(broad[at] * veins * 3.0f));
            const float height = 0.55f * fine[moved] + 0.45f * wave * broad[at] + 0.1f;
            const float accent = smoothstep(0.56f, 0.7f, spots[moved]);
            const float light = std::clamp(height * 1.6f - 0.25f, 0.0f, 1.0f);
            sf::Vec3 color = palette.dark + (palette.light - palette.dark) * light;
            color += (palette.accent - color) * (accent * 0.6f);
            for (const float value : color.Elements) texture.pixels.push_back(toByte(value));
            texture.pixels.push_back(toByte(height));
        }
    }
    addMips(texture.pixels);
    return texture;
}

RingTexture makePlanetTexture(const std::vector<std::vector<float>>& fields) {
    constexpr uint32_t kSize = kRingTextureSize;
    const sf::Vec3 bands[] = {
        sf::vec3(0.62f, 0.45f, 0.33f), sf::vec3(0.88f, 0.76f, 0.60f), sf::vec3(0.72f, 0.50f, 0.36f),
        sf::vec3(0.93f, 0.86f, 0.74f), sf::vec3(0.80f, 0.60f, 0.42f), sf::vec3(0.66f, 0.42f, 0.30f),
        sf::vec3(0.90f, 0.80f, 0.66f), sf::vec3(0.58f, 0.46f, 0.42f),
    };
    RingTexture texture;
    texture.pixels.reserve(size_t{kSize} * kSize * 16 / 3 + 4);
    for (uint32_t y = 0; y < kSize; ++y) {
        for (uint32_t x = 0; x < kSize; ++x) {
            const size_t at = size_t{y} * kSize + x;
            // swirls that are much longer than they're tall
            const size_t swirl = size_t{y} * kSize + x / 3;
            const float height = static_cast<float>(y) / static_cast<float>(kSize) * 17.0f +
                                 (fields[0][swirl] - 0.5f) * 2.2f + (fields[1][at] - 0.5f) * 0.7f;
            const float below = std::floor(height);
            const auto band = static_cast<uint32_t>(static_cast<int>(below) + 16);
            const sf::Vec3 from = bands[band % 8];
            const sf::Vec3 to = bands[(band + 1) % 8];
            sf::Vec3 color = from + (to - from) * smoothstep(0.25f, 0.75f, height - below);
            color *= 0.86f + 0.28f * fields[2][swirl];
            for (const float value : color.Elements) texture.pixels.push_back(toByte(value));
            texture.pixels.push_back(128);
        }
    }
    addMips(texture.pixels);
    return texture;
}

void makeTextures(RingScene& scene) {
    std::vector<std::vector<float>> fields;
    fields.reserve(7);
    for (uint32_t i = 0; i < 7; ++i) fields.push_back(makeField(i + 1, 4 + i % 3 * 2, 5));
    for (uint32_t i = 0; i < kPlanetMaterial; ++i) {
        scene.textures.push_back(makeRockTexture(i, fields));
    }
    scene.textures.push_back(makePlanetTexture(fields));
    for (uint32_t size = kRingTextureSize; size > 0; size /= 2) ++scene.mipCount;
}

}

std::shared_ptr<const RingScene> makeRingScene(uint32_t objectCount) {
    // panes share one copy
    static std::weak_ptr<const RingScene> last;
    std::shared_ptr<const RingScene> found = last.lock();
    if (found && found->objects.size() == objectCount) return found;
    auto scene = std::make_shared<RingScene>();
    makeMeshes(*scene);
    makeMeshlets(*scene);
    makeObjects(*scene, objectCount);
    makeTextures(*scene);
    last = scene;
    return scene;
}
