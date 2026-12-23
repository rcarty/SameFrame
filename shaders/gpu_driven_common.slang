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
