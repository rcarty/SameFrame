import ocean_common;
import ocean_sky_common;
import ui;

struct Params
{
    [Group("Sun")] [Range(-180, 180, 20)] float sunTurn;
    [Range(1, 80, 5.5)] float sunHeight;
    [Group("Sky")] [Range(0, 6, 1)] float haze;
    [Range(0, 4, 1)] float exposure;
    [Range(0, 1, 0.5)] float clouds;
    [Group("Water")] [Range(0, 1, 0.25)] float ripples;  // how rough the water is between the smallest waves
    [Color(0.006, 0.055, 0.085)] float3 waterColor;
    [Color(0.02, 0.3, 0.3)] float3 crestColor;
};

// matches View in ocean.cpp
struct View
{
    float4x4 clipFromWorld;
    float4 eye;
    float4 rayRight;
    float4 rayUp;
    float4 rayForward;
    float4 sun;  // where it is, then how far through its loop the sea is
    float2 fanCenter;
    float fanStart;  // an angle around Y from +Z towards +X
    float fanAngle;
    float fanFirst;   // how far out the first row is
    float fanReach;
    float pixelAngle;
    uint encodeSrgb;
};

struct Scene
{
    ConstantBuffer<Params> params;
    ConstantBuffer<View> view;
    Texture2DArray position;
    Texture2DArray slope;
    Texture2DArray detail;
    Texture2D noise;  // bubbles, then clouds
    SamplerState wrapped;
    Texture2D sky;
    SamplerState clamped;
    StructuredBuffer<SkyLight> light;
};
ParameterBlock<Scene> scene;

// matches ocean.cpp
static const uint kFanColumns = 512;
static const uint kFanRows = 768;

struct WaterOutput
{
    float4 position : SV_Position;
    float3 world : WORLD;
    float3 rest : REST;  // where it would be on a flat sea, then its height
    float3 normal : NORMAL;
};

// a fan around the camera, with triangles that stay about the same size on the screen
[shader("vertex")]
WaterOutput waterVertex(uint id : SV_VertexID)
{
    uint column = id % (kFanColumns + 1);
    uint row = id / (kFanColumns + 1);
    float growth = log(scene.view.fanReach / scene.view.fanFirst) / float(kFanRows - 1);
    float radius = row == 0 ? 0 : scene.view.fanFirst * exp(float(row - 1) * growth);
    float step = scene.view.fanAngle / float(kFanColumns);
    float turn = scene.view.fanStart + float(column) * step;
    float2 rest = scene.view.fanCenter + radius * float2(sin(turn), cos(turn));

    float spacing = radius * max(growth, step);
    float3 moved = 0;
    float2 slope = 0;
    for (uint i = 0; i < kCascades; ++i)
    {
        float mip = log2(max(spacing * float(kSize) / kLengths[i], 1e-3));
        // a map that is only its average has nothing left to add
        if (mip >= 7) continue;
        float3 place = float3(rest / kLengths[i], i);
        moved += scene.position.SampleLevel(scene.wrapped, place, max(mip, 0)).xyz;
        slope += scene.slope.SampleLevel(scene.wrapped, place, max(mip, 0)).xy;
    }
    WaterOutput output;
    output.world = float3(rest.x, 0, rest.y) + moved;
    output.rest = float3(rest, moved.y);
    output.normal = float3(-slope.x, 1, -slope.y);
    output.position = mul(scene.view.clipFromWorld, float4(output.world, 1));
    return output;
}

float3 skyColor(float3 direction)
{
    float2 flat = direction.xz;
    float2 sun = scene.view.sun.xz;
    float cosine = dot(flat, sun) / max(length(flat) * length(sun), 1e-6);
    float up = asin(saturate(direction.y));
    float2 uv = float2(acos(clamp(cosine, -1, 1)) / kPi, sqrt(up / (0.5 * kPi)));
    return scene.sky.SampleLevel(scene.clamped, uv, 0).rgb;
}

float cloudAt(float2 place, float mip)
{
    // whole numbers of tiles, so they loop along with the sea
    float loop = scene.view.sun.w;
    float large = scene.noise.SampleLevel(scene.wrapped, place / 19 + loop * float2(1, 0), mip).g;
    float small = scene.noise.SampleLevel(scene.wrapped, place / 5.3 + loop * float2(3, 1), mip + 1.8).g;
    float amount = large * 0.72 + small * 0.28;
    return smoothstep(0, 0.3, amount - 0.75 + 0.4 * scene.params.clouds);
}

// one thin layer, a few kilometres up, which bends down to the horizon with the Earth
float4 cloudColor(float3 direction, float blur)
{
    const float earth = 6360;
    const float height = 2.5;
    float down = earth * direction.y;
    float distance = sqrt(down * down + 2 * earth * height + height * height) - down;
    float2 place = direction.xz * distance;
    float mip = max(log2(distance * blur / max(direction.y, 0.05) * 512 / 19), 0);
    float amount = cloudAt(place, mip);
    float3 sun = scene.view.sun.xyz;
    float shade = cloudAt(place + sun.xz * 0.5, mip);
    float edge = dot(direction, sun) * 0.5 + 0.5;
    float edge2 = edge * edge;
    float edge8 = edge2 * edge2 * edge2 * edge2;
    // thin edges glow when the sun is behind them
    float lit = exp(-2.2 * shade) * (0.1 + 0.55 * edge8 * edge8 * exp(-2 * amount));
    SkyLight light = scene.light[0];
    float3 color = light.sun.rgb * lit + light.sky.rgb * (0.32 - 0.14 * amount);
    float haze = exp(-distance * 0.018);
    return float4(color, amount * 0.92 * haze);
}

float3 cloudySky(float3 direction, float blur)
{
    float4 cloud = cloudColor(direction, blur);
    return lerp(skyColor(direction), cloud.rgb, cloud.a);
}

// Hill's fit of ACES, https://github.com/TheRealMJP/BakingLab/blob/master/BakingLab/ACES.hlsl
float3 filmic(float3 color)
{
    float3 x = float3(dot(color, float3(0.59719, 0.35458, 0.04823)), dot(color, float3(0.076, 0.90834, 0.01566)),
                      dot(color, float3(0.0284, 0.13383, 0.83777)));
    x = (x * (x + 0.0245786) - 0.000090537) / (x * (0.983729 * x + 0.432951) + 0.238081);
    return float3(dot(x, float3(1.60475, -0.53108, -0.07367)), dot(x, float3(-0.10208, 1.10813, -0.00605)),
                  dot(x, float3(-0.00327, -0.07276, 1.07602)));
}

float3 toScreen(float3 color)
{
    // brighter as the sun goes down, the way a camera would be
    SkyLight light = scene.light[0];
    float lit = dot(light.sky.rgb + light.sun.rgb * scene.view.sun.y * 0.25, float3(0.2126, 0.7152, 0.0722));
    color = saturate(filmic(color * (scene.params.exposure * 1.6 / lit)));
    if (scene.view.encodeSrgb == 0) return color;
    return select(color <= 0.0031308, color * 12.92, 1.055 * pow(max(color, 1e-6), 1 / 2.4) - 0.055);
}

struct Surface
{
    float3 normal;
    float roughness;  // the variance of its slope, over every wave too small to see
    float foam;
};

Surface readWater(float2 rest, float2 along, float across, float stretch)
{
    // several samples along the view, as a pixel covers a long thin strip of a flat sea
    const uint taps = 6;
    float reach = min(stretch, 24.0);
    float width = across * 1.3 * max(reach / float(taps), 1) * max(stretch / reach, 1);
    float4 slope = 0;
    float shear = 0;
    Surface surface;
    surface.roughness = 0;
    surface.foam = 0;
    for (uint i = 0; i < kCascades; ++i)
    {
        float mip = clamp(log2(width * float(kSize) / kLengths[i]), 0, 8);
        float4 slopeHere = 0;
        float3 detail = 0;
        for (uint tap = 0; tap < taps; ++tap)
        {
            float2 place = rest + along * ((float(tap) + 0.5) / float(taps) - 0.5) * across * stretch;
            float3 at = float3(place / kLengths[i], i);
            slopeHere += scene.slope.SampleLevel(scene.wrapped, at, mip);
            detail += scene.detail.SampleLevel(scene.wrapped, at, mip).xyz;
        }
        slopeHere /= float(taps);
        detail /= float(taps);
        slope += slopeHere;
        shear += detail.x;
        surface.roughness += max(detail.y - dot(slopeHere.xy, slopeHere.xy), 0);
        surface.foam = max(surface.foam, detail.z);
    }
    float2 stretched = 1 + slope.zw;
    float up = max(stretched.x * stretched.y - shear * shear, 0.15);
    surface.normal = normalize(float3(slope.y * shear - stretched.y * slope.x, up,
                                      slope.x * shear - stretched.x * slope.y));
    return surface;
}

// breaks smooth foam up into patches, then into lace as it gets old
float foamCover(float2 rest, float across, float amount)
{
    float4 mips = max(log2(across * 512 / float4(83, 17, 9.7, 3.1)), 0);
    float patches = scene.noise.SampleLevel(scene.wrapped, rest / 83, mips.x).g * 0.5 +
                    scene.noise.SampleLevel(scene.wrapped, rest / 17, mips.y).g * 0.5;
    float lace = scene.noise.SampleLevel(scene.wrapped, rest / 9.7, mips.z).r * 0.6 +
                 scene.noise.SampleLevel(scene.wrapped, rest.yx / 3.1, mips.w).r * 0.4;
    float left = saturate(amount * 1.5 + (patches - 0.5) * 2.2 * saturate(amount * 4) - 0.25);
    // the lace fades to its average far away, where it's smaller than a pixel
    float near = smoothstep(1 - left, 1.45 - left * 0.9, lace);
    return lerp(near * 0.85 + left * left * 0.12, left * left * 0.7, saturate(across * 5 - 0.3));
}

// Smith shadowing, for a slope variance
float hidden(float cosine, float variance)
{
    float x = cosine / sqrt(max((1 - cosine * cosine) * variance * 2, 1e-7));
    if (x >= 1.6) return 0;
    return (1 - 1.259 * x + 0.396 * x * x) / (3.535 * x + 2.181 * x * x);
}

// https://hal.inria.fr/inria-00443630
float3 sunGlitter(float3 normal, float3 view, float3 sun, float variance)
{
    float3 halfway = normalize(view + sun);
    float up = max(halfway.y, 1e-3);
    float2 slope = halfway.xz / up - normal.xz / normal.y;
    float each = variance * 0.5;
    float chance = exp(-dot(slope, slope) / (2 * each)) / (2 * kPi * each);
    float fresnel = 0.02 + 0.98 * pow(saturate(1 - dot(view, halfway)), 5);
    float seen = max(dot(normal, view), 0.03);
    float lit = max(dot(normal, sun), 0.03);
    float up2 = up * up;
    return scene.light[0].sun.rgb * fresnel * chance / (4 * up2 * up2 * seen * (1 + hidden(seen, each) + hidden(lit, each)));
}

[shader("fragment")]
float4 waterFragment(WaterOutput input) : SV_Target
{
    float3 toEye = scene.view.eye.xyz - input.world;
    float distance = length(toEye);
    float3 view = toEye / distance;
    float3 sun = scene.view.sun.xyz;
    float across = distance * scene.view.pixelAngle;
    float2 along = view.xz / max(length(view.xz), 1e-4);
    float tilt = dot(normalize(input.normal), view);
    Surface surface = readWater(input.rest.xy, along, across, 1 / max(tilt, 0.004));

    float variance = surface.roughness + 0.001 + 0.02 * scene.params.ripples;
    float3 normal = surface.normal;
    // a wave can't be seen from behind
    float facing = dot(normal, view);
    if (facing < 0.02) normal = normalize(normal + view * (0.02 - facing));
    float seen = max(dot(normal, view), 0.02);
    float rough = sqrt(variance);
    float fresnel = 0.02 + 0.98 * pow(1 - seen, 5 * exp(-2.69 * rough)) / (1 + 22.7 * pow(rough, 1.5));

    // rough water leans towards the eye, so it shows a higher part of the sky
    float3 mirrored = reflect(-view, normal);
    mirrored.y = abs(mirrored.y) + rough * 0.6 * (1 - seen);
    float3 color = cloudySky(normalize(mirrored), across / distance + rough * 1.5) * fresnel;

    SkyLight light = scene.light[0];
    color += sunGlitter(normal, view, sun, variance);

    float3 inside = scene.params.waterColor * (light.sky.rgb + light.sun.rgb * sun.y * 0.5) / kPi;
    // light shines through the thin tops of waves, https://www.gdcvault.com/play/1025819
    float height = max(input.rest.z + 0.6, 0);
    float through = pow(saturate(dot(sun, -view)), 4) * pow(saturate(0.5 - 0.5 * dot(sun, normal)), 3);
    inside += scene.params.crestColor * light.sun.rgb * height * (0.12 * through + 0.003 * seen * seen);
    color += inside * (1 - fresnel);

    float foam = foamCover(input.rest.xy, across, surface.foam);
    float3 white = 0.75 / kPi * (light.sky.rgb + light.sun.rgb * max(dot(normalize(normal + float3(0, 0.5, 0)), sun), 0));
    color = lerp(color, white, foam);

    float haze = 1 - exp(-distance * (0.00002 + 0.00004 * scene.params.haze));
    float3 horizon = skyColor(normalize(float3(-view.x, 0.004, -view.z)));
    float level = 1 - view.y * view.y;
    color = lerp(color, lerp(light.sky.rgb / kPi, horizon, level * level), haze);
    return float4(toScreen(color), 1);
}

struct SkyOutput
{
    float4 position : SV_Position;
    float3 ray : RAY;
};

// one triangle that covers the screen, as far away as it can be
[shader("vertex")]
SkyOutput skyVertex(uint id : SV_VertexID)
{
    float2 corner = float2(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0);
    SkyOutput output;
    output.position = float4(corner, 0, 1);
    output.ray = scene.view.rayForward.xyz + corner.x * scene.view.rayRight.xyz + corner.y * scene.view.rayUp.xyz;
    return output;
}

[shader("fragment")]
float4 skyFragment(SkyOutput input) : SV_Target
{
    float3 direction = normalize(input.ray);
    float3 color = skyColor(float3(direction.x, max(direction.y, 0.002), direction.z));
    // the sun is a quarter of a degree from its middle to its edge
    float away = length(direction - scene.view.sun.xyz);
    float3 disc = scene.light[0].sun.rgb * 300 * (1 - smoothstep(-0.7, 0.7, (away - 0.0047) / scene.view.pixelAngle));
    float3 glow = scene.light[0].sun.rgb * 0.06 * exp(-away * 45);
    color += disc + glow;
    if (direction.y > 0)
    {
        float4 cloud = cloudColor(direction, scene.view.pixelAngle);
        color = lerp(color, cloud.rgb, cloud.a);
    }
    return float4(toScreen(color), 1);
}
