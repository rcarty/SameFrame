import gpu_driven_common;
import ui;

struct Params
{
    [Group("Rocks")] [Range(1, 1000000, 1000000)] uint objects;
    [Range(0, 4, 0.5)] float smallestPixels;
    [Range(0.25, 4, 1)] float detail;
    [Group("Culling")] [Range(0, 1, 1)] uint occlusion;
    [Range(0, 1, 0)] uint freeze;
};

struct Bucket
{
    uint indexCount;
    uint firstIndex;
    int baseVertex;
    uint firstInstance;
};

struct DrawArgs
{
    uint indexCount;
    uint instanceCount;
    uint firstIndex;
    int baseVertex;
    uint firstInstance;
};

struct Culling
{
    ConstantBuffer<Params> params;
    ConstantBuffer<Frame> frame;
    StructuredBuffer<Object> objects;
    StructuredBuffer<Bucket> buckets;
    StructuredBuffer<float> pyramid;
    RWStructuredBuffer<uint> seen;  // whether each object was visible last frame
    // how many instances each bucket has, then how many it had after the first pass
    RWStructuredBuffer<Atomic<uint>> counts;
    RWStructuredBuffer<uint> instances;
    RWStructuredBuffer<DrawArgs> draws;
    RWStructuredBuffer<Atomic<uint>> drawCounts;
};
ParameterBlock<Culling> culling;

struct Push
{
    uint pass;
};
[[vk::push_constant]] ConstantBuffer<Push> push;

[shader("compute")]
[numthreads(64, 1, 1)]
void resetMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x < kBuckets * 2) culling.counts[id.x].store(0);
    if (id.x < 2) culling.drawCounts[id.x].store(0);
    // without a draw count, every one of these gets drawn
    if (id.x < kBuckets * 2) culling.draws[id.x].instanceCount = 0;
}

bool inView(float3 view, float radius)
{
    float4 sides = culling.frame.sides;
    float depth = -view.z;
    return depth + radius > culling.frame.projection.z &&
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

bool isHidden(float3 view, float radius)
{
    float depth = -view.z;
    float near = culling.frame.projection.z;
    // too close to have edges
    if (depth - radius <= near) return false;
    uint4 screen = culling.frame.screen;
    float2 size = float2(screen.xy);
    float2 x = sphereBounds(view.x, depth, radius) * culling.frame.projection.x;
    float2 y = sphereBounds(view.y, depth, radius) * culling.frame.projection.y;
    float2 low = clamp(float2(x.x, -y.y) * 0.5 + 0.5, 0, 1) * size;
    float2 high = clamp(float2(x.y, -y.x) * 0.5 + 0.5, 0, 1) * size;

    // the level where four texels cover it, and level 0 is half size
    float widest = max(max(high.x - low.x, high.y - low.y), 1);
    uint level = min(uint(max(ceil(log2(widest)) - 1, 0)), screen.z - 1);
    uint4 info = culling.frame.levels[level];
    uint2 last = info.yz - 1;
    uint2 a = min(uint2(low) >> (level + 1), last);
    uint2 b = min(uint2(high) >> (level + 1), last);
    float farthest = min(min(culling.pyramid[info.x + a.y * info.y + a.x], culling.pyramid[info.x + a.y * info.y + b.x]),
                         min(culling.pyramid[info.x + b.y * info.y + a.x], culling.pyramid[info.x + b.y * info.y + b.x]));
    // depth is reversed, so farther away is smaller
    return near / (depth - radius) < farthest;
}

// pass 0 takes what was visible last frame, and pass 1 adds what has come into view since
[shader("compute")]
[numthreads(64, 1, 1)]
void cullMain(uint3 id : SV_DispatchThreadID)
{
    uint index = id.x;
    Params params = culling.params;
    if (index >= params.objects) return;
    bool wasSeen = culling.seen[index] != 0;
    if (push.pass == 0 && !wasSeen) return;

    Object object = culling.objects[index];
    float4 center = float4(objectCenter(object, culling.frame), 1);
    float3 view = float3(dot(culling.frame.viewRows[0], center), dot(culling.frame.viewRows[1], center),
                         dot(culling.frame.viewRows[2], center));
    float radius = object.centerRadius.w;
    float pixels = radius * culling.frame.projection.w / max(-view.z, culling.frame.projection.z);
    bool visible = inView(view, radius) && pixels >= params.smallestPixels;
    if (push.pass == 1)
    {
        if (visible && params.occlusion != 0) visible = !isHidden(view, radius);
        culling.seen[index] = visible ? 1 : 0;
        if (wasSeen) return;
    }
    if (!visible) return;

    // each level has a quarter of the triangles, so they stay about the same size on screen
    uint lod = uint(clamp(ceil(log2(80 / max(pixels * params.detail, 0.001))), 0, kLods - 1));
    uint bucket = object.mesh * kLods + lod;
    uint slot = culling.counts[bucket].add(1);
    culling.instances[culling.buckets[bucket].firstInstance + slot] = index | lod << 28;
}

// one draw for each bucket with something new in it
[shader("compute")]
[numthreads(64, 1, 1)]
void drawsMain(uint3 id : SV_DispatchThreadID)
{
    uint bucket = id.x;
    if (bucket >= kBuckets) return;
    uint total = culling.counts[bucket].load();
    uint before = push.pass == 0 ? 0 : culling.counts[kBuckets + bucket].load();
    if (push.pass == 0) culling.counts[kBuckets + bucket].store(total);

    Bucket source = culling.buckets[bucket];
    DrawArgs args;
    args.indexCount = source.indexCount;
    args.instanceCount = total - before;
    args.firstIndex = source.firstIndex;
    args.baseVertex = source.baseVertex;
    args.firstInstance = source.firstInstance + before;
    if (args.instanceCount > 0) culling.draws[push.pass * kBuckets + culling.drawCounts[push.pass].add(1)] = args;
}
