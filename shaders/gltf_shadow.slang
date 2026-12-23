import gltf_common;

struct ShadowView
{
    float4x4 clipFromWorld;
};

struct Cascade
{
    ConstantBuffer<ShadowView> view;
};
ParameterBlock<Cascade> cascade;

struct Material
{
    ConstantBuffer<MaterialConstants> constants;
    Texture2D baseColor;
    SamplerState baseColorSampler;
};
ParameterBlock<Material> material;

[[vk::push_constant]] ConstantBuffer<WorldRows> push;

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
    float3 world = float3(dot(push.x, float4(input.position, 1)), dot(push.y, float4(input.position, 1)),
                          dot(push.z, float4(input.position, 1)));
    VertexOutput output;
    output.position = mul(cascade.view.clipFromWorld, float4(world, 1));
    output.uv = input.uv;
    return output;
}

// only for materials with holes in them
[shader("fragment")]
void fragmentMain(VertexOutput input)
{
    MaterialConstants constants = material.constants;
    float alpha = material.baseColor.Sample(material.baseColorSampler, input.uv).a * constants.baseColor.a;
    if (alpha < constants.alphaCutoff) discard;
}
