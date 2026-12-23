import push_matrix;
import ui;

struct Params
{
    [Range(0.1, 0.6, 0.4)] float size;
    [Range(0.5, 3, 1.2)] float spacing;
    [Range(0, 1, 0.25)] float shading;
    [Color(1, 1, 1)] float3 tint;
};

struct Cubes
{
    ConstantBuffer<Params> params;
};
ParameterBlock<Cubes> cubes;

struct Push
{
    PushMatrix clipFromGrid;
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

    Params params = cubes.params;
    float light = lerp(1.0, dot(normal, float3(0.3, 0.8, 0.5)), params.shading);
    VertexOutput output;
    output.position = push.clipFromGrid.transform(float4((cell - 1.0) * params.spacing + local * params.size, 1));
    output.color = (0.15 + 0.4 * cell) * light * params.tint;
    return output;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target
{
    return float4(input.color, 1);
}
