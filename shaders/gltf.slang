import gltf_common;
import ui;
#if RAY_QUERY
import bindless;
// the depth pass and the main one have to put vertices in exactly the same place
#define EXACT precise
#else
#define EXACT  // WGSL has nothing like it
#endif

struct Params
{
    [Group("Light")] [Range(-180, 180, 160)] float lightTurn;
    [Range(0, 90, 75)] float lightHeight;
    [Range(0, 20, 4)] float lightStrength;
    [Color(1, 0.93, 0.82)] float3 lightColor;
    [Group("Sky")] [Range(0, 2, 1)] float skyLight;
    [Range(0, 4, 1)] float exposure;
#if RAY_QUERY
    [Group("Shadows")] bool rayShadows;  // only does something on GPUs with ray tracing
    [Range(0, 5, 0.5)] float sunSize;    // in degrees, bigger makes softer shadows
    [Range(1, 16, 4)] uint shadowRays;
#endif
};

static const uint kCascades = 3;

// matches ViewConstants in gltf_demo.cpp
struct View
{
    float4x4 clipFromWorld;
    float4x4 shadowFromWorld[kCascades];
    float4 cameraPosition;
    float4 lightDirection;
    float4 shadowTexels;  // the size of one in each cascade, then one over the map's width
    float4 rayRight;
    float4 rayUp;
    float4 rayForward;
    float4 irradiance[9];
    float2 skyTurn;  // sine and cosine
    float skyMaxMip;
    uint encodeSrgb;
};

struct SceneData
{
    ConstantBuffer<Params> params;
    ConstantBuffer<View> view;
    DepthTexture2DArray shadows;
    SamplerComparisonState shadowSampler;
    TextureCube sky;
    Texture2D skyPicture;
    SamplerState skySampler;
};
ParameterBlock<SceneData> scene;

struct Material
{
    ConstantBuffer<MaterialConstants> constants;
    Texture2D baseColor;
    Texture2D metallicRoughness;
    Texture2D normal;
    Texture2D occlusion;
    Texture2D emissive;
    SamplerState baseColorSampler;
    SamplerState metallicRoughnessSampler;
    SamplerState normalSampler;
    SamplerState occlusionSampler;
    SamplerState emissiveSampler;
};
ParameterBlock<Material> material;

[[vk::push_constant]] ConstantBuffer<WorldRows> push;

struct VertexInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv : TEXCOORD;
};

struct VertexOutput
{
    [vk::invariant] float4 position : SV_Position;
    float3 world : WORLD;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv : TEXCOORD;
};

[shader("vertex")]
VertexOutput vertexMain(VertexInput input)
{
    float4 local = float4(input.position, 1);
    float3 x = push.x.xyz;
    float3 y = push.y.xyz;
    float3 z = push.z.xyz;
    // the inverse transpose without its scale, so uneven scales keep normals right
    float3 cofactorX = cross(y, z);
    float3 cofactorY = cross(z, x);
    float3 cofactorZ = cross(x, y);
    float mirror = dot(x, cofactorX) < 0 ? -1.0 : 1.0;

    VertexOutput output;
    EXACT float3 world = float3(dot(push.x, local), dot(push.y, local), dot(push.z, local));
    EXACT float4 position = mul(scene.view.clipFromWorld, float4(world, 1));
    output.world = world;
    output.position = position;
    output.normal = mirror * float3(dot(cofactorX, input.normal), dot(cofactorY, input.normal),
                                    dot(cofactorZ, input.normal));
    float3 tangent = input.tangent.xyz;
    output.tangent = float4(dot(x, tangent), dot(y, tangent), dot(z, tangent), input.tangent.w * mirror);
    output.uv = input.uv;
    return output;
}

static const float kPi = 3.14159265;

float3 safeNormalize(float3 v)
{
    return v * rsqrt(max(dot(v, v), 1e-20));
}

// for meshes with no tangents, from how the position and uv change across the screen
float3x3 tangentFrame(float3 normal, float3 dpx, float3 dpy, float2 duvx, float2 duvy)
{
    float3 px = cross(dpy, normal);
    float3 py = cross(normal, dpx);
    float3 tangent = px * duvx.x + py * duvy.x;
    float3 bitangent = px * duvx.y + py * duvy.y;
    float scale = rsqrt(max(max(dot(tangent, tangent), dot(bitangent, bitangent)), 1e-30));
    // screen handedness cancels out here, so it's the same on every API
    float side = dot(dpx, px) < 0 ? -1.0 : 1.0;
    // v runs down the image, but the bitangent has to point up it
    return float3x3(tangent * scale * side, bitangent * -scale * side, normal);
}

float3 fresnel(float3 f0, float cosine)
{
    return f0 + (1 - f0) * pow(saturate(1 - cosine), 5);
}

float3 directLight(float3 n, float3 v, float3 l, float3 diffuse, float3 f0, float roughness)
{
    float3 h = safeNormalize(v + l);
    float nl = saturate(dot(n, l));
    float nv = max(dot(n, v), 1e-4);
    float nh = saturate(dot(n, h));
    float a = roughness * roughness;
    float a2 = a * a;
    // GGX, with height-correlated Smith shadowing
    float d = nh * nh * (a2 - 1) + 1;
    float distribution = a2 / (kPi * d * d);
    float shadowing = 0.5 / max(nl * sqrt(nv * nv * (1 - a2) + a2) + nv * sqrt(nl * nl * (1 - a2) + a2), 1e-5);
    float3 f = fresnel(f0, saturate(dot(v, h)));
    return ((1 - f) * diffuse / kPi + f * distribution * shadowing) * nl;
}

// turns the sky so that its sun is on the same side as the light
float3 toSky(float3 direction)
{
    float2 turn = scene.view.skyTurn;
    return float3(direction.x * turn.y - direction.z * turn.x, direction.y,
                  direction.z * turn.y + direction.x * turn.x);
}

// light from the whole sky, as spherical harmonics
float3 skyIrradiance(float3 normal)
{
    float3 n = toSky(normal);
    View view = scene.view;
    float3 light = view.irradiance[0].rgb + view.irradiance[1].rgb * n.y + view.irradiance[2].rgb * n.z +
                   view.irradiance[3].rgb * n.x + view.irradiance[4].rgb * n.x * n.y +
                   view.irradiance[5].rgb * n.y * n.z + view.irradiance[6].rgb * (3 * n.z * n.z - 1) +
                   view.irradiance[7].rgb * n.x * n.z + view.irradiance[8].rgb * (n.x * n.x - n.y * n.y);
    return max(light, 0);
}

float shadowAt(uint index, float3 position)
{
    float2 uv = float2(position.x, -position.y) * 0.5 + 0.5;
    float texel = scene.view.shadowTexels.w;
    float lit = 0;
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            float3 place = float3(uv + float2(x, y) * texel, index);
            lit += scene.shadows.SampleCmpLevelZero(scene.shadowSampler, place, position.z);
        }
    }
    return lit / 9;
}

interface ISunlight
{
    // 1 in the light, 0 in the shade
    static float at(float3 world, float3 normal, float2 pixel);
};

struct MappedSunlight : ISunlight
{
    static float at(float3 world, float3 normal, float2 pixel)
    {
        float3 l = scene.view.lightDirection.xyz;
        float slope = 1 - saturate(dot(normal, l));
        float lit = 0;
        float left = 1;
        for (uint i = 0; i < kCascades; ++i)
        {
            // step off the surface, so it doesn't shade itself
            float3 start = world + (normal * (1 + 2 * slope) + l) * scene.view.shadowTexels[i];
            float3 position = mul(scene.view.shadowFromWorld[i], float4(start, 1)).xyz;
            float edge = max(abs(position.x), abs(position.y));
            float weight = left * saturate((0.98 - edge) * 10);
            if (weight > 0) lit += weight * shadowAt(i, position);
            left -= weight;
            if (left <= 0) break;
        }
        return lit + left;
    }
};

#if RAY_QUERY
// matches RayMesh in ray_scene.cpp
struct RayMesh
{
    Texture2D.Handle baseColor;
    SamplerState.Handle baseColorSampler;
    uint firstIndex;
    int baseVertex;
    float alpha;
    float alphaCutoff;
};

// matches SceneVertex in gltf_scene.h
struct RayVertex
{
    float skipped[10];
    float2 uv;
};

struct RayData
{
    RaytracingAccelerationStructure world;
    StructuredBuffer<RayMesh> meshes;
    StructuredBuffer<uint> indices;
    StructuredBuffer<RayVertex> vertices;
};
ParameterBlock<RayData> rays;

// false where a material has a hole
bool isSolid(uint meshIndex, uint triangle, float2 barycentrics)
{
    RayMesh mesh = rays.meshes[meshIndex];
    float2 uv[3];
    for (uint i = 0; i < 3; ++i)
    {
        uint index = rays.indices[mesh.firstIndex + triangle * 3 + i];
        uv[i] = rays.vertices[mesh.baseVertex + int(index)].uv;
    }
    float2 place = uv[0] + (uv[1] - uv[0]) * barycentrics.x + (uv[2] - uv[0]) * barycentrics.y;
    float alpha = nonuniform(mesh.baseColor).SampleLevel(nonuniform(mesh.baseColorSampler), place, 0).a;
    return alpha * mesh.alpha >= mesh.alphaCutoff;
}

bool isBlocked(float3 origin, float3 direction)
{
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0;
    ray.TMax = 1e30;
    // like the shadow maps, only sides that face the sun cast shadows, so solid things don't shade themselves
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_CULL_FRONT_FACING_TRIANGLES> query;
    query.TraceRayInline(rays.world, RAY_FLAG_NONE, 0xff, ray);
    while (query.Proceed())
    {
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            isSolid(query.CandidateInstanceID(), query.CandidatePrimitiveIndex(),
                    query.CandidateTriangleBarycentrics()))
        {
            query.CommitNonOpaqueTriangleHit();
        }
    }
    return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
}

struct TracedSunlight : ISunlight
{
    static float at(float3 world, float3 normal, float2 pixel)
    {
        float3 l = scene.view.lightDirection.xyz;
        float size = max(length(world), distance(world, scene.view.cameraPosition.xyz));
        float3 origin = world + normal * (size * 2e-4);
        float radius = tan(radians(scene.params.sunSize * 0.5));
        uint count = radius > 0 ? scene.params.shadowRays : 1;

        // spread over a disk, and turned by a different amount at each pixel
        float3 side = normalize(cross(l, abs(l.y) < 0.9 ? float3(0, 1, 0) : float3(1, 0, 0)));
        float3 up = cross(side, l);
        float turn = 2 * kPi * frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
        float lit = 0;
        for (uint i = 0; i < count; ++i)
        {
            float angle = turn + i * 2.39996323;
            float2 place = float2(cos(angle), sin(angle)) * (radius * sqrt((i + 0.5) / count));
            lit += isBlocked(origin, l + side * place.x + up * place.y) ? 0.0 : 1.0;
        }
        return lit / count;
    }
};
#endif

// Karis's fit for environment reflections, https://www.unrealengine.com/blog/physically-based-shading-on-mobile
float3 environmentReflection(float3 f0, float roughness, float nv)
{
    float4 r = roughness * float4(-1, -0.0275, -0.572, 0.022) + float4(1, 0.0425, 1.04, -0.04);
    float a = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
    return f0 * (-1.04 * a + r.z) + (1.04 * a + r.w);
}

// Khronos PBR Neutral, https://github.com/KhronosGroup/ToneMapping
float3 toneMap(float3 color)
{
    const float start = 0.8 - 0.04;
    float low = min(color.r, min(color.g, color.b));
    color -= low < 0.08 ? low - 6.25 * low * low : 0.04;
    float peak = max(color.r, max(color.g, color.b));
    float d = 1 - start;
    float newPeak = 1 - d * d / max(peak + d - start, 1e-4);
    float white = 1 - 1 / (0.15 * (peak - newPeak) + 1);
    return peak < start ? color : lerp(color * newPeak / max(peak, 1e-4), newPeak.xxx, white);
}

float3 toSrgb(float3 color)
{
    color = saturate(color);
    float3 high = 1.055 * pow(max(color, 1e-6), 1 / 2.4) - 0.055;
    return select(color <= 0.0031308, color * 12.92, high);
}

float3 toScreen(float3 color)
{
    color = toneMap(color * scene.params.exposure);
    return scene.view.encodeSrgb != 0 ? toSrgb(color) : color;
}

float4 shade<Sunlight : ISunlight>(VertexOutput input, bool front)
{
    MaterialConstants constants = material.constants;
    Params params = scene.params;

    // everything that needs derivatives comes before any branch, for WGSL
    float4 baseColor = material.baseColor.Sample(material.baseColorSampler, input.uv) * constants.baseColor;
    float4 surface = material.metallicRoughness.Sample(material.metallicRoughnessSampler, input.uv);
    float3 bump = material.normal.Sample(material.normalSampler, input.uv).xyz * 2 - 1;
    float occlusion = material.occlusion.Sample(material.occlusionSampler, input.uv).r;
    float3 emissive = material.emissive.Sample(material.emissiveSampler, input.uv).rgb * constants.emissive.rgb;
    float3 dpx = ddx(input.world);
    float3 dpy = ddy(input.world);
    float2 duvx = ddx(input.uv);
    float2 duvy = ddy(input.uv);

    if (baseColor.a < constants.alphaCutoff) discard;

    float3 normal = safeNormalize(input.normal);
    float3x3 frame = tangentFrame(normal, dpx, dpy, duvx, duvy);
    if (input.tangent.w != 0)
    {
        float3 tangent = safeNormalize(input.tangent.xyz);
        frame = float3x3(tangent, cross(normal, tangent) * (input.tangent.w < 0 ? -1.0 : 1.0), normal);
    }
    bump.xy *= constants.normalScale;
    bump.z = constants.normalScale == 0 ? 1.0 : bump.z;
    float3 n = safeNormalize(mul(bump, frame));
    if (!front) n = -n;

    float metallic = saturate(surface.b * constants.metallic);
    float roughness = clamp(surface.g * constants.roughness, 0.045, 1);
    float3 diffuse = baseColor.rgb * (1 - metallic);
    float3 f0 = lerp(0.04, baseColor.rgb, metallic);

    float3 v = safeNormalize(scene.view.cameraPosition.xyz - input.world);
    float3 l = scene.view.lightDirection.xyz;
    float3 facing = front ? normal : -normal;
    float3 color = 0;
    if (dot(facing, l) > 0)
    {
        color = directLight(n, v, l, diffuse, f0, roughness) * params.lightColor * params.lightStrength;
        // bumps can face away from the sun when the surface doesn't
        if (any(color > 0)) color *= Sunlight.at(input.world, facing, input.position.xy);
    }

    float3 reflected = environmentReflection(f0, roughness, saturate(dot(n, v)));
    float3 mirrored = scene.sky.SampleLevel(scene.skySampler, toSky(reflect(-v, n)), roughness * scene.view.skyMaxMip).rgb;
    float3 sky = diffuse * skyIrradiance(n) + reflected * mirrored;
    color += sky * params.skyLight * lerp(1, occlusion, constants.occlusionStrength);
    return float4(toScreen(color + emissive), constants.isBlended != 0 ? baseColor.a : 1.0);
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input, bool front : SV_IsFrontFace) : SV_Target
{
    return shade<MappedSunlight>(input, front);
}

#if RAY_QUERY
// for the depth pass, and only for materials with holes in them
[shader("fragment")]
void fragmentHoles(VertexOutput input)
{
    float alpha = material.baseColor.Sample(material.baseColorSampler, input.uv).a * material.constants.baseColor.a;
    if (alpha < material.constants.alphaCutoff) discard;
}

[shader("fragment")]
float4 fragmentRays(VertexOutput input, bool front : SV_IsFrontFace) : SV_Target
{
    return shade<TracedSunlight>(input, front);
}
#endif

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
    float3 direction = toSky(normalize(input.ray));
    float2 uv = float2(atan2(direction.x, -direction.z) / (2 * kPi) + 0.5, acos(clamp(direction.y, -1, 1)) / kPi);
    float3 color = scene.skyPicture.SampleLevel(scene.skySampler, uv, 0).rgb;
    return float4(toScreen(color * scene.params.skyLight), 1);
}
