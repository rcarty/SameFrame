import mini_nanite_common;
import mini_nanite_geometry;

// draws clusters of tiny triangles into a buffer, which is quicker than the GPU's own rasteriser
// each pixel is an ID and then its depth, so with 64-bit atomics the nearest wins in one go
struct Output
{
#ifdef ATOMIC64
    RWStructuredBuffer<uint64_t> pixels;
#else
    RWStructuredBuffer<Atomic<uint>> pixels;
#endif
};
ParameterBlock<Output> target;

#ifdef ATOMIC64
void keepNearest(RWStructuredBuffer<uint64_t> pixels, uint pixel, uint64_t value)
{
    __target_switch
    {
    case metal:
        // the version that Slang writes also returns the old value, which Metal can't do in 64 bits
        __intrinsic_asm "atomic_max_explicit((device atomic_ulong*)($0 + $1), $2, memory_order_relaxed)";
    default:
        InterlockedMax(pixels[pixel], value);
    }
}
#endif

struct Push
{
    uint pass;
    uint step;  // without 64-bit atomics, 0 finds the nearest depths and 1 finds what has them
};
[[vk::push_constant]] ConstantBuffer<Push> push;

static const int kSubpixels = 256;

[shader("compute")]
[numthreads(64, 1, 1)]
void clearMain(uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
    uint2 size = geometry.frame.screen.xy;
    // each row of groups clears a row of pixels
    uint2 at = uint2(group.x * 64 + thread, group.y);
    if (at.x >= size.x) return;
    uint pixel = at.y * size.x + at.x;
#ifdef ATOMIC64
    target.pixels[pixel] = 0;
#else
    target.pixels[pixel * 2].store(0);
    target.pixels[pixel * 2 + 1].store(0);
#endif
}

void write(uint pixel, float depth, uint id)
{
    uint bits = asuint(depth);
#ifdef ATOMIC64
    keepNearest(target.pixels, pixel, uint64_t(bits) << 32 | uint64_t(id));
#else
    if (push.step == 0) target.pixels[pixel * 2 + 1].max(bits);
    // IDs from the second pass are higher, so they replace any that they've covered up
    else if (target.pixels[pixel * 2 + 1].load() == bits) target.pixels[pixel * 2].max(id);
#endif
}

// 24.8 fixed point, with y pointing down
groupshared int2 corners[kClusterVertices];
groupshared float depths[kClusterVertices];

// positive to the left of a line on screen, and top and left edges own the pixels they go through
struct Edge
{
    int2 step;
    int start;
    int bias;

    __init(int2 from, int2 to, int2 at)
    {
        int2 along = to - from;
        step = int2(-along.y, along.x) * kSubpixels;
        start = along.x * (at.y - from.y) - along.y * (at.x - from.x);
        bias = along.y < 0 || (along.y == 0 && along.x > 0) ? 0 : -1;
    }
};

void drawTriangle(uint3 triangle, uint id)
{
    // clockwise on screen, as y points down
    int2 a = corners[triangle.x];
    int2 b = corners[triangle.z];
    int2 c = corners[triangle.y];
    int2 ab = b - a;
    int2 ac = c - a;
    int area = ab.x * ac.y - ab.y * ac.x;
    if (area <= 0) return;

    // the pixels whose middles are inside its bounds
    int2 last = int2(geometry.frame.screen.xy) - 1;
    int2 low = max((min(a, min(b, c)) + kSubpixels / 2 - 1) >> 8, 0);
    int2 high = min((max(a, max(b, c)) - kSubpixels / 2) >> 8, last);
    if (any(low > high)) return;

    int2 at = low * kSubpixels + kSubpixels / 2;
    Edge edgeA = Edge(b, c, at);
    Edge edgeB = Edge(c, a, at);
    Edge edgeC = Edge(a, b, at);
    float depthA = depths[triangle.x];
    float slopeB = (depths[triangle.z] - depthA) / float(area);
    float slopeC = (depths[triangle.y] - depthA) / float(area);
    for (int y = low.y; y <= high.y; ++y)
    {
        int insideA = edgeA.start + edgeA.step.y * (y - low.y);
        int insideB = edgeB.start + edgeB.step.y * (y - low.y);
        int insideC = edgeC.start + edgeC.step.y * (y - low.y);
        for (int x = low.x; x <= high.x; ++x)
        {
            if (((insideA + edgeA.bias) | (insideB + edgeB.bias) | (insideC + edgeC.bias)) >= 0)
            {
                float depth = depthA + float(insideB) * slopeB + float(insideC) * slopeC;
                write(uint(y) * geometry.frame.screen.x + uint(x), depth, id);
            }
            insideA += edgeA.step.x;
            insideB += edgeB.step.x;
            insideC += edgeC.step.x;
        }
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void rasterMain(uint3 groupId : SV_GroupID, uint thread : SV_GroupIndex)
{
    uint first = push.pass == 0 ? 0 : geometry.counts[kComputeFirst];
    uint count = min(geometry.counts[kComputeCount], kMaxVisible) - first;
    uint group = groupId.y * kRowGroups + groupId.x;
    // the last row can start more than it needs
    bool used = group < count;
    uint number = kMaxVisible + first + (used ? group : 0);
    Visible visible = geometry.visible[number];
    Cluster cluster = geometry.clusters[visible.cluster];
    if (used && thread < cluster.vertexCount)
    {
        float4 clip = toClip(loadVertex(cluster.firstVertex + thread), geometry.instances[visible.instance]);
        float3 position = clip.xyz / clip.w;
        float2 pixels = (float2(position.x, -position.y) * 0.5 + 0.5) * float2(geometry.frame.screen.xy);
        corners[thread] = int2(round(pixels * kSubpixels));
        depths[thread] = position.z;
    }
    GroupMemoryBarrierWithGroupSync();
    if (!used) return;
    for (uint i = thread; i < cluster.triangleCount; i += 64)
    {
        drawTriangle(unpackCorners(geometry.triangles[cluster.firstTriangle + i]), packId(number, i));
    }
}
