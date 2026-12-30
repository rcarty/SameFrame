// what drawing with a vertex shader and with a mesh shader have in common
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

struct VertexOutput
{
    float4 position : SV_Position;
    float3 world : WORLD;
    float3 normal : NORMAL;
    float3 local : LOCAL;
    float3 localNormal : LOCALNORMAL;
    nointerpolation uint material : MATERIAL;
    nointerpolation uint lod : LOD;  // in 3 bits, with the meshlet above them
    nointerpolation float shade : SHADE;
    nointerpolation float radius : RADIUS;
};

VertexOutput transform(float3 position, float3 normal, uint instance, uint meshlet)
{
    Object object = drawing.objects[instance & 0xfffffff];
    float3 axis = unpackAxis(object.axis);
    float angle = spinAngle(object, drawing.frame);
    VertexOutput output;
    output.world = objectCenter(object, drawing.frame) + spin(position, axis, angle) * object.centerRadius.w;
    output.position = mul(drawing.frame.view.clipFromWorld, float4(output.world, 1));
    output.normal = spin(normal, axis, angle);
    output.local = position;
    output.localNormal = normal;
    output.material = object.material;
    output.lod = instance >> 28 | meshlet << 3;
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

// paint replaces the texture where its alpha is 1
// inlined because Slang writes bad WGSL when it passes the input on
[ForceInline]
float4 shade(VertexOutput input, float4 paint)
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
    float3 toEye = drawing.frame.view.eye.xyz - input.world;
    float3 sun = sunDirection();
    float3 planet = sampleColor(input.material, normalize(input.world).xy * 0.5 + 0.5).rgb;
    float3 tint = drawing.materials[input.material].tint.rgb;
    float3 color = shadePlanet(paint.a > 0 ? paint.rgb : planet * tint, input.world, normalize(toEye), sun);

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
        float3 stone = drawing.params.showDetail != 0 ? kDetailColors[input.lod & 7] : surface.rgb * tint;
        if (paint.a > 0) stone = paint.rgb;
        color = shadeRock(stone * input.shade, input.world, normal, sun);
    }
    float distance = length(toEye);
    float4 dust = ringDust(drawing.frame.view.eye.xyz, -toEye / distance, distance, sun);
    return finish(color * (1 - dust.a) + dust.rgb);
}
