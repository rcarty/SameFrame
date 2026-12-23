#include "mpm_scene.h"

#include <algorithm>
#include <cmath>
#include <iterator>

#include "maths.h"

namespace sf = sameframe;

namespace {

constexpr float kTubeRadius = 0.42f;
constexpr float kCellsPerUnit = 4.51f;
// where the curve's origin goes, which hangs the knot 13 cells above the floor
constexpr float kOriginX = 30.88f;
constexpr float kOriginY = 31.0f;
constexpr float kOriginZ = 32.0f;
constexpr int kVoxelsPerCell = 2;
constexpr int kVoxels = 64 * kVoxelsPerCell;

class Random {
public:
    explicit Random(uint32_t seed) : state_(seed) {}
    float next() {
        state_ = state_ * 1664525u + 1013904223u;
        return static_cast<float>(state_ >> 8) / 16777216.0f;
    }

private:
    uint32_t state_;
};

float mix(float a, float b, float t) { return a + (b - a) * t; }

float hash(int x, int y, int z) {
    uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u +
                 static_cast<uint32_t>(z) * 1274126177u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return static_cast<float>((h ^ (h >> 16)) >> 8) / 16777216.0f;
}

float noise(sf::Vec3 p) {
    const auto x = static_cast<int>(std::floor(p.X));
    const auto y = static_cast<int>(std::floor(p.Y));
    const auto z = static_cast<int>(std::floor(p.Z));
    const auto smooth = [](float t) { return t * t * (3.0f - 2.0f * t); };
    const float u = smooth(p.X - static_cast<float>(x));
    const float v = smooth(p.Y - static_cast<float>(y));
    const float w = smooth(p.Z - static_cast<float>(z));
    float layers[2];
    for (int k = 0; k < 2; ++k) {
        layers[k] = mix(mix(hash(x, y, z + k), hash(x + 1, y, z + k), u),
                        mix(hash(x, y + 1, z + k), hash(x + 1, y + 1, z + k), u), v);
    }
    return mix(layers[0], layers[1], w);
}

float layeredNoise(sf::Vec3 p) {
    return noise(p) * 0.5f + noise(p * 2.1f) * 0.3f + noise(p * 4.3f) * 0.2f;
}

uint32_t packColor(sf::Vec3 color, float opacity) {
    const float channels[] = {color.X, color.Y, color.Z, opacity};
    uint32_t packed = 0;
    for (int i = 0; i < 4; ++i) {
        const float value = std::min(std::max(channels[i], 0.0f), 1.0f);
        packed |= static_cast<uint32_t>(std::lround(value * 255.0f)) << (i * 8);
    }
    return packed;
}

// pale stone with blue veins
sf::Vec3 marble(sf::Vec3 p) {
    const float wave = p.X * 0.9f + p.Y * 0.6f + p.Z * 0.4f +
                       layeredNoise(p * 0.8f + sf::vec3(5.0f, 0.0f, 0.0f)) * 6.0f;
    const float vein = std::pow(1.0f - std::abs(std::sin(wave)), 14.0f) * 0.85f;
    const float stone = 0.9f + (layeredNoise(p * 6.0f) - 0.5f) * 0.12f;
    return sf::vec3(mix(stone * 0.93f, 0.25f, vein), mix(stone * 0.92f, 0.5f, vein),
                    mix(stone * 0.9f, 0.78f, vein));
}

float lightOn(sf::Vec3 normal) {
    const float sun = sf::dot(normal, sf::normalize(sf::vec3(0.45f, 0.8f, 0.55f)));
    return 0.38f + 0.55f * std::max(sun, 0.0f) + 0.12f * std::max(normal.Y, 0.0f);
}

// a (2, 3) torus knot
sf::Vec3 curve(float t) {
    const float r = 2.0f + std::cos(3.0f * t);
    return sf::vec3(r * std::cos(2.0f * t), r * std::sin(2.0f * t), -0.9f * std::sin(3.0f * t));
}

sf::Vec3 tangent(float t) {
    const float r = 2.0f + std::cos(3.0f * t);
    const float dr = -3.0f * std::sin(3.0f * t);
    return sf::vec3(dr * std::cos(2.0f * t) - 2.0f * r * std::sin(2.0f * t),
                    dr * std::sin(2.0f * t) + 2.0f * r * std::cos(2.0f * t),
                    -2.7f * std::cos(3.0f * t));
}

sf::Vec3 toGrid(sf::Vec3 p) { return p * kCellsPerUnit + sf::vec3(kOriginX, kOriginY, kOriginZ); }

sf::Vec3 fromGrid(float x, float y, float z) {
    return (sf::vec3(x, y, z) - sf::vec3(kOriginX, kOriginY, kOriginZ)) * (1.0f / kCellsPerUnit);
}

// how far apart this many particles are on the surface, in cells
float surfaceSpacing(uint32_t count) {
    constexpr int kSteps = 2000;
    float length = 0.0f;
    for (int i = 0; i < kSteps; ++i) {
        length += sf::length(tangent(static_cast<float>(i) / kSteps * 2.0f * sf::kPi));
    }
    length *= 2.0f * sf::kPi / kSteps;
    const float area = length * 2.0f * sf::kPi * kTubeRadius;
    return std::sqrt(area / static_cast<float>(count)) * kCellsPerUnit;
}

// a disc that lies on the surface
void setDisc(sf::Vec3 normal, float width, float thickness, MpmStart* out) {
    const float flat = width * width;
    const sf::Vec3 n = normal * (thickness * thickness - flat);
    const float values[] = {flat + n.X * normal.X, n.X * normal.Y, n.X * normal.Z,
                            flat + n.Y * normal.Y, n.Y * normal.Z, flat + n.Z * normal.Z};
    std::copy(std::begin(values), std::end(values), out->covariance);
}

void addSurface(uint32_t count, std::vector<MpmStart>* out) {
    constexpr float kMaxSpeed = 6.7f;
    const float spacing = surfaceSpacing(count);
    Random random(7);
    while (out->size() < count) {
        const float t = random.next() * 2.0f * sf::kPi;
        const sf::Vec3 along = tangent(t);
        // even density, as the curve is faster in some places
        if (random.next() > sf::length(along) / kMaxSpeed) continue;
        const sf::Vec3 forward = sf::normalize(along);
        const sf::Vec3 side = sf::normalize(sf::cross(forward, sf::vec3(0.0f, 0.0f, 1.0f)));
        const sf::Vec3 up = sf::cross(forward, side);
        const float angle = random.next() * 2.0f * sf::kPi;
        const sf::Vec3 normal = side * std::cos(angle) + up * std::sin(angle);
        const sf::Vec3 p = curve(t) + normal * kTubeRadius;
        const sf::Vec3 cell = toGrid(p);
        const sf::Vec3 color = marble(p);
        MpmStart start;
        start.x = cell.X;
        start.y = cell.Y;
        start.z = cell.Z;
        start.color = packColor(color, 1.0f);
        start.splatColor = packColor(color * lightOn(normal), 0.95f);
        setDisc(normal, spacing * 0.75f, spacing * 0.08f, &start);
        out->push_back(start);
    }
}

// one particle per voxel, kept a voxel under the surface
void addInside(std::vector<MpmStart>* out) {
    constexpr int kSteps = 1000;
    constexpr float kRadius = kTubeRadius * kCellsPerUnit * kVoxelsPerCell - 1.0f;
    constexpr float kSplatSize = 0.3f;
    constexpr float kDarker = 0.85f;
    struct Voxel {
        float distance = 0.0f;
        int step = -1;  // the nearest one on the curve
    };
    std::vector<Voxel> voxels(size_t{kVoxels} * kVoxels * kVoxels, Voxel{kRadius, -1});
    const auto index = [](int x, int y, int z) {
        return (static_cast<size_t>(z) * kVoxels + static_cast<size_t>(y)) * kVoxels +
               static_cast<size_t>(x);
    };
    const auto curveAt = [](int step) {
        return curve(static_cast<float>(step) / kSteps * 2.0f * sf::kPi);
    };
    for (int step = 0; step < kSteps; ++step) {
        const sf::Vec3 middle = toGrid(curveAt(step)) * kVoxelsPerCell;
        const sf::Vec3 low = middle - sf::vec3(kRadius, kRadius, kRadius);
        constexpr int kSpan = static_cast<int>(kRadius * 2.0f) + 2;
        for (int i = 0; i < kSpan * kSpan * kSpan; ++i) {
            const int x = static_cast<int>(low.X) + i % kSpan;
            const int y = static_cast<int>(low.Y) + i / kSpan % kSpan;
            const int z = static_cast<int>(low.Z) + i / (kSpan * kSpan);
            const sf::Vec3 center =
                sf::vec3(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)) +
                sf::vec3(0.5f, 0.5f, 0.5f);
            const float distance = sf::length(center - middle);
            Voxel& voxel = voxels[index(x, y, z)];
            if (distance < voxel.distance) voxel = {distance, step};
        }
    }
    Random random(3);
    const auto place = [&](int voxel) {
        return (static_cast<float>(voxel) + 0.3f + random.next() * 0.4f) / kVoxelsPerCell;
    };
    for (int z = 0; z < kVoxels; ++z) {
        for (int y = 0; y < kVoxels; ++y) {
            for (int x = 0; x < kVoxels; ++x) {
                const Voxel& voxel = voxels[index(x, y, z)];
                if (voxel.step < 0) continue;
                MpmStart start;
                start.x = place(x);
                start.y = place(y);
                start.z = place(z);
                // the colour of the nearest surface
                const sf::Vec3 middle = curveAt(voxel.step);
                const sf::Vec3 normal = sf::normalize(fromGrid(start.x, start.y, start.z) - middle);
                const sf::Vec3 color = marble(middle + normal * kTubeRadius) * kDarker;
                start.color = packColor(color, 1.0f);
                start.splatColor = packColor(color * lightOn(normal), 1.0f);
                setDisc(normal, kSplatSize, kSplatSize, &start);
                out->push_back(start);
            }
        }
    }
}

}

std::vector<MpmStart> makeMarbleKnot(uint32_t surfaceCount) {
    std::vector<MpmStart> particles;
    addSurface(surfaceCount, &particles);
    addInside(&particles);
    return particles;
}
