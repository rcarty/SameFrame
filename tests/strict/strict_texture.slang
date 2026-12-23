#include "strict_pick.slang"

struct TextureBlock
{
    StructuredBuffer<uint> input;
    RWStructuredBuffer<uint> output;
    Texture2D<float4> image;
    SamplerState sampler;
};

ParameterBlock<TextureBlock> textureBlock;

void writeTexel(uint at, float4 value)
{
    for (uint i = 0; i < 4; ++i) textureBlock.output[at * 4 + i] = asuint(value[i]);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void sampleImage(uint3 id : SV_DispatchThreadID)
{
    float2 uv = float2(asfloat(textureBlock.input[id.x * 3]), asfloat(textureBlock.input[id.x * 3 + 1]));
    float mip = asfloat(textureBlock.input[id.x * 3 + 2]);
    writeTexel(id.x, textureBlock.image.SampleLevel(textureBlock.sampler, PICK(uv, uv.yx), mip));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void loadImage(uint3 id : SV_DispatchThreadID)
{
    int2 at = int2(id.x % 8, id.x / 8);
    writeTexel(id.x, textureBlock.image.Load(int3(PICK(at, at.yx), 0)));
}
