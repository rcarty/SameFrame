struct Transform
{
    float2 scale;
    float2 offset;
};

struct ImguiBlock
{
    Texture2D<float4> image;
    SamplerState linear;
};

ParameterBlock<ImguiBlock> imguiBlock;
[[vk::push_constant]] ConstantBuffer<Transform> transform;

struct VertexInput
{
    float2 position : POSITION;
    float2 uv : TEXCOORD;
    float4 color : COLOR;
};

struct VertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD;
    float4 color : COLOR;
};

[shader("vertex")]
VertexOutput vertexMain(VertexInput input)
{
    VertexOutput output;
    output.position = float4(input.position * transform.scale + transform.offset, 0, 1);
    output.uv = input.uv;
    output.color = input.color;
    return output;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target
{
    return input.color * imguiBlock.image.Sample(imguiBlock.linear, input.uv);
}
