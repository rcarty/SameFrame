struct Push
{
    float4x4 clipFromGrid;
};

[[vk::push_constant]] ConstantBuffer<Push> push;

struct VertexOutput
{
    float4 position : SV_Position;
    float3 color : COLOR;
};

// 27 small cubes in a 3 x 3 x 3 grid
[shader("vertex")]
VertexOutput vertexMain(uint id : SV_VertexID, uint instance : SV_InstanceID)
{
    static const float2 corners[] = { float2(-1, -1), float2(1, -1), float2(1, 1),
                                      float2(-1, -1), float2(1, 1), float2(-1, 1) };
    uint axis = id / 6 % 3;
    float side = id < 18 ? 1.0 : -1.0;
    float3 normal = float3(axis == 0 ? side : 0.0, axis == 1 ? side : 0.0, axis == 2 ? side : 0.0);
    float3 u = abs(normal.zxy);
    float3 v = normal.yzx;
    float2 corner = corners[id % 6];
    float3 local = normal + u * corner.x + v * corner.y;
    float3 cell = float3(instance % 3, instance / 3 % 3, instance / 9);

    VertexOutput output;
    output.position = mul(push.clipFromGrid, float4((cell - 1.0) * 1.2 + local * 0.4, 1));
    output.color = (0.15 + 0.4 * cell) * (0.75 + 0.25 * dot(normal, float3(0.3, 0.8, 0.5)));
    return output;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target
{
    return float4(input.color, 1);
}
