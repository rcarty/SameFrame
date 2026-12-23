struct PaneBlock
{
    Texture2D<float4> image;
};

struct Corner
{
    int2 position;  // where the image goes
    int2 unused;
};

ParameterBlock<PaneBlock> paneBlock;
[[vk::push_constant]] ConstantBuffer<Corner> corner;

[shader("vertex")]
float4 vertexMain(uint id : SV_VertexID) : SV_Position
{
    return float4(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0, 0, 1);
}

// one texel per pixel
[shader("fragment")]
float4 fragmentMain(float4 position : SV_Position) : SV_Target
{
    int2 at = int2(position.xy) - corner.position;
    return float4(paneBlock.image.Load(int3(at, 0)).rgb, 1);
}
