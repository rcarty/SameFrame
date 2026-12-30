import gpu_culling;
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
    View view = culling.frame.view;
    float3 center = toView(objectCenter(object, culling.frame), view);
    float radius = object.centerRadius.w;
    float pixels = radius * view.projection.w / max(-center.z, view.projection.z);
    bool visible = inView(center, radius, view) && pixels >= params.smallestPixels;
    if (push.pass == 1)
    {
        if (visible && params.occlusion != 0)
        {
            visible = !isHidden(center, radius, view, culling.frame.screen, culling.frame.levels, culling.pyramid);
        }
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
