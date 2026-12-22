import mpm_common;
import mpm_svd;
import ui;

static const float kTimeStep = 0.05;
static const float kMaxSpeed = 3.0;
// grid sums are fixed point, and counting uses a coarser scale so that crowded cells still fit
static const float kFixedPoint = 1e6;
static const float kCountFixedPoint = 1024.0;

// 0 is jelly
static const int kSand = 1;
static const int kSnow = 2;
static const int kLiquid = 3;

struct Params
{
    [Range(0, 3, 0)] int material;
    [Range(0, 0.3, 0.1)] float gravity;
    [Range(0.25, 1.5, 1)] float stiffness;
};

struct Simulation
{
    ConstantBuffer<Params> params;
    StructuredBuffer<StartParticle> start;
    RWStructuredBuffer<Particle> particles;
    RWStructuredBuffer<Atomic<int>> cells;  // momentum then mass, four per cell
    RWStructuredBuffer<float4> velocities;
};
ParameterBlock<Simulation> sim;

struct Push
{
    uint particleCount;
};

[[vk::push_constant]] ConstantBuffer<Push> push;

struct Material
{
    float mu;
    float lambda;
    float friction;
};

Material materialFor(int kind)
{
    static const float young[] = { 220, 400, 250, 0 };
    static const float poisson[] = { 0.3, 0.3, 0.2, 0 };
    static const float friction[] = { 0.3, 0.6, 0.4, 0.05 };
    float e = young[kind] * sim.params.stiffness;
    float nu = poisson[kind];
    Material material;
    material.mu = e / (2.0 * (1.0 + nu));
    material.lambda = kind == kLiquid ? 60.0 * sim.params.stiffness
                                      : e * nu / ((1.0 + nu) * (1.0 - 2.0 * nu));
    material.friction = friction[kind];
    return material;
}

uint cellIndex(int3 cell)
{
    return uint(cell.x + cell.y * kGridSize + cell.z * kGridSize * kGridSize);
}

// the 27 cells around a particle, with quadratic B-spline weights
struct Stencil
{
    int3 base;
    float3 position;
    float3 weights[3];

    __init(float3 at)
    {
        position = at;
        base = int3(floor(at));
        float3 d = at - (float3(base) + 0.5);
        weights[0] = 0.5 * (0.5 - d) * (0.5 - d);
        weights[1] = 0.75 - d * d;
        weights[2] = 0.5 * (0.5 + d) * (0.5 + d);
    }

    int3 offset(int i) { return int3(i / 9, i / 3 % 3, i % 3); }
    int3 cell(int i) { return base + offset(i) - 1; }
    float3 toCell(int i) { return float3(cell(i)) - position + 0.5; }

    float weight(int i)
    {
        int3 o = offset(i);
        return weights[o.x].x * weights[o.y].y * weights[o.z].z;
    }
};

float3x3 loadMatrix(float4 rows[3])
{
    return float3x3(rows[0].xyz, rows[1].xyz, rows[2].xyz);
}

void storeMatrix(out float4 rows[3], float3x3 m)
{
    rows[0] = float4(m[0], 0);
    rows[1] = float4(m[1], 0);
    rows[2] = float4(m[2], 0);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void clearCells(uint3 id : SV_DispatchThreadID)
{
    for (uint i = 0; i < 4; ++i) sim.cells[id.x * 4 + i].store(0);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void resetParticles(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= push.particleCount) return;
    StartParticle start = sim.start[id.x];
    Particle particle;
    particle.positionMass = float4(start.x, start.y, start.z, 1);
    particle.velocityVolume = float4(0);
    storeMatrix(particle.affine, float3x3(0));
    storeMatrix(particle.deformation, kIdentity);
    storeMatrix(particle.stress, float3x3(0));
    particle.plasticVolume = float4(1, 0, 0, 0);
    sim.particles[id.x] = particle;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void countParticles(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= push.particleCount) return;
    Stencil stencil = Stencil(sim.particles[id.x].positionMass.xyz);
    for (int i = 0; i < 27; ++i)
    {
        sim.cells[cellIndex(stencil.cell(i)) * 4 + 3].add(int(stencil.weight(i) * kCountFixedPoint));
    }
}

// gives every particle the same density, however crowded it is
[shader("compute")]
[numthreads(64, 1, 1)]
void findVolumes(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= push.particleCount) return;
    Stencil stencil = Stencil(sim.particles[id.x].positionMass.xyz);
    float perCell = 0.0;
    for (int i = 0; i < 27; ++i)
    {
        int count = sim.cells[cellIndex(stencil.cell(i)) * 4 + 3].load();
        perCell += float(count) / kCountFixedPoint * stencil.weight(i);
    }
    // a lone particle with a huge volume would blow up
    float volume = 1.0 / max(perCell, 3.0);
    sim.particles[id.x].velocityVolume.w = volume;
    sim.particles[id.x].positionMass.w = volume * 8.0;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void scatter(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= push.particleCount) return;
    Particle particle = sim.particles[id.x];
    float mass = particle.positionMass.w;
    float volume = particle.velocityVolume.w;
    Stencil stencil = Stencil(particle.positionMass.xyz);
    float3x3 affine = loadMatrix(particle.stress) * (-kTimeStep * volume * 4.0) +
                      loadMatrix(particle.affine) * mass;
    for (int i = 0; i < 27; ++i)
    {
        float weight = stencil.weight(i);
        float3 momentum =
            weight * (mass * particle.velocityVolume.xyz + mul(affine, stencil.toCell(i)));
        uint index = cellIndex(stencil.cell(i)) * 4;
        sim.cells[index].add(int(momentum.x * kFixedPoint));
        sim.cells[index + 1].add(int(momentum.y * kFixedPoint));
        sim.cells[index + 2].add(int(momentum.z * kFixedPoint));
        sim.cells[index + 3].add(int(weight * mass * kFixedPoint));
    }
}

// also clears the cells for the next step
[shader("compute")]
[numthreads(64, 1, 1)]
void updateGrid(uint3 id : SV_DispatchThreadID)
{
    uint index = id.x * 4;
    float3 momentum;
    momentum.x = float(sim.cells[index].exchange(0));
    momentum.y = float(sim.cells[index + 1].exchange(0));
    momentum.z = float(sim.cells[index + 2].exchange(0));
    float mass = float(sim.cells[index + 3].exchange(0)) / kFixedPoint;
    float3 v = float3(0);
    if (mass > 1e-4)
    {
        v = momentum / kFixedPoint / mass;
        v.y -= sim.params.gravity * kTimeStep;
        int i = int(id.x);
        int3 cell = int3(i % kGridSize, i / kGridSize % kGridSize, i / (kGridSize * kGridSize));
        if (float(cell.y) < kFloorHeight && v.y < 0.0)
        {
            float slide = length(v.xz);
            float grip = materialFor(sim.params.material).friction * -v.y;
            v.xz *= slide > 1e-6 ? max(0.0, 1.0 - grip / max(slide, 1e-6)) : 1.0;
            v.y = 0.0;
        }
        const int top = kGridSize - 4;
        if (cell.y > top) v.y = min(v.y, 0.0);
        if (cell.x < 3) v.x = max(v.x, 0.0);
        if (cell.x > top) v.x = min(v.x, 0.0);
        if (cell.z < 3) v.z = max(v.z, 0.0);
        if (cell.z > top) v.z = min(v.z, 0.0);
    }
    sim.velocities[id.x] = float4(v, mass);
}

// Drucker-Prager, on log stretches (Klar et al. 2016)
float3 sandStretch(float3 stretch, Material material)
{
    const float alpha = 0.386;
    float3 e = log(max(stretch, 1e-3));
    float trace = e.x + e.y + e.z;
    if (trace >= 0.0) return float3(0);
    float3 shear = e - trace / 3.0;
    float size = length(shear);
    float excess = size + (3.0 * material.lambda + 2.0 * material.mu) / (2.0 * material.mu) *
                              trace * alpha;
    return excess > 0.0 && size > 1e-8 ? e - excess * shear / size : e;
}

// updates the deformation and returns the stress it causes
float3x3 applyMaterial(int kind, float3x3 affine, inout float3x3 f, inout float plasticVolume)
{
    Material material = materialFor(kind);
    if (kind == kLiquid)
    {
        const float viscosity = 5.0;
        float j = clamp(determinant(f), 0.6, 1.4);
        f = kIdentity * pow(j, 1.0 / 3.0);
        return kIdentity * (material.lambda * j * (j - 1.0)) +
               (affine + transpose(affine)) * viscosity;
    }

    Svd d = svd(f);
    if (kind == kSand)
    {
        float3 e = sandStretch(d.s, material);
        f = mul(mul(d.u, diagonal(exp(e))), d.vt);
        float3 pressure = 2.0 * material.mu * e + material.lambda * (e.x + e.y + e.z);
        return mul(mul(d.u, diagonal(pressure)), transpose(d.u));
    }
    if (kind == kSnow)
    {
        // clamp the stretch, and harden when squashed (Stomakhin et al. 2013)
        float3 s = clamp(d.s, 1.0 - 0.025, 1.0 + 0.0075);
        float lost = d.s.x * d.s.y * d.s.z / (s.x * s.y * s.z);
        plasticVolume = clamp(plasticVolume * lost, 0.5, 10.0);
        d.s = s;
        float hardening = clamp(exp(10.0 * (1.0 - plasticVolume)), 0.1, 5.0);
        material.mu *= hardening;
        material.lambda *= hardening;
    }
    else
    {
        // one bad step can't run away
        d.s = clamp(d.s, 0.3, 3.0);
    }
    // fixed corotated
    f = mul(mul(d.u, diagonal(d.s)), d.vt);
    float3x3 rotation = mul(d.u, d.vt);
    float j = d.s.x * d.s.y * d.s.z;
    return mul(f - rotation, transpose(f)) * (2.0 * material.mu) +
           kIdentity * (material.lambda * j * (j - 1.0));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void gather(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= push.particleCount) return;
    Particle particle = sim.particles[id.x];
    float3 position = particle.positionMass.xyz;
    Stencil stencil = Stencil(position);
    float3 velocity = float3(0);
    float3x3 affine = float3x3(0);
    for (int i = 0; i < 27; ++i)
    {
        float3 v = sim.velocities[cellIndex(stencil.cell(i))].xyz * stencil.weight(i);
        float3 toCell = stencil.toCell(i);
        velocity += v;
        affine += float3x3(v.x * toCell, v.y * toCell, v.z * toCell);
    }
    affine = affine * 4.0;
    float speed = length(velocity);
    if (speed > kMaxSpeed) velocity *= kMaxSpeed / speed;
    position = clamp(position + velocity * kTimeStep, 1.0, float(kGridSize) - 2.0);

    float3x3 f = mul(kIdentity + affine * kTimeStep, loadMatrix(particle.deformation));
    float plasticVolume = particle.plasticVolume.x;
    float3x3 stress = applyMaterial(sim.params.material, affine, f, plasticVolume);

    particle.positionMass.xyz = position;
    particle.velocityVolume.xyz = velocity;
    storeMatrix(particle.affine, affine);
    storeMatrix(particle.deformation, f);
    storeMatrix(particle.stress, stress);
    particle.plasticVolume.x = plasticVolume;
    sim.particles[id.x] = particle;
}
