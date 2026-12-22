import mpm_common;
import ui;

static const float kCellsPerMetre = 16.0;

struct Params
{
    [Range(0.1, 0.6, 0.3)] float radius;
};

struct View
{
    float4x4 clipFromWorld;
    float4 right;
    float4 up;
    float4 back;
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
    float3 middle = float3(kGridSize / 2, kFloorHeight, kGridSize / 2);
    float3 offset = (view.right.xyz * corner.x + view.up.xyz * corner.y) * drawing.params.radius;
    uint color = drawing.start[instance].color;
    ParticleOutput output;
    output.position = mul(view.clipFromWorld, float4((center + offset - middle) / kCellsPerMetre, 1));
    output.color = float3(color & 255, color >> 8 & 255, color >> 16 & 255) / 255.0;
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

struct FloorOutput
{
    float4 position : SV_Position;
    float2 cell : CELL;
};

[shader("vertex")]
FloorOutput floorVertex(uint id : SV_VertexID)
{
    float2 corner = kCorners[id] * 2.0;
    FloorOutput output;
    output.position = mul(drawing.view.clipFromWorld, float4(corner.x, 0, -corner.y, 1));
    output.cell = corner * 4.0;
    return output;
}

[shader("fragment")]
float4 floorFragment(FloorOutput input) : SV_Target
{
    float2 lines = abs(frac(input.cell - 0.5) - 0.5) / max(fwidth(input.cell), 1e-4);
    float line = 1.0 - min(min(lines.x, lines.y), 1.0);
    return float4(float3(0.10, 0.11, 0.13) + float3(0.07, 0.085, 0.1) * line, 1);
}
