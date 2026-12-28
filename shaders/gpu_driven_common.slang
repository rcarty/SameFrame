// these match gpu_driven.cpp and gpu_driven_scene.h
static const uint kLods = 5;
static const uint kBuckets = 45;  // every mesh at every level of detail
static const uint kBands = 64;
static const float kTau = 6.2831853;

struct Object
{
    float4 centerRadius;
    float2 axis;  // to spin around, packed as an octahedron
    float turn;
    float turnsPerSecond;
    uint mesh;
    uint material;
    uint band;
    float shade;
};

// where a mesh is at one level of detail, and its instances
struct Bucket
{
    uint indexCount;
    uint firstIndex;
    int baseVertex;
    uint firstInstance;
};

struct Frame
{
    float4x4 clipFromWorld;
    float4 viewRows[3];
    float4 eye;  // w is the time in seconds
    float4 right;
    float4 up;
    float4 forward;
    float4 sides;       // the edges of the view, as cos and sin for x then y
    float4 projection;  // x scale, y scale, near plane, pixels for one unit at a distance of one
    uint4 screen;       // width, height, depth pyramid levels, whether to encode sRGB
    uint4 levels[16];   // where each pyramid level starts, its width and height
    float4 bands[kBands / 2];  // cos and sin of two bands each
};

// the ring turns in bands, faster near the planet
float3 objectCenter(Object object, Frame frame)
{
    float4 pair = frame.bands[object.band / 2];
    float2 turn = (object.band & 1) == 0 ? pair.xy : pair.zw;
    float3 p = object.centerRadius.xyz;
    return float3(p.x * turn.x + p.z * turn.y, p.y, p.z * turn.x - p.x * turn.y);
}

float3 unpackAxis(float2 packed)
{
    float3 v = float3(packed, 1 - abs(packed.x) - abs(packed.y));
    float under = max(-v.z, 0);
    v.x += v.x < 0 ? under : -under;
    v.y += v.y < 0 ? under : -under;
    return normalize(v);
}

float3 spin(float3 v, float3 axis, float angle)
{
    float c = cos(angle);
    return v * c + cross(axis, v) * sin(angle) + axis * dot(axis, v) * (1 - c);
}

float spinAngle(Object object, ConstantBuffer<Frame> frame)
{
    return frac(object.turn + object.turnsPerSecond * frame.eye.w) * kTau;
}

float3 toView(float3 world, ConstantBuffer<Frame> frame)
{
    float4 p = float4(world, 1);
    return float3(dot(frame.viewRows[0], p), dot(frame.viewRows[1], p), dot(frame.viewRows[2], p));
}

bool inView(float3 view, float radius, ConstantBuffer<Frame> frame)
{
    float4 sides = frame.sides;
    float depth = -view.z;
    return depth + radius > frame.projection.z &&
           abs(view.x) * sides.x - depth * sides.y < radius &&
           abs(view.y) * sides.z - depth * sides.w < radius;
}

// the edges of a sphere on one axis of the screen, https://jcgt.org/published/0002/02/05/
float2 sphereBounds(float side, float depth, float radius)
{
    float t = sqrt(side * side + depth * depth - radius * radius);
    return float2((t * side - radius * depth) / (t * depth + radius * side),
                  (t * side + radius * depth) / (t * depth - radius * side));
}

// whether everything it could cover is in front of it
bool isHidden(float3 view, float radius, ConstantBuffer<Frame> frame, StructuredBuffer<float> pyramid)
{
    float depth = -view.z;
    float near = frame.projection.z;
    // too close to have edges
    if (depth - radius <= near) return false;
    uint4 screen = frame.screen;
    float2 size = float2(screen.xy);
    float2 x = sphereBounds(view.x, depth, radius) * frame.projection.x;
    float2 y = sphereBounds(view.y, depth, radius) * frame.projection.y;
    float2 low = clamp(float2(x.x, -y.y) * 0.5 + 0.5, 0, 1) * size;
    float2 high = clamp(float2(x.y, -y.x) * 0.5 + 0.5, 0, 1) * size;

    // the level where four texels cover it, and level 0 is half size
    float widest = max(max(high.x - low.x, high.y - low.y), 1);
    uint level = min(uint(max(ceil(log2(widest)) - 1, 0)), screen.z - 1);
    uint4 info = frame.levels[level];
    uint2 last = info.yz - 1;
    uint2 a = min(uint2(low) >> (level + 1), last);
    uint2 b = min(uint2(high) >> (level + 1), last);
    float farthest = min(min(pyramid[info.x + a.y * info.y + a.x], pyramid[info.x + a.y * info.y + b.x]),
                         min(pyramid[info.x + b.y * info.y + a.x], pyramid[info.x + b.y * info.y + b.x]));
    // depth is reversed, so farther away is smaller
    return near / (depth - radius) < farthest;
}
