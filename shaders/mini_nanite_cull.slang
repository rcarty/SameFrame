import mini_nanite_common;
import ui;

struct Params
{
    [Group("Detail")] [Range(0.25, 16, 1)] float errorPixels;
    [Group("Culling")] [Range(0, 1, 1)] uint occlusion;
    [Range(0, 1, 0)] uint freeze;
    [Group("Tiny triangles")] [Range(0, 1, 1)] uint computeRaster;
    [Range(1, 32, 8)] float largestPixels;
};

struct Sculpture
{
    uint levelCount;
    float lodRadius;
    uint triangleCount;
    uint padding;
    uint4 levels[kMaxLevels];  // first, count, and the bits of the least error and most parent error
};

struct Culling
{
    ConstantBuffer<Params> params;
    ConstantBuffer<Frame> frame;
    StructuredBuffer<Instance> instances;
    StructuredBuffer<Sculpture> sculptures;
    StructuredBuffer<Cluster> clusters;
    StructuredBuffer<float> pyramid;
    RWStructuredBuffer<Batch> batches;
    RWStructuredBuffer<uint> later;  // instances that were hidden in the first pass
    RWStructuredBuffer<Visible> visible;
    RWStructuredBuffer<Atomic<uint>> counts;
};
ParameterBlock<Culling> culling;

struct Push
{
    uint pass;
};
[[vk::push_constant]] ConstantBuffer<Push> push;

float3 toView(float3 world, View view)
{
    float4 p = float4(world, 1);
    return float3(dot(view.rows[0], p), dot(view.rows[1], p), dot(view.rows[2], p));
}

bool inView(float3 center, float radius, View view)
{
    float3 p = toView(center, view);
    float depth = -p.z;
    return depth + radius > view.projection.z &&
           abs(p.x) * view.sides.x - depth * view.sides.y < radius &&
           abs(p.y) * view.sides.z - depth * view.sides.w < radius;
}

// the edges of a sphere on one axis of the screen, https://jcgt.org/published/0002/02/05/
float2 sphereBounds(float side, float depth, float radius)
{
    float t = sqrt(side * side + depth * depth - radius * radius);
    return float2((t * side - radius * depth) / (t * depth + radius * side),
                  (t * side + radius * depth) / (t * depth - radius * side));
}

// whether everything it could cover is in front of it
bool isHidden(float3 center, float radius, View view)
{
    float3 p = toView(center, view);
    float depth = -p.z;
    float near = view.projection.z;
    // too close to have edges
    if (depth - radius <= near) return false;
    uint4 screen = culling.frame.screen;
    float2 size = float2(screen.xy);
    float2 x = sphereBounds(p.x, depth, radius) * view.projection.x;
    float2 y = sphereBounds(p.y, depth, radius) * view.projection.y;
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

[shader("compute")]
[numthreads(kCounts, 1, 1)]
void resetMain(uint thread : SV_GroupIndex)
{
    culling.counts[thread].store(0);
}

// lists the levels of detail that could be needed, which are only a few unless it's close
void addBatches(uint index, Instance instance)
{
    Sculpture sculpture = culling.sculptures[instance.mesh];
    View view = culling.frame.now;
    float scale = instance.centerRadius.w;
    float distance = length(instance.centerRadius.xyz - view.eye.xyz);
    float reach = sculpture.lodRadius * scale;
    // a little extra to cover rounding
    float most = scale * view.projection.w / max(distance - reach, view.projection.z) * 1.001;
    float least = scale * view.projection.w / (distance + reach) * 0.999;
    float limit = culling.params.errorPixels;
    uint total = 0;
    uint2 used[kMaxLevels];
    uint usedCount = 0;
    for (uint i = 0; i < sculpture.levelCount; ++i)
    {
        uint4 level = sculpture.levels[i];
        if (asfloat(level.z) * least > limit || asfloat(level.w) * most <= limit) continue;
        used[usedCount] = level.xy;
        ++usedCount;
        total += (level.y + 63) / 64;
    }
    if (total == 0) return;
    uint slot = culling.counts[kBatchCount + push.pass].add(total);
    for (uint i = 0; i < usedCount; ++i)
    {
        for (uint done = 0; done < used[i].y; done += 64)
        {
            if (slot >= kMaxBatches) return;
            uint count = min(used[i].y - done, 64);
            Batch batch;
            batch.instance = index;
            batch.firstCluster = used[i].x + done;
            batch.clusters.x = count >= 32 ? 0xffffffff : (1u << count) - 1;
            batch.clusters.y = count >= 64 ? 0xffffffff : count > 32 ? (1u << (count - 32)) - 1 : 0;
            culling.batches[push.pass * kMaxBatches + slot] = batch;
            ++slot;
        }
    }
}

// pass 0 hides things behind the last frame's depth, and pass 1 checks those again with this frame's
[shader("compute")]
[numthreads(64, 1, 1)]
void instancesMain(uint3 id : SV_DispatchThreadID)
{
    uint index = id.x;
    if (push.pass == 0)
    {
        if (index >= culling.frame.options.x) return;
    }
    else
    {
        if (index >= culling.counts[kLaterCount].load()) return;
        index = culling.later[index];
    }
    Instance instance = culling.instances[index];
    float3 center = instance.centerRadius.xyz;
    float radius = instance.centerRadius.w;
    if (!inView(center, radius, culling.frame.now)) return;
    if (culling.params.occlusion != 0)
    {
        if (push.pass == 1)
        {
            if (isHidden(center, radius, culling.frame.now)) return;
        }
        else if (culling.frame.options.y != 0 && isHidden(center, radius, culling.frame.before))
        {
            culling.later[culling.counts[kLaterCount].add(1)] = index;
            return;
        }
    }
    culling.counts[kInstanceCount].add(1);
    addBatches(index, instance);
}

float3 placeSphere(float3 center, Instance instance, float seconds)
{
    return instance.centerRadius.xyz + spinOf(instance, seconds).apply(center) * instance.centerRadius.w;
}

// how many pixels something this big could cover, at the nearest point of a sphere
float pixelsAt(float4 sphere, float size, Instance instance)
{
    View view = culling.frame.now;
    float scale = instance.centerRadius.w;
    float distance = length(placeSphere(sphere.xyz, instance, view.eye.w) - view.eye.xyz) - sphere.w * scale;
    return size * scale * view.projection.w / max(distance, view.projection.z);
}

groupshared Atomic<uint> hiddenLow;
groupshared Atomic<uint> hiddenHigh;
groupshared Atomic<uint> hardwareTriangles;
groupshared Atomic<uint> computeTriangles;

void cullCluster(uint index, uint instanceIndex, uint thread)
{
    Instance instance = culling.instances[instanceIndex];
    Cluster cluster = culling.clusters[index];
    float limit = culling.params.errorPixels;
    // clusters from one group get the same answers here, so there's never a gap or an overlap
    if (pixelsAt(cluster.lodSphere, cluster.error, instance) > limit) return;
    if (cluster.parentError < 1e30 && pixelsAt(cluster.parentSphere, cluster.parentError, instance) <= limit) return;

    View view = culling.frame.now;
    float3 center = placeSphere(cluster.sphere.xyz, instance, view.eye.w);
    float radius = cluster.sphere.w * instance.centerRadius.w;
    if (!inView(center, radius, view)) return;
    // every triangle faces away, https://github.com/zeux/meshoptimizer#mesh-shading
    float3 fromEye = center - view.eye.xyz;
    float3 axis = spinOf(instance, view.eye.w).apply(cluster.cone.xyz);
    if (dot(fromEye, axis) >= cluster.cone.w * length(fromEye) + radius) return;
    if (culling.params.occlusion != 0)
    {
        if (push.pass == 1)
        {
            if (isHidden(center, radius, view)) return;
        }
        else if (culling.frame.options.y != 0)
        {
            View before = culling.frame.before;
            if (isHidden(placeSphere(cluster.sphere.xyz, instance, before.eye.w), radius, before))
            {
                if (thread < 32) hiddenLow.or(1u << thread);
                else hiddenHigh.or(1u << (thread - 32));
                return;
            }
        }
    }

    float nearest = length(fromEye) - radius;
    bool compute = culling.params.computeRaster != 0 && nearest > view.projection.z * 2 &&
                   pixelsAt(cluster.sphere, cluster.longestEdge, instance) <= culling.params.largestPixels;
    uint slot = culling.counts[compute ? kComputeCount : kHardwareCount].add(1);
    if (slot >= kMaxVisible) return;
    Visible visible;
    visible.instance = instanceIndex;
    visible.cluster = index;
    // later passes always have higher numbers, which the compute rasteriser relies on
    culling.visible[compute ? kMaxVisible + slot : slot] = visible;
    if (compute) computeTriangles.add(cluster.triangleCount);
    else hardwareTriangles.add(cluster.triangleCount);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void clustersMain(uint3 groupId : SV_GroupID, uint thread : SV_GroupIndex)
{
    if (thread == 0)
    {
        hiddenLow.store(0);
        hiddenHigh.store(0);
        hardwareTriangles.store(0);
        computeTriangles.store(0);
    }
    GroupMemoryBarrierWithGroupSync();
    uint group = groupId.y * kRowGroups + groupId.x;
    bool used = group < min(culling.counts[kBatchCount + push.pass].load(), kMaxBatches);
    Batch batch = culling.batches[push.pass * kMaxBatches + min(group, kMaxBatches - 1)];
    uint bits = thread < 32 ? batch.clusters.x >> thread : batch.clusters.y >> (thread - 32);
    if (used && (bits & 1) != 0) cullCluster(batch.firstCluster + thread, batch.instance, thread);
    GroupMemoryBarrierWithGroupSync();
    if (thread != 0) return;
    uint hardware = hardwareTriangles.load();
    uint compute = computeTriangles.load();
    if (hardware > 0) culling.counts[kHardwareTriangles].add(hardware);
    if (compute > 0) culling.counts[kComputeTriangles].add(compute);
    batch.clusters = uint2(hiddenLow.load(), hiddenHigh.load());
    if (all(batch.clusters == 0)) return;
    uint slot = culling.counts[kBatchCount + 1].add(1);
    if (slot < kMaxBatches) culling.batches[kMaxBatches + slot] = batch;
}
