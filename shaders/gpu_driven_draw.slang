import gpu_driven_common;
import gpu_driven_shading;

struct VertexInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    uint instance : INSTANCE;
};

[shader("vertex")]
VertexOutput vertexMain(VertexInput input)
{
    return transform(input.position, input.normal, input.instance, 0);
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target
{
    return shade(input, 0);
}

struct SkyOutput
{
    float4 position : SV_Position;
    float2 screen : SCREEN;
};

// one triangle that covers the screen, at the far plane
[shader("vertex")]
SkyOutput skyVertex(uint id : SV_VertexID)
{
    SkyOutput output;
    output.screen = float2(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0);
    output.position = float4(output.screen, 0, 1);
    return output;
}

uint hash(uint3 v)
{
    uint h = v.x * 0x8da6b343u ^ v.y * 0xd8163841u ^ v.z * 0xcb1ab31fu;
    h = (h ^ h >> 15) * 0x2c1b3c6du;
    h = (h ^ h >> 12) * 0x297a2d39u;
    return h ^ h >> 15;
}

float3 stars(float3 ray)
{
    const float cells = 90;
    float3 size = abs(ray);
    // just inside the cube, as rounding would pick a different cell on its faces
    float3 onCube = ray / max(size.x, max(size.y, size.z)) * (cells - 0.01);
    float3 cell = floor(onCube);
    uint h = hash(uint3(int3(cell) + 1000));
    if ((h & 15) != 0) return 0;
    float3 middle = cell + float3(h >> 4 & 255, h >> 12 & 255, h >> 20 & 255) / 255;
    float away = length(normalize(middle) - ray) * cells;
    float bright = pow(float(h >> 24) / 255, 6) * 3 + 0.08;
    return lerp(float3(1, 0.75, 0.55), float3(0.6, 0.75, 1), float(h >> 8 & 255) / 255) * bright *
           (1 - smoothstep(0.02, 0.12, away));
}

[shader("fragment")]
float4 skyFragment(SkyOutput input) : SV_Target
{
    Frame frame = drawing.frame;
    float3 ray = normalize(frame.forward.xyz + frame.right.xyz * input.screen.x + frame.up.xyz * input.screen.y);
    float3 sun = sunDirection();
    float3 color = stars(ray) + float3(0.004, 0.006, 0.012);
    float facing = saturate(dot(ray, sun));
    color += float3(1, 0.9, 0.75) * (smoothstep(0.99985, 0.99993, facing) * 40 + pow(facing, 900) * 1.5 + pow(facing, 40) * 0.12) *
             drawing.params.sunStrength * 0.25;
    // the edge of the atmosphere
    float along = -dot(frame.view.eye.xyz, ray);
    float3 closest = frame.view.eye.xyz + ray * along;
    float above = length(closest) - kPlanetRadius;
    if (along > 0 && above < 8)
    {
        float day = saturate(dot(closest / length(closest), sun) + 0.3);
        color += float3(0.35, 0.5, 1) * exp(-max(above, 0) * 1.1) * day * drawing.params.sunStrength * 0.35;
    }
    float4 dust = ringDust(frame.view.eye.xyz, ray, 1e6, sun);
    return finish(color * (1 - dust.a) + dust.rgb);
}
