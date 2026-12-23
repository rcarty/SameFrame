import mpm_common;
import ui;

struct Params
{
    [Group("Drawing")] [Range(0, 1, 1)] int splats;  // 0 draws balls
    [Range(0.25, 2, 1)] float splatSize;
};

struct Projection
{
    ConstantBuffer<Params> params;
    ConstantBuffer<View> view;
    StructuredBuffer<StartParticle> start;
    StructuredBuffer<Particle> particles;
    RWStructuredBuffer<ScreenSplat> splats;
    RWStructuredBuffer<uint> keys;
    RWStructuredBuffer<uint> order;
};
ParameterBlock<Projection> projection;

struct Push
{
    uint particleCount;
};

[[vk::push_constant]] ConstantBuffer<Push> push;

// Gaussians stretch with the material (PhysGaussian, Xie et al. 2024)
float3x3 worldCovariance(uint index)
{
    float c[6] = projection.start[index].covariance;
    float3x3 rest = float3x3(c[0], c[1], c[2], c[1], c[3], c[4], c[2], c[4], c[5]);
    float3x3 f = loadMatrix(projection.particles[index].deformation);
    float scale = projection.params.splatSize / kCellsPerMetre;
    return mul(mul(f, rest), transpose(f)) * (scale * scale);
}

// flattens a Gaussian onto the screen (EWA splatting, Zwicker et al. 2001)
bool project(uint index, float3 position, out ScreenSplat splat)
{
    View view = projection.view;
    splat = {};
    float depth = -position.z;
    if (depth < 0.05) return false;
    float3x3 rotation = float3x3(view.right.xyz, view.up.xyz, view.back.xyz);
    float3x3 covariance = mul(mul(rotation, worldCovariance(index)), transpose(rotation));
    float2 slope = view.focal / depth;
    float3 across = float3(slope.x, 0, slope.x * position.x / depth);
    float3 upwards = float3(0, slope.y, slope.y * position.y / depth);
    // at least about half a pixel wide, so small ones don't flicker
    float xx = dot(across, mul(covariance, across)) + 0.3;
    float xy = dot(across, mul(covariance, upwards));
    float yy = dot(upwards, mul(covariance, upwards)) + 0.3;
    float area = xx * yy - xy * xy;
    if (area <= 1e-8) return false;
    float middle = 0.5 * (xx + yy);
    float radius = 3.0 * sqrt(middle + sqrt(max(0.1, middle * middle - area)));
    // too big to be right
    if (!(radius < 512.0)) return false;
    float2 center = view.size * 0.5 + slope * position.xy;
    if (any(center + radius < 0.0) || any(center - radius > view.size)) return false;
    splat.center = center;
    splat.radius = radius;
    splat.color = projection.start[index].splatColor;
    splat.conic = float4(yy, -xy, xx, 0) / area;
    return true;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void projectSplats(uint3 id : SV_DispatchThreadID)
{
    uint index = id.x;
    if (index >= push.particleCount) return;
    View view = projection.view;
    float3 world = worldFromGrid(projection.particles[index].positionMass.xyz) - view.eye.xyz;
    float3 position = float3(dot(view.right.xyz, world), dot(view.up.xyz, world),
                             dot(view.back.xyz, world));
    ScreenSplat splat;
    bool visible = project(index, position, splat);
    // sorting puts small keys first, so the furthest get the smallest
    float depth = saturate((-position.z - view.depthRange.x) / (view.depthRange.y - view.depthRange.x));
    projection.splats[index] = splat;
    projection.keys[index] = visible ? uint((1.0 - depth) * 65534.0) : 65535;
    projection.order[index] = index;
}
