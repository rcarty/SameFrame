// works out what's at each pixel from its ID alone, so hidden triangles are never shaded
import mini_nanite_common;
import mini_nanite_geometry;
import spin;
import ui;

struct Params
{
    [Group("Show")] [Range(0, 1, 0)] uint showClusters;
    [Range(0, 1, 0)] uint showTriangles;
    [Range(0, 1, 0)] uint showLevels;
    [Range(0, 1, 0)] uint showCompute;
    [Group("Light")] [Range(-180, 180, 70)] float sunTurn;
    [Range(2, 90, 32)] float sunHeight;
    [Range(0, 10, 4.5)] float sunStrength;
    [Range(0, 0.1, 0.012)] float haze;
};

struct Shading
{
    ConstantBuffer<Params> params;
    Texture2D<float> depth;
    Texture2D<uint> ids;
    StructuredBuffer<uint> pixels;  // from the compute rasteriser, an ID and then its depth
};
ParameterBlock<Shading> shading;

struct ScreenOutput
{
    float4 position : SV_Position;
    float2 screen : SCREEN;
};

[shader("vertex")]
ScreenOutput screenVertex(uint id : SV_VertexID)
{
    ScreenOutput output;
    output.screen = float2(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0);
    output.position = float4(output.screen, 0, 1);
    return output;
}

float3 sunDirection()
{
    float turn = radians(shading.params.sunTurn);
    float height = radians(shading.params.sunHeight);
    return float3(sin(turn) * cos(height), sin(height), cos(turn) * cos(height));
}

float3 skyColor(float3 ray, float3 sun)
{
    float up = saturate(ray.y);
    float3 color = lerp(float3(0.60, 0.40, 0.30), float3(0.05, 0.13, 0.30), pow(up, 0.5));
    color = lerp(color, float3(0.05, 0.05, 0.07), saturate(-ray.y * 4));
    float facing = saturate(dot(ray, sun));
    return color + float3(1, 0.62, 0.32) * (pow(facing, 6) * 0.35 + pow(facing, 90) * 0.8);
}

float3 numberColor(uint number)
{
    uint h = (number + 1) * 0x9e3779b1u;
    h = (h ^ h >> 15) * 0x2c1b3c6du;
    h ^= h >> 12;
    return 0.12 + 0.8 * float3(h & 255, h >> 8 & 255, h >> 16 & 255) / 255;
}

float3 levelColor(uint level)
{
    float3 at = frac(float(level) / 7 + float3(0, 0.33, 0.67)) * kTau;
    return 0.5 + 0.42 * cos(at);
}

struct Material
{
    float3 color;
    float metal;
    float rough;
};

static const uint kMaterials = 6;
// marble, bronze, jade, terracotta, slate and gold
static const float4 kColors[kMaterials] = { float4(0.78, 0.74, 0.68, 0.35), float4(0.62, 0.36, 0.20, 0.34),
                                           float4(0.16, 0.42, 0.30, 0.28), float4(0.62, 0.26, 0.15, 0.65),
                                           float4(0.17, 0.19, 0.23, 0.45), float4(0.95, 0.66, 0.28, 0.28) };

Material materialOf(uint number)
{
    uint index = number % kMaterials;
    Material material;
    material.color = kColors[index].rgb;
    material.rough = kColors[index].w;
    material.metal = index == 1 || index == 5 ? 1.0 : 0.0;
    return material;
}

float3 light(Material material, float3 normal, float3 toEye, float open, float3 sun)
{
    float3 halfway = normalize(sun + toEye);
    float facing = saturate(dot(normal, sun));
    float toView = clamp(dot(normal, toEye), 0.001, 1);
    float a = material.rough * material.rough;
    float spread = saturate(dot(normal, halfway));
    float bottom = spread * spread * (a * a - 1) + 1;
    float gloss = a * a / (4 * max(bottom * bottom, 1e-6) * lerp(1.0, 2 * toView, 0.5) * max(facing + 0.2, 0.2));
    float3 mirror = lerp(float3(0.04, 0.04, 0.04), material.color, material.metal);
    float3 fresnel = mirror + (1 - mirror) * pow(1 - saturate(dot(halfway, toEye)), 5);
    float3 sunlight = float3(1, 0.86, 0.68) * shading.params.sunStrength;
    float3 matte = material.color * (1 - material.metal);
    float3 color = (matte * 0.32 + fresnel * min(gloss, 12)) * facing * sunlight * lerp(1, open, 0.6);
    float3 around = lerp(float3(0.10, 0.08, 0.08), float3(0.30, 0.38, 0.55), normal.y * 0.5 + 0.5);
    float3 edge = mirror + (max(1 - material.rough, mirror) - mirror) * pow(1 - toView, 5);
    float3 mirrored = skyColor(reflect(-toEye, normal), sun);
    return color + (matte * around + edge * mirrored * (1 - 0.5 * material.rough)) * open;
}

float3 toneMap(float3 color)
{
    // Narkowicz's fit of ACES, https://knarkowicz.wordpress.com/2016/01/06/aces-filmic-tone-mapping-curve/
    color *= 0.7;
    return saturate(color * (2.51 * color + 0.03) / (color * (2.43 * color + 0.59) + 0.14));
}

float4 finish(float3 color)
{
    color = toneMap(color);
    if (geometry.frame.screen.w != 0)
    {
        float3 high = 1.055 * pow(max(color, 1e-6), 1 / 2.4) - 0.055;
        color = select(color <= 0.0031308, color * 12.92, high);
    }
    return float4(color, 1);
}

float3 shadeTriangle(uint id, bool compute, float3 ray, float3 sun)
{
    uint triangle = id & 127;
    Visible visible = geometry.visible[id >> 7];
    Instance instance = geometry.instances[visible.instance];
    Cluster cluster = geometry.clusters[visible.cluster];
    uint3 corners = unpackCorners(geometry.triangles[cluster.firstTriangle + triangle]);
    uint3 a = loadVertex(cluster.firstVertex + corners.x);
    uint3 b = loadVertex(cluster.firstVertex + corners.y);
    uint3 c = loadVertex(cluster.firstVertex + corners.z);

    // where the ray through the pixel meets the triangle, https://doi.org/10.1080/10867651.1997.10487468
    Spin spin = spinOf(instance, geometry.frame.now.eye.w);
    float scale = instance.centerRadius.w;
    float3 from = geometry.frame.now.eye.xyz - instance.centerRadius.xyz - spin.apply(vertexPosition(a)) * scale;
    float3 ab = spin.apply(vertexPosition(b) - vertexPosition(a)) * scale;
    float3 ac = spin.apply(vertexPosition(c) - vertexPosition(a)) * scale;
    float3 normal = cross(ab, ac);
    float slope = -dot(ray, normal);
    float over = 1 / (abs(slope) < 1e-20 ? 1e-20 : slope);
    float3 aside = cross(from, ray);
    float v = saturate(dot(ac, aside) * over);
    float w = saturate(-dot(ab, aside) * over);
    float distance = max(dot(from, normal) * over, 0);
    float total = max(v + w, 1);
    v /= total;
    w /= total;
    float u = 1 - v - w;

    float3 smooth = spin.apply(vertexNormal(a) * u + vertexNormal(b) * v + vertexNormal(c) * w);
    float open = vertexLight(a) * u + vertexLight(b) * v + vertexLight(c) * w;
    Material material = materialOf(instance.material);
    material.color *= instance.shade;
    Params params = shading.params;
    bool paints = true;
    if (params.showTriangles != 0) material.color = numberColor(visible.cluster * 128 + triangle);
    else if (params.showClusters != 0) material.color = numberColor(visible.cluster);
    else if (params.showLevels != 0) material.color = levelColor(cluster.level);
    else if (params.showCompute != 0) material.color = compute ? float3(0.1, 0.55, 0.9) : float3(0.95, 0.35, 0.1);
    else paints = false;
    if (paints)
    {
        material.metal = 0;
        material.rough = 0.8;
    }
    float3 color = light(material, normalize(smooth), -ray, open, sun);
    float clear = exp(-distance * params.haze);
    return lerp(skyColor(normalize(float3(ray.x, max(ray.y, 0) + 0.02, ray.z)), sun), color, clear);
}

[shader("fragment")]
float4 shadeMain(ScreenOutput input) : SV_Target
{
    float3 ray = normalize(geometry.frame.forward.xyz + geometry.frame.right.xyz * input.screen.x +
                           geometry.frame.up.xyz * input.screen.y);
    float3 sun = sunDirection();
    uint2 at = uint2(input.position.xy);
    uint pixel = (at.y * geometry.frame.screen.x + at.x) * 2;
    float depth = shading.depth.Load(int3(int2(at), 0));
    uint id = shading.ids.Load(int3(int2(at), 0));
    float computeDepth = asfloat(shading.pixels[pixel + 1]);
    bool compute = computeDepth > depth;
    if (compute) id = shading.pixels[pixel];
    if (max(depth, computeDepth) <= 0) return finish(skyColor(ray, sun));
    return finish(shadeTriangle(id, compute, ray, sun));
}
