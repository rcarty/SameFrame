#include "mini_nanite_scene.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <thread>
#include <utility>

namespace sf = sameframe;

namespace {

constexpr uint32_t kAroundPerDetail = 10;
constexpr float kSpacing = 1.9f;

uint32_t hash(uint32_t x, uint32_t y, uint32_t z) {
    uint32_t h = x * 0x8da6b343u ^ y * 0xd8163841u ^ z * 0xcb1ab31fu;
    h = (h ^ h >> 15) * 0x2c1b3c6du;
    h = (h ^ h >> 12) * 0x297a2d39u;
    return h ^ h >> 15;
}

float random(uint32_t x, uint32_t y, uint32_t z) {
    return static_cast<float>(hash(x, y, z) >> 8) / 16777216.0f;
}

float mix(float a, float b, float t) { return a + (b - a) * t; }

float smoothstep(float low, float high, float x) {
    const float t = std::clamp((x - low) / (high - low), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// smooth noise from 0 to 1
float noise(sf::Vec3 p, uint32_t seed) {
    int cell[3] = {};
    float t[3] = {};
    for (int i = 0; i < 3; ++i) {
        const float low = std::floor(p.Elements[i]);
        cell[i] = static_cast<int>(low);
        t[i] = smoothstep(0.0f, 1.0f, p.Elements[i] - low);
    }
    const auto edge = [&](int dy, int dz) {
        const auto y = static_cast<uint32_t>(cell[1] + dy);
        const auto z = static_cast<uint32_t>(cell[2] + dz) + seed * 101;
        return mix(random(static_cast<uint32_t>(cell[0]), y, z),
                   random(static_cast<uint32_t>(cell[0] + 1), y, z), t[0]);
    };
    return mix(mix(edge(0, 0), edge(1, 0), t[1]), mix(edge(0, 1), edge(1, 1), t[1]), t[2]);
}

float layers(sf::Vec3 p, uint32_t seed, int count) {
    float sum = 0.0f;
    float weight = 0.5f;
    for (int i = 0; i < count; ++i) {
        sum += weight * noise(p, seed + static_cast<uint32_t>(i));
        p = p * 2.03f;
        weight *= 0.5f;
    }
    return sum;
}

// a point on a tube's surface, in turns along it and around it
struct Place {
    float along = 0.0f;
    float around = 0.0f;
    sf::Vec3 smooth;  // before any carving
};

float fraction(float x) { return x - std::floor(x); }

// twisted strands, each made of thinner ones
float rope(const Place& at) {
    const float strand = fraction(at.around * 5.0f + at.along * 24.0f) * 2.0f - 1.0f;
    const float height = std::sqrt(std::max(1.0f - strand * strand, 0.0f));
    const float fibre =
        std::abs(std::sin((at.around * 45.0f - at.along * 380.0f + strand * 0.6f) * sf::kPi));
    return height * 0.32f + fibre * 0.035f * height;
}

// overlapping scales in staggered rows
float scales(const Place& at) {
    constexpr float kRows = 90.0f;
    constexpr float kColumns = 10.0f;
    float height = 0.0f;
    const float row = std::floor(at.along * kRows);
    for (int i = 0; i < 3; ++i) {
        const float from = row - static_cast<float>(i);
        const float down = at.along * kRows - from;
        const float shift = std::fmod(from + kRows * 2.0f, 2.0f) * 0.5f;
        const float side = (fraction(at.around * kColumns + shift) - 0.5f) * 2.0f;
        const float edge = 2.1f - 1.5f * side * side - down;
        if (edge <= 0.0f) continue;
        const float ridge = 0.06f * std::exp(-side * side * 60.0f);
        const float ribs = 0.012f * std::sin(side * 40.0f) * smoothstep(0.0f, 0.5f, edge);
        height = std::max(height, 0.05f + down * 0.085f + ridge + ribs -
                                      0.03f * (1.0f - smoothstep(0.0f, 0.25f, edge)));
    }
    return height;
}

// carved bands of diamonds between polished ones
float bands(const Place& at) {
    const float band = at.along * 30.0f;
    const float inside = fraction(band);
    const float rim = smoothstep(0.02f, 0.08f, inside) * (1.0f - smoothstep(0.92f, 0.98f, inside));
    if (std::fmod(std::floor(band), 3.0f) < 0.5f) return 0.10f * rim + 0.02f;
    const float a = fraction(at.around * 8.0f + inside) - 0.5f;
    const float b = fraction(at.around * 8.0f - inside) - 0.5f;
    const float diamond = 1.0f - 2.0f * std::max(std::abs(a), std::abs(b));
    const float groove = smoothstep(0.0f, 0.3f, diamond);
    const float bead = 1.0f - smoothstep(0.0f, 0.25f, 1.0f - diamond);
    return rim * (0.02f + 0.06f * groove + 0.07f * diamond + 0.03f * bead);
}

// weathered stone with cracks
float stone(const Place& at) {
    const float broad = layers(at.smooth * 5.0f, 11, 3);
    const float crack = std::abs(noise(at.smooth * 9.0f, 21) - 0.5f) +
                        0.4f * std::abs(noise(at.smooth * 21.0f, 31) - 0.5f);
    return broad * 0.5f - 0.16f * (1.0f - smoothstep(0.0f, 0.09f, crack));
}

struct Shape {
    float turns = 1.0f;  // around the middle, then through the hole
    float loops = 0.0f;
    float wide = 0.0f;
    float tube = 0.0f;
    float (*carve)(const Place&) = nullptr;
    float roughness = 0.0f;
};

constexpr Shape kShapes[kSculptures] = {{2.0f, 3.0f, 0.42f, 0.22f, rope, 0.04f},
                                        {3.0f, 2.0f, 0.42f, 0.19f, scales, 0.03f},
                                        {1.0f, 0.0f, 0.0f, 0.42f, bands, 0.03f},
                                        {2.0f, 5.0f, 0.45f, 0.17f, stone, 0.09f}};

struct Frame {
    sf::Vec3 center;
    sf::Vec3 normal;
    sf::Vec3 side;
};

sf::Vec3 curve(const Shape& shape, float along, sf::Vec3* outwards) {
    const float turn = along * shape.turns * 2.0f * sf::kPi;
    const float loop = along * shape.loops * 2.0f * sf::kPi;
    *outwards =
        sf::vec3(std::cos(loop) * std::cos(turn), std::sin(loop), std::cos(loop) * std::sin(turn));
    return sf::vec3(std::cos(turn), 0.0f, std::sin(turn)) + *outwards * shape.wide;
}

Frame frameAt(const Shape& shape, float along) {
    constexpr float kStep = 0.0005f;
    sf::Vec3 outwards;
    sf::Vec3 unused;
    Frame frame;
    frame.center = curve(shape, along, &outwards);
    const sf::Vec3 tangent =
        sf::normalize(curve(shape, along + kStep, &unused) - curve(shape, along - kStep, &unused));
    frame.normal = sf::normalize(outwards - tangent * sf::dot(outwards, tangent));
    frame.side = sf::cross(tangent, frame.normal);
    return frame;
}

// a grid that wraps both ways, so it has no edges
struct Grid {
    uint32_t along = 0;
    uint32_t around = 0;

    size_t at(uint32_t i, uint32_t j) const { return size_t{i % along} * around + j % around; }
};

// how far each point is below the ones near it
std::vector<float> makeLight(const Grid& grid, const std::vector<float>& heights, uint32_t reach) {
    std::vector<float> rows(heights.size());
    std::vector<float> blurred(heights.size());
    const float weight = 1.0f / static_cast<float>(2 * reach + 1);
    for (uint32_t i = 0; i < grid.along; ++i) {
        for (uint32_t j = 0; j < grid.around; ++j) {
            float sum = 0.0f;
            for (uint32_t k = 0; k <= 2 * reach; ++k) {
                sum += heights[grid.at(i, j + grid.around * 2 + k - reach)];
            }
            rows[grid.at(i, j)] = sum * weight;
        }
    }
    for (uint32_t j = 0; j < grid.around; ++j) {
        for (uint32_t i = 0; i < grid.along; ++i) {
            float sum = 0.0f;
            for (uint32_t k = 0; k <= 2 * reach; ++k) {
                sum += rows[grid.at(i + grid.along + k - reach, j)];
            }
            blurred[grid.at(i, j)] = sum * weight;
        }
    }
    std::vector<float> light(heights.size());
    for (size_t i = 0; i < light.size(); ++i) {
        light[i] = std::clamp(0.8f + (heights[i] - blurred[i]) * 7.0f, 0.12f, 1.0f);
    }
    return light;
}

// rounds to what the GPU's copy can hold, so the errors are for what gets drawn
void fit(SculptureMesh& mesh) {
    float largest = 0.0f;
    for (const sf::Vec3 p : mesh.positions) largest = std::max(largest, sf::length(p));
    const float scale = 32766.0f / largest;
    for (sf::Vec3& p : mesh.positions) {
        for (float& value : p.Elements) value = std::round(value * scale) / 32767.0f;
    }
}

int16_t toSnorm(float value) {
    return static_cast<int16_t>(std::lround(std::clamp(value, -1.0f, 1.0f) * 32767.0f));
}

SculptureVertex packVertex(const SculptureMesh& mesh, uint32_t index) {
    SculptureVertex vertex;
    for (int i = 0; i < 3; ++i) vertex.position[i] = toSnorm(mesh.positions[index].Elements[i]);
    vertex.light = static_cast<uint16_t>(std::lround(mesh.light[index] * 65535.0f));
    const sf::Vec3 n = mesh.normals[index];
    const float size = std::abs(n.X) + std::abs(n.Y) + std::abs(n.Z);
    float x = n.X / size;
    float y = n.Y / size;
    if (n.Z < 0.0f) {
        const float foldedX = (1.0f - std::abs(y)) * (x < 0.0f ? -1.0f : 1.0f);
        y = (1.0f - std::abs(x)) * (y < 0.0f ? -1.0f : 1.0f);
        x = foldedX;
    }
    vertex.normal[0] = toSnorm(x);
    vertex.normal[1] = toSnorm(y);
    return vertex;
}

void addSculpture(NaniteScene& scene, const SculptureMesh& mesh, const ClusterLods& lods) {
    const auto firstCluster = static_cast<uint32_t>(scene.clusters.size());
    const auto firstVertex = static_cast<uint32_t>(scene.vertices.size());
    const auto firstTriangle = static_cast<uint32_t>(scene.triangles.size());
    Sculpture sculpture;
    sculpture.levelCount = static_cast<uint32_t>(lods.levels.size());
    sculpture.lodRadius = lods.lodRadius;
    sculpture.triangleCount = static_cast<uint32_t>(mesh.indices.size() / 3);
    std::copy(lods.levels.begin(), lods.levels.end(), sculpture.levels);
    for (ClusterLevel& level : sculpture.levels) level.first += firstCluster;
    scene.sculptures.push_back(sculpture);
    for (Cluster cluster : lods.clusters) {
        cluster.firstVertex += firstVertex;
        cluster.firstTriangle += firstTriangle;
        scene.clusters.push_back(cluster);
    }
    for (const uint32_t vertex : lods.vertices) {
        scene.vertices.push_back(packVertex(mesh, vertex));
    }
    scene.triangles.insert(scene.triangles.end(), lods.triangles.begin(), lods.triangles.end());
}

// a wide field that rises and falls, with the middle of it at the origin
void makeInstances(NaniteScene& scene, uint32_t count) {
    const auto side =
        static_cast<uint32_t>(std::ceil(std::sqrt(static_cast<float>(count)) - 0.001f));
    const auto middle = std::floor(static_cast<float>(side) * 0.5f);
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t row = i / side;
        const uint32_t column = i % side;
        uint32_t used = 0;
        const auto next = [&] { return random(row, column, 500 + used++); };
        SculptureInstance instance;
        const float x = static_cast<float>(column) - middle + (row % 2 == 0 ? 0.0f : 0.5f);
        const float z = (static_cast<float>(row) - middle) * 0.87f;
        instance.center[0] = (x + (next() - 0.5f) * 0.25f) * kSpacing;
        instance.center[2] = (z + (next() - 0.5f) * 0.25f) * kSpacing;
        instance.center[1] =
            2.2f * std::sin(instance.center[0] * 0.11f) * std::cos(instance.center[2] * 0.09f) +
            (next() - 0.5f) * 1.6f;
        instance.radius = mix(0.95f, 1.35f, next());
        instance.axis[0] = next() * 2.0f - 1.0f;
        instance.axis[1] = next() * 2.0f - 1.0f;
        instance.turn = next();
        instance.turnsPerSecond = mix(-0.05f, 0.05f, next());
        instance.mesh = std::min(static_cast<uint32_t>(next() * kSculptures), kSculptures - 1);
        instance.material = hash(row, column, 900) >> 8;
        instance.shade = mix(0.8f, 1.1f, next());
        scene.instances.push_back(instance);
        scene.triangleCount += scene.sculptures[instance.mesh].triangleCount;
    }
}

}

SculptureMesh makeSculpture(uint32_t index, uint32_t detail) {
    const Shape& shape = kShapes[index];
    const Grid grid = {detail * kAroundPerDetail, detail};
    const size_t count = size_t{grid.along} * grid.around;
    SculptureMesh mesh;
    mesh.positions.resize(count);
    std::vector<float> heights(count);
    for (uint32_t i = 0; i < grid.along; ++i) {
        Place at;
        at.along = static_cast<float>(i) / static_cast<float>(grid.along);
        const Frame frame = frameAt(shape, at.along);
        for (uint32_t j = 0; j < grid.around; ++j) {
            at.around = static_cast<float>(j) / static_cast<float>(grid.around);
            const float angle = at.around * 2.0f * sf::kPi;
            const sf::Vec3 out = frame.normal * std::cos(angle) + frame.side * std::sin(angle);
            at.smooth = frame.center + out * shape.tube;
            const float height =
                shape.carve(at) + (layers(at.smooth * 24.0f, 41, 4) - 0.45f) * shape.roughness;
            heights[grid.at(i, j)] = height;
            mesh.positions[grid.at(i, j)] = at.smooth + out * (shape.tube * height);
        }
    }
    fit(mesh);
    mesh.light = makeLight(grid, heights, std::max(detail / 24, 1u));
    mesh.normals.resize(count);
    mesh.indices.reserve(count * 6);
    for (uint32_t i = 0; i < grid.along; ++i) {
        for (uint32_t j = 0; j < grid.around; ++j) {
            const auto point = [&](uint32_t x, uint32_t y) {
                return mesh.positions[grid.at(x, y)];
            };
            const sf::Vec3 along = point(i + 1, j) - point(i + grid.along - 1, j);
            const sf::Vec3 around = point(i, j + 1) - point(i, j + grid.around - 1);
            mesh.normals[grid.at(i, j)] = sf::normalize(sf::cross(around, along));
            const auto a = static_cast<uint32_t>(grid.at(i, j));
            const auto b = static_cast<uint32_t>(grid.at(i + 1, j));
            const auto c = static_cast<uint32_t>(grid.at(i, j + 1));
            const auto d = static_cast<uint32_t>(grid.at(i + 1, j + 1));
            mesh.indices.insert(mesh.indices.end(), {a, c, b, b, c, d});
        }
    }
    return mesh;
}

std::shared_ptr<const NaniteScene> makeNaniteScene(uint32_t instanceCount, uint32_t detail) {
    // panes share one copy
    static std::weak_ptr<const NaniteScene> last;
    std::shared_ptr<const NaniteScene> found = last.lock();
    if (found && found->instances.size() == instanceCount && found->detail == detail) return found;
    SculptureMesh meshes[kSculptures];
    ClusterLods lods[kSculptures];
    const auto make = [&](uint32_t i) {
        meshes[i] = makeSculpture(i, detail);
        lods[i] = makeClusterLods(meshes[i].positions, meshes[i].normals, meshes[i].indices);
    };
#ifdef __EMSCRIPTEN__
    for (uint32_t i = 0; i < kSculptures; ++i) make(i);
#else
    std::vector<std::thread> threads;
    threads.reserve(kSculptures);
    for (uint32_t i = 0; i < kSculptures; ++i) threads.emplace_back(make, i);
    for (std::thread& thread : threads) thread.join();
#endif
    auto scene = std::make_shared<NaniteScene>();
    scene->detail = detail;
    for (uint32_t i = 0; i < kSculptures; ++i) addSculpture(*scene, meshes[i], lods[i]);
    makeInstances(*scene, instanceCount);
    last = scene;
    return scene;
}
