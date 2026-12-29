// each texel holds the farthest depth of the four below it, rounding sizes up so none are missed
struct Pyramid
{
    Texture2D<float> depth;
    StructuredBuffer<uint> pixels;  // from the compute rasteriser, an ID and then its depth
    RWStructuredBuffer<float> texels;
};
ParameterBlock<Pyramid> pyramid;

struct Push
{
    uint4 from;  // start, width, height
    uint4 to;
};
[[vk::push_constant]] ConstantBuffer<Push> push;

float nearest(uint2 at)
{
    at = min(at, push.from.yz - 1);
    float depth = pyramid.depth.Load(int3(at, 0));
    return max(depth, asfloat(pyramid.pixels[(at.y * push.from.y + at.x) * 2 + 1]));
}

float fromLevel(uint2 at)
{
    at = min(at, push.from.yz - 1);
    return pyramid.texels[push.from.x + at.y * push.from.y + at.x];
}

[shader("compute")]
[numthreads(8, 8, 1)]
void firstMain(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= push.to.yz)) return;
    uint2 at = id.xy * 2;
    pyramid.texels[push.to.x + id.y * push.to.y + id.x] =
        min(min(nearest(at), nearest(at + uint2(1, 0))), min(nearest(at + uint2(0, 1)), nearest(at + 1)));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void nextMain(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= push.to.yz)) return;
    uint2 at = id.xy * 2;
    pyramid.texels[push.to.x + id.y * push.to.y + id.x] =
        min(min(fromLevel(at), fromLevel(at + uint2(1, 0))), min(fromLevel(at + uint2(0, 1)), fromLevel(at + 1)));
}
