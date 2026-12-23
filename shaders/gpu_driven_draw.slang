import bindless;
import gpu_driven_common;
import ui;

struct Params
{
    [Group("Sun")] [Range(-180, 180, 105)] float sunTurn;
    [Range(-60, 60, 14)] float sunHeight;
    [Range(0, 10, 4)] float sunStrength;
    [Group("Surface")] [Range(0, 2, 0.4)] float bumps;
    [Range(0, 1, 0.35)] float dust;
    [Group("Rocks")] [Range(0, 1, 0)] uint showDetail;
};

struct Material
{
#if BINDLESS
    Texture2D.Handle color;  // height is in alpha
    SamplerState.Handle smooth;
#else
    uint2 color;
    uint2 smooth;
#endif
    float4 tint;
};

struct Drawing
{
    ConstantBuffer<Params> params;
    ConstantBuffer<Frame> frame;
    StructuredBuffer<Object> objects;
    StructuredBuffer<Material> materials;
#if !BINDLESS
    Texture2DArray colors;
    SamplerState smooth;
#endif
};
ParameterBlock<Drawing> drawing;

float4 sampleColor(uint material, float2 uv)
{
#if BINDLESS
    // objects in one draw have different materials
    Material item = drawing.materials[material];
    return nonuniform(item.color).Sample(nonuniform(item.smooth), uv);
#else
    return drawing.colors.Sample(drawing.smooth, float3(uv, material));
#endif
}

static const float kPlanetRadius = 60;
static const float kRingInner = 78;
static const float kRingOuter = 150;

struct VertexInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    uint instance : INSTANCE;
};

struct VertexOutput
{
    float4 position : SV_Position;
    float3 world : WORLD;
    float3 normal : NORMAL;
    float3 local : LOCAL;
    float3 localNormal : LOCALNORMAL;
    nointerpolation uint material : MATERIAL;
    nointerpolation uint lod : LOD;
    nointerpolation float shade : SHADE;
    nointerpolation float radius : RADIUS;
};

float3 unpackAxis(float2 packed)
{
    float3 v = float3(packed, 1 - abs(packed.x) - abs(packed.y));
    float under = max(-v.z, 0);
    v.x += v.x < 0 ? under : -under;
    v.y += v.y < 0 ? under : -under;
    return normalize(v);
}

float3 spin(float3 v, float3 axis, float angle)
{
    float c = cos(angle);
    return v * c + cross(axis, v) * sin(angle) + axis * dot(axis, v) * (1 - c);
}

[shader("vertex")]
VertexOutput vertexMain(VertexInput input)
{
    Object object = drawing.objects[input.instance & 0xfffffff];
    float3 axis = unpackAxis(object.axis);
    float angle = frac(object.turn + object.turnsPerSecond * drawing.frame.eye.w) * kTau;
    VertexOutput output;
    output.world = objectCenter(object, drawing.frame) + spin(input.position, axis, angle) * object.centerRadius.w;
    output.position = mul(drawing.frame.clipFromWorld, float4(output.world, 1));
    output.normal = spin(input.normal, axis, angle);
    output.local = input.position;
    output.localNormal = input.normal;
    output.material = object.material;
    output.lod = input.instance >> 28;
    output.shade = object.shade;
    output.radius = object.centerRadius.w;
    return output;
}

float3 sunDirection()
{
    float turn = radians(drawing.params.sunTurn);
    float height = radians(drawing.params.sunHeight);
    return float3(sin(turn) * cos(height), sin(height), cos(turn) * cos(height));
}

// how thick the ring is at this distance from the planet, like ringDensity() in gpu_driven_scene.cpp
float ringDensity(float distance)
{
    float t = (distance - kRingInner) / (kRingOuter - kRingInner);
    float edges = smoothstep(0, 0.04, t) * (1 - smoothstep(0.9, 1, t));
    float gap = 1 - 0.95 * (1 - smoothstep(0.02, 0.035, abs(t - 0.62)));
    float ripples = 0.75 + 0.25 * sin(t * 70) * sin(t * 23 + 1);
    return edges * gap * ripples;
}

// how much sun gets past the planet
float planetShadow(float3 world, float3 sun)
{
    float along = dot(world, sun);
    float aside = length(world - sun * along);
    return along > 0 ? 1 : smoothstep(kPlanetRadius - 1.5, kPlanetRadius + 1, aside);
}

float ringShadow(float3 world, float3 sun)
{
    float height = abs(sun.y) < 0.001 ? 0.001 : sun.y;
    float along = -world.y / height;
    if (along <= 0) return 1;
    return 1 - 0.75 * ringDensity(length(world.xz + sun.xz * along));
}

// fine dust between the rocks, along a ray that stops after `limit`
float4 ringDust(float3 eye, float3 ray, float limit, float3 sun)
{
    float slope = abs(ray.y) < 0.0001 ? 0.0001 : ray.y;
    float along = -eye.y / slope;
    if (along <= 0 || along > limit) return 0;
    float3 at = eye + ray * along;
    float amount = ringDensity(length(at.xz)) * drawing.params.dust;
    // looking along the ring goes through more of it
    amount = 1 - pow(1 - min(amount, 0.99), min(0.25 / abs(slope), 3));
    amount *= smoothstep(20, 90, along);
    float forward = pow(saturate(dot(ray, sun)), 8);
    float3 color = float3(0.42, 0.36, 0.3) * (0.12 + 1.5 * forward) * planetShadow(at, sun);
    return float4(color * drawing.params.sunStrength * 0.5 * amount, amount);
}

float3 toneMap(float3 color)
{
    // Narkowicz's fit of ACES, https://knarkowicz.wordpress.com/2016/01/06/aces-filmic-tone-mapping-curve/
    color *= 0.6;
    return saturate(color * (2.51 * color + 0.03) / (color * (2.43 * color + 0.59) + 0.14));
}

float4 finish(float3 color)
{
    color = toneMap(color);
    if (drawing.frame.screen.w != 0)
    {
        float3 high = 1.055 * pow(max(color, 1e-6), 1 / 2.4) - 0.055;
        color = select(color <= 0.0031308, color * 12.92, high);
    }
    return float4(color, 1);
}

static const float3 kDetailColors[] = { float3(0.9, 0.2, 0.15), float3(0.95, 0.6, 0.1), float3(0.4, 0.8, 0.2),
                                        float3(0.15, 0.55, 0.9), float3(0.5, 0.3, 0.85) };

float3 shadeRock(float3 color, float3 world, float3 normal, float3 sun)
{
    float light = saturate(dot(normal, sun)) * planetShadow(world, sun);
    // sunlight that comes back off the planet
    float3 toPlanet = -normalize(world);
    float lit = saturate(dot(-toPlanet, sun) * 0.5 + 0.5);
    float3 bounce = float3(0.5, 0.36, 0.24) * saturate(dot(normal, toPlanet) * 0.5 + 0.5) * lit * 0.12;
    return color * drawing.params.sunStrength * (light + bounce + 0.008);
}

float3 shadePlanet(float3 color, float3 world, float3 toEye, float3 sun)
{
    float3 normal = normalize(world);
    float day = dot(normal, sun);
    float light = smoothstep(-0.08, 1, day) * ringShadow(world, sun);
    float rim = pow(1 - saturate(dot(normal, toEye)), 4);
    float3 haze = float3(0.45, 0.6, 1) * rim * smoothstep(-0.4, 0.6, day) * 0.9;
    return (color * light + haze) * drawing.params.sunStrength;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target
{
    // everything that needs derivatives comes before any branch, for WGSL
    float3 blend = pow(abs(normalize(input.localNormal)), 4);
    blend /= blend.x + blend.y + blend.z;
    float3 at = input.local * 0.8;
    float4 surface = sampleColor(input.material, at.yz) * blend.x + sampleColor(input.material, at.zx) * blend.y +
                     sampleColor(input.material, at.xy) * blend.z;
    // bumps from how the height changes across the screen, https://jcgt.org/published/0009/03/04/
    // plain ddx() may be fine on one API and coarse on another
    float3 dpx = ddx_fine(input.world);
    float3 dpy = ddy_fine(input.world);
    float height = surface.a * drawing.params.bumps * 0.12 * input.radius;
    float2 slope = float2(ddx_fine(height), ddy_fine(height));
    float3 toEye = drawing.frame.eye.xyz - input.world;
    float3 sun = sunDirection();
    float3 planet = sampleColor(input.material, normalize(input.world).xy * 0.5 + 0.5).rgb;
    float3 tint = drawing.materials[input.material].tint.rgb;
    float3 color = shadePlanet(planet * tint, input.world, normalize(toEye), sun);

    // only the planet has no shade
    if (input.shade > 0)
    {
        float3 normal = normalize(input.normal);
        float3 px = cross(dpy, normal);
        float3 py = cross(normal, dpx);
        float area = dot(dpx, px);
        float3 tilt = (px * slope.x + py * slope.y) * (area < 0 ? -1.0 : 1.0);
        float3 bumpy = normal * max(abs(area), 1e-12) - tilt;
        normal = bumpy * rsqrt(max(dot(bumpy, bumpy), 1e-30));
        float3 stone = drawing.params.showDetail != 0 ? kDetailColors[input.lod] : surface.rgb * tint;
        color = shadeRock(stone * input.shade, input.world, normal, sun);
    }
    float distance = length(toEye);
    float4 dust = ringDust(drawing.frame.eye.xyz, -toEye / distance, distance, sun);
    return finish(color * (1 - dust.a) + dust.rgb);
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
    float along = -dot(frame.eye.xyz, ray);
    float3 closest = frame.eye.xyz + ray * along;
    float above = length(closest) - kPlanetRadius;
    if (along > 0 && above < 8)
    {
        float day = saturate(dot(closest / length(closest), sun) + 0.3);
        color += float3(0.35, 0.5, 1) * exp(-max(above, 0) * 1.1) * day * drawing.params.sunStrength * 0.35;
    }
    float4 dust = ringDust(frame.eye.xyz, ray, 1e6, sun);
    return finish(color * (1 - dust.a) + dust.rgb);
}
