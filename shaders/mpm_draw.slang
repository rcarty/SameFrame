import mpm_common;
import mpm_floor;
import ui;

struct Params
{
    [Group("Drawing")] [Range(0.1, 0.6, 0.3)] float radius;
};

struct Drawing
{
    ConstantBuffer<Params> params;
    ConstantBuffer<View> view;
    StructuredBuffer<StartParticle> start;
    StructuredBuffer<Particle> particles;
};
ParameterBlock<Drawing> drawing;

struct ParticleOutput
{
    float4 position : SV_Position;
    float3 color : COLOR;
    float2 local : LOCAL;
};

static const float2 kCorners[] = { float2(-1, -1), float2(1, -1), float2(1, 1),
                                   float2(-1, -1), float2(1, 1), float2(-1, 1) };

[shader("vertex")]
ParticleOutput particleVertex(uint id : SV_VertexID, uint instance : SV_InstanceID)
{
    float2 corner = kCorners[id];
    View view = drawing.view;
    float3 center = drawing.particles[instance].positionMass.xyz;
    float3 offset = (view.right.xyz * corner.x + view.up.xyz * corner.y) * drawing.params.radius;
    ParticleOutput output;
    output.position = mul(view.clipFromWorld, float4(worldFromGrid(center + offset), 1));
    output.color = unpackColor(drawing.start[instance].color).rgb;
    output.local = corner;
    return output;
}

[shader("fragment")]
float4 particleFragment(ParticleOutput input) : SV_Target
{
    float height = 1.0 - dot(input.local, input.local);
    if (height < 0.0) discard;
    View view = drawing.view;
    float3 normal = view.right.xyz * input.local.x + view.up.xyz * input.local.y +
                    view.back.xyz * sqrt(height);
    float light = 0.45 + 0.6 * max(0.0, dot(normal, float3(0.42, 0.75, 0.51)));
    return float4(input.color * light, 1);
}

[shader("vertex")]
FloorOutput floorVertex(uint id : SV_VertexID)
{
    return floorCorner(id);
}

[shader("fragment")]
float4 floorFragment(FloorOutput input) : SV_Target
{
    return floorColor(input.screen, drawing.view);
}
