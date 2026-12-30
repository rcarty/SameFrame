import gpu_culling;
import spin;

// these match gpu_driven.cpp and gpu_driven_scene.h
static const uint kLods = 5;
static const uint kBuckets = 45;  // every mesh at every level of detail
static const uint kBands = 64;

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
    View view;
    float4 right;
    float4 up;
    float4 forward;
    uint4 screen;                  // width, height, depth pyramid levels, whether to encode sRGB
    uint4 levels[kPyramidLevels];  // where each pyramid level starts, its width and height
    float4 bands[kBands / 2];      // cos and sin of two bands each
};

// the ring turns in bands, faster near the planet
float3 objectCenter(Object object, Frame frame)
{
    float4 pair = frame.bands[object.band / 2];
    float2 turn = (object.band & 1) == 0 ? pair.xy : pair.zw;
    float3 p = object.centerRadius.xyz;
    return float3(p.x * turn.x + p.z * turn.y, p.y, p.z * turn.x - p.x * turn.y);
}

Spin spinOf(Object object, float seconds)
{
    return Spin(object.axis, object.turn, object.turnsPerSecond, seconds);
}
