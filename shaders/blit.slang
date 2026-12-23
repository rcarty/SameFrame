struct BlitBlock
{
    Texture2D<float4> image;
};

ParameterBlock<BlitBlock> blitBlock;

[shader("vertex")]
float4 vertexMain(uint id : SV_VertexID) : SV_Position
{
    return float4(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0, 0, 1);
}

// one texel per pixel, and the last ones repeat if the target is bigger
[shader("fragment")]
float4 fragmentMain(float4 position : SV_Position) : SV_Target
{
    uint width;
    uint height;
    blitBlock.image.GetDimensions(width, height);
    int2 at = min(int2(position.xy), int2(width, height) - 1);
    return float4(blitBlock.image.Load(int3(at, 0)).rgb, 1);
}
