// these match mini_nanite.cpp, mini_nanite_scene.h and cluster_lods.h
static const uint kClusterTriangles = 96;
static const uint kClusterVertices = 64;
static const uint kMaxLevels = 16;
static const uint kPixelLevels = 16;
static const uint kMaxBatches = 262144;  // for each pass
static const uint kMaxVisible = 262144;  // each for the hardware and compute rasterisers
static const uint kRowGroups = 65535;    // the most that every GPU can start along x
static const float kTau = 6.2831853;

// where each count is in the counts buffer
static const uint kBatchCount = 0;  // for each pass
static const uint kLaterCount = 2;
static const uint kHardwareCount = 3;
static const uint kComputeCount = 4;
static const uint kHardwareFirst = 5;  // where the second pass starts
static const uint kComputeFirst = 6;
static const uint kHardwareTriangles = 7;
static const uint kComputeTriangles = 8;
static const uint kInstanceCount = 9;
static const uint kCounts = 10;

struct Instance
{
    float4 centerRadius;
    float2 axis;  // to spin around, packed as an octahedron
    float turn;
    float turnsPerSecond;
    uint mesh;
    uint material;
    float shade;
    uint padding;
};

struct Cluster
{
    float4 sphere;
    float4 cone;  // around its normals, with the sine of its angle in w
    float4 lodSphere;
    float4 parentSphere;
    float error;
    float parentError;
    float longestEdge;
    uint firstVertex;
    uint firstTriangle;
    uint vertexCount;
    uint triangleCount;
    uint level;
};

// up to 64 clusters of one instance, with a bit for each one to look at
struct Batch
{
    uint instance;
    uint firstCluster;
    uint2 clusters;
};

struct Visible
{
    uint instance;
    uint cluster;
};

struct View
{
    float4x4 clipFromWorld;
    float4 rows[3];
    float4 eye;         // w is the time in seconds
    float4 sides;       // the edges of the view, as cos and sin for x then y
    float4 projection;  // x scale, y scale, near plane, pixels for one unit at a distance of one
};

struct Frame
{
    View now;
    View before;  // the frame that the first pass's depth pyramid is from
    float4 right;
    float4 up;
    float4 forward;
    uint4 screen;                // width, height, depth pyramid levels, whether to encode sRGB
    uint4 levels[kPixelLevels];  // where each pyramid level starts, its width and height
    uint4 options;               // instances, whether before can be used
};

// turns by an angle around an axis
struct Spin
{
    float3 axis;
    float angle;

    float3 apply(float3 v)
    {
        float c = cos(angle);
        return v * c + cross(axis, v) * sin(angle) + axis * dot(axis, v) * (1 - c);
    }
};

float3 unpackDirection(float2 packed)
{
    float3 v = float3(packed, 1 - abs(packed.x) - abs(packed.y));
    float under = max(-v.z, 0);
    v.x += v.x < 0 ? under : -under;
    v.y += v.y < 0 ? under : -under;
    return normalize(v);
}

Spin spinOf(Instance instance, float seconds)
{
    Spin spin;
    spin.axis = unpackDirection(instance.axis);
    spin.angle = frac(instance.turn + instance.turnsPerSecond * seconds) * kTau;
    return spin;
}

float snorm16(uint bits)
{
    return float(int(bits << 16) >> 16) / 32767;
}

// x holds two parts of the position, y the third and the light, and z the normal
float3 vertexPosition(uint3 packed)
{
    return float3(snorm16(packed.x), snorm16(packed.x >> 16), snorm16(packed.y));
}

float vertexLight(uint3 packed)
{
    return float(packed.y >> 16) / 65535;
}

float3 vertexNormal(uint3 packed)
{
    return unpackDirection(float2(snorm16(packed.z), snorm16(packed.z >> 16)));
}

uint3 unpackCorners(uint corners)
{
    return uint3(corners & 255, corners >> 8 & 255, corners >> 16);
}

// what's drawn at a pixel, where the low bits are the triangle
uint packId(uint visible, uint triangle)
{
    return visible << 7 | triangle;
}
