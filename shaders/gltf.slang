import ui;

struct Params
{
    [Range(-180, 180, 35)] float lightTurn;
    [Range(0, 90, 50)] float lightHeight;
    [Range(0, 10, 3)] float lightStrength;
    [Color(1, 0.96, 0.9)] float3 lightColor;
    [Range(0, 2, 0.6)] float ambient;
    [Range(0, 4, 1)] float exposure;
};

struct View
{
    float4x4 clipFromWorld;
    float4 cameraPosition;
    uint encodeSrgb;
};

struct SceneData
{
    ConstantBuffer<Params> params;
    ConstantBuffer<View> view;
};
ParameterBlock<SceneData> scene;

// matches MaterialConstants in gltf_demo.cpp
struct MaterialConstants
{
    float4 baseColor;
    float4 emissive;
    float metallic;
    float roughness;
    float normalScale;
    float occlusionStrength;
    float alphaCutoff;
    uint isBlended;
};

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

struct Push
{
    float4 worldFromLocal[3];  // rows
};

[[vk::push_constant]] ConstantBuffer<Push> push;

struct VertexInput
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv : TEXCOORD;
};

struct VertexOutput
{
    float4 position : SV_Position;
    float3 world : WORLD;
    float3 normal : NORMAL;
    float4 tangent : TANGENT;
    float2 uv : TEXCOORD;
};

[shader("vertex")]
VertexOutput vertexMain(VertexInput input)
{
    float4 local = float4(input.position, 1);
    float3 x = push.worldFromLocal[0].xyz;
    float3 y = push.worldFromLocal[1].xyz;
    float3 z = push.worldFromLocal[2].xyz;
    // the inverse transpose without its scale, so uneven scales keep normals right
    float3 cofactorX = cross(y, z);
    float3 cofactorY = cross(z, x);
    float3 cofactorZ = cross(x, y);
    float mirror = dot(x, cofactorX) < 0 ? -1.0 : 1.0;

    VertexOutput output;
    output.world = float3(dot(push.worldFromLocal[0], local), dot(push.worldFromLocal[1], local),
                          dot(push.worldFromLocal[2], local));
    output.position = mul(scene.view.clipFromWorld, float4(output.world, 1));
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

float3 skyColor(float3 direction)
{
    return lerp(float3(0.25, 0.22, 0.2), float3(0.6, 0.75, 1), direction.y * 0.5 + 0.5);
}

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

[shader("fragment")]
float4 fragmentMain(VertexOutput input, bool front : SV_IsFrontFace) : SV_Target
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
    float turn = radians(params.lightTurn);
    float height = radians(params.lightHeight);
    float3 l = float3(sin(turn) * cos(height), sin(height), cos(turn) * cos(height));
    float3 color = directLight(n, v, l, diffuse, f0, roughness) * params.lightColor * params.lightStrength;

    // a plain sky stands in for an environment map
    float3 reflected = environmentReflection(f0, roughness, saturate(dot(n, v)));
    float3 sky = diffuse * skyColor(n) + reflected * skyColor(reflect(-v, n));
    color += sky * params.ambient * lerp(1, occlusion, constants.occlusionStrength);
    color = toneMap((color + emissive) * params.exposure);
    if (scene.view.encodeSrgb != 0) color = toSrgb(color);
    return float4(color, constants.isBlended != 0 ? baseColor.a : 1.0);
}
