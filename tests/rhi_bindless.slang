import "../shaders/bindless.slang";

struct Item
{
    Texture2D.Handle image;
    SamplerState.Handle nearest;
    StructuredBuffer<uint>.Handle numbers;
};

struct BindlessBlock
{
    StructuredBuffer<Item> items;
};
ParameterBlock<BindlessBlock> block;

struct Push
{
    RWStructuredBuffer<uint>.Handle output;
    RWTexture2D<float4>.Handle picture;
    uint itemCount;
    uint padding;  // D3D12 leaves it off otherwise
};
[[vk::push_constant]] ConstantBuffer<Push> push;

// neighbouring threads read different resources
[shader("compute")]
[numthreads(64, 1, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    Item item = block.items[id.x % push.itemCount];
    float4 texel = nonuniform(item.image).SampleLevel(nonuniform(item.nearest), float2(0.5, 0.5), 0);
    uint number = nonuniform(item.numbers)[id.x];
    push.output[id.x] = uint(texel.r * 255 + 0.5) + number;
    push.picture[uint2(id.x, 0)] = texel;
}
