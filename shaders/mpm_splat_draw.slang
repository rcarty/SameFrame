import mpm_common;
import mpm_floor;

struct Drawing
{
    ConstantBuffer<View> view;
    StructuredBuffer<ScreenSplat> splats;
    StructuredBuffer<uint> order;
};
ParameterBlock<Drawing> drawing;

struct SplatOutput
{
    float4 position : SV_Position;
    float2 offset : OFFSET;
    nointerpolation float3 conic : CONIC;
    nointerpolation float4 color : COLOR;
};

static const float2 kCorners[] = { float2(-1, -1), float2(1, -1), float2(1, 1),
                                   float2(-1, -1), float2(1, 1), float2(-1, 1) };

[shader("vertex")]
SplatOutput splatVertex(uint id : SV_VertexID, uint instance : SV_InstanceID)
{
    ScreenSplat splat = drawing.splats[drawing.order[instance]];
    SplatOutput output;
    output.offset = kCorners[id] * splat.radius;
    // an empty quad off the screen if it can't be seen
    float2 position = (splat.center + output.offset) / drawing.view.size * 2.0 - 1.0;
    output.position = splat.radius > 0.0 ? float4(position, 0, 1) : float4(2, 2, 2, 1);
    output.conic = splat.conic.xyz;
    output.color = unpackColor(splat.color);
    return output;
}

[shader("fragment")]
float4 splatFragment(SplatOutput input) : SV_Target
{
    float2 d = input.offset;
    float distance = input.conic.x * d.x * d.x + 2.0 * input.conic.y * d.x * d.y +
                     input.conic.z * d.y * d.y;
    float alpha = min(0.99, input.color.a * exp(-0.5 * distance));
    if (distance < 0.0 || alpha < 1.0 / 255.0) discard;
    return float4(input.color.rgb * alpha, alpha);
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
