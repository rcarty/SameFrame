// halves the maps, so that far away water doesn't sparkle
struct Mips
{
    Texture2DArray positionFrom;
    Texture2DArray slopeFrom;
    Texture2DArray detailFrom;
    [format("rgba16f")] WTexture2DArray<float4> position;
    [format("rgba16f")] WTexture2DArray<float4> slope;
    [format("rgba16f")] WTexture2DArray<float4> detail;
};
ParameterBlock<Mips> mips;

struct Push
{
    uint size;  // of the smaller one
};
[[vk::push_constant]] ConstantBuffer<Push> push;

float4 average(Texture2DArray from, uint3 id)
{
    int4 at = int4(id.xy * 2, id.z, 0);
    return 0.25 * (from.Load(at) + from.Load(at + int4(1, 0, 0, 0)) + from.Load(at + int4(0, 1, 0, 0)) +
                   from.Load(at + int4(1, 1, 0, 0)));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void shrinkMaps(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= push.size)) return;
    mips.position.Store(id, average(mips.positionFrom, id));
    mips.slope.Store(id, average(mips.slopeFrom, id));
    mips.detail.Store(id, average(mips.detailFrom, id));
}
