import mpm_common;

struct FloorOutput
{
    float4 position : SV_Position;
    float2 screen : SCREEN;
};

// one triangle that covers the screen
FloorOutput floorCorner(uint id)
{
    FloorOutput output;
    output.screen = float2(id == 1 ? 3 : -1, id == 2 ? 3 : -1);
    output.position = float4(output.screen, 0, 1);
    return output;
}

float4 floorColor(float2 screen, View view)
{
    float2 slope = screen * view.size * 0.5 / view.focal;
    float3 ray = normalize(view.right.xyz * slope.x + view.up.xyz * slope.y - view.back.xyz);
    // fwidth has to run for every pixel, so the ones above the horizon are hidden after
    float2 hit = view.eye.xz - ray.xz * view.eye.y / min(ray.y, -1e-4);
    float2 cell = hit * 4.0;
    float2 lines = abs(frac(cell - 0.5) - 0.5) / max(fwidth(cell), 1e-4);
    float line = 1.0 - min(min(lines.x, lines.y), 1.0);
    float fade = ray.y < -1e-4 ? exp(-length(hit) * 0.45) : 0.0;
    float3 color = float3(0.051, 0.055, 0.067);
    color += (float3(0.035, 0.04, 0.05) + float3(0.07, 0.085, 0.1) * line) * fade;
    return float4(color, 1);
}
