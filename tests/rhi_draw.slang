struct DrawBlock
{
    Texture2D<float4> image;
    SamplerState nearest;
};

ParameterBlock<DrawBlock> drawBlock;

struct VertexInput
{
    float3 position : POSITION;
    float2 uv : TEXCOORD;
};

struct VertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD;
};

[shader("vertex")]
VertexOutput vertexMain(VertexInput input)
{
    VertexOutput output;
    output.position = float4(input.position, 1);
    output.uv = input.uv;
    return output;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target
{
    return drawBlock.image.Sample(drawBlock.nearest, input.uv);
}
