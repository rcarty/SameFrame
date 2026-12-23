import ocean_common;
import ui;

struct Params
{
    [Group("Wind")] [Range(1, 30, 16)] float windSpeed;     // metres a second
    [Range(-180, 180, 35)] float windTurn;  // where it blows to
    [Range(10, 1000, 250)] float fetch;     // kilometres of open sea behind it
    [Group("Swell")] [Range(0, 8, 1.6)] float swellHeight;   // metres
    [Range(40, 400, 190)] float swellLength;
    [Range(-180, 180, -25)] float swellTurn;
    [Group("Waves")] [Range(0, 1.5, 1)] float choppiness;
    [Range(0.5, 1.2, 0.95)] float foam;
};

// made on the CPU, so that every GPU starts with the same ones
struct Wave
{
    float2 random;  // normally distributed
    uint turns;     // how many times it goes round before the sea loops
    uint unused;
};

struct Ocean
{
    ConstantBuffer<Params> params;
    StructuredBuffer<Wave> waves;
    StructuredBuffer<float2> circle;             // cosine and sine of each step of a turn
    RWStructuredBuffer<float4> spectrum;         // each wave now, and the one going the other way
    RWStructuredBuffer<float4> fields;           // two complex numbers per texel, in batches
    RWStructuredBuffer<float> foam;
};
ParameterBlock<Ocean> ocean;

struct Push
{
    uint frame;
    uint batches;
    uint isFoam;    // the batches are foam steps, not everything about this frame
    uint isColumn;  // which way to transform
};
[[vk::push_constant]] ConstantBuffer<Push> push;

static const float kGravity = 9.81;
// surface tension over density, which speeds up ripples
static const float kTension = 7.4e-5;

// the wave number at a texel, where the second half are negative
float2 waveVector(uint2 at, uint cascade)
{
    int2 signed = select(at < kSize / 2, int2(at), int2(at) - int(kSize));
    return float2(signed) * (2 * kPi / kLengths[cascade]);
}

// some waves have exactly 6 across, which GPUs round either way
static const float kFewest = 5.999;

// every wave belongs to only one cascade, the first that has at least 6 of them across
bool belongs(float k, uint cascade)
{
    float low = cascade == 0 ? 0 : kFewest * 2 * kPi / kLengths[cascade];
    float high = cascade + 1 < kCascades ? kFewest * 2 * kPi / kLengths[cascade + 1]
                                         : 0.9 * kPi * kSize / kLengths[cascade];
    return k > low && k <= high;
}

float shape(float w, float peak, float gamma)
{
    float width = w <= peak ? 0.07 : 0.09;
    float x = (w - peak) / (width * peak);
    float ratio = peak / w;
    float ratio2 = ratio * ratio;
    return exp(-1.25 * ratio2 * ratio2) * pow(gamma, exp(-0.5 * x * x));
}

// JONSWAP, https://wikiwaves.org/Ocean-Wave_Spectra
float windSpectrum(float w, float peak)
{
    float speed = ocean.params.windSpeed;
    float alpha = 0.076 * pow(speed * speed / (ocean.params.fetch * 1000 * kGravity), 0.22);
    float w2 = w * w;
    return alpha * kGravity * kGravity / (w2 * w2 * w) * shape(w, peak, 3.3);
}

// the same shape, scaled for the height of its waves
float swellSpectrum(float w, float peak)
{
    const float gamma = 6;
    float height = ocean.params.swellHeight;
    float ratio = peak / w;
    float ratio2 = ratio * ratio;
    return (1 - 0.287 * log(gamma)) * 5.0 / 16.0 * height * height * ratio2 * ratio2 / w * shape(w, peak, gamma);
}

// Donelan and Banner, as in https://dl.acm.org/doi/10.1145/2791261.2791267
float spread(float ratio, float angle)
{
    float beta = 0;
    if (ratio < 0.95) beta = 2.61 * pow(max(ratio, 0.56), 1.3);
    else if (ratio < 1.6) beta = 2.28 * pow(ratio, -1.3);
    else beta = pow(10, -0.4 + 0.8393 * exp(-0.567 * log(ratio * ratio)));
    float sech = 1 / cosh(beta * angle);
    return beta / (2 * tanh(beta * kPi)) * sech * sech;
}

float angleBetween(float2 direction, float turn)
{
    float2 towards = float2(sin(radians(turn)), cos(radians(turn)));
    return acos(clamp(dot(direction, towards), -1, 1));
}

// the average size of h0 for a wave
float amplitude(float2 k, float step)
{
    float size = length(k);
    float2 direction = k / size;
    float tension = kTension * size * size;
    float w = sqrt(size * (kGravity + tension));
    float speed = (kGravity + 3 * tension) / (2 * w);  // how w changes with k
    float windPeak = 22 * pow(kGravity * kGravity / (ocean.params.windSpeed * ocean.params.fetch * 1000), 1.0 / 3.0);
    float swellPeak = sqrt(kGravity * 2 * kPi / ocean.params.swellLength);
    float energy = windSpectrum(w, windPeak) * spread(w / windPeak, angleBetween(direction, ocean.params.windTurn));
    float swellSech = 1 / cosh(7 * angleBetween(direction, ocean.params.swellTurn));
    energy += swellSpectrum(w, swellPeak) * 3.5 * swellSech * swellSech;
    energy *= speed / size * step * step;
    return 0.5 * sqrt(max(energy, 0));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void makeSpectrum(uint3 id : SV_DispatchThreadID)
{
    uint start = id.z * kTexels;
    uint index = start + texelIndex(id.xy);
    float2 k = waveVector(id.xy, id.z);
    float4 result = 0;
    if (belongs(length(k), id.z))
    {
        float step = 2 * kPi / kLengths[id.z];
        uint opposite = start + texelIndex((kSize - id.xy) % kSize);
        float2 there = ocean.waves[index].random * amplitude(k, step);
        float2 back = ocean.waves[opposite].random * amplitude(-k, step);
        result = float4(there, back.x, -back.y);
    }
    ocean.spectrum[index] = result;
}

float2 timesI(float2 a)
{
    return float2(-a.y, a.x);
}

// moves every wave to this frame, then packs two real fields into each complex number
[shader("compute")]
[numthreads(8, 8, 1)]
void moveWaves(uint3 id : SV_DispatchThreadID)
{
    uint cascade = push.isFoam != 0 ? id.z % kFoamCascades : id.z / 2;
    uint frame = push.isFoam != 0 ? push.frame + id.z / kFoamCascades * kFoamStepFrames : push.frame;
    bool isSqueeze = push.isFoam != 0 || id.z % 2 == 1;
    uint texel = texelIndex(id.xy);
    uint index = cascade * kTexels + texel;

    // whole numbers wrap exactly, so waves stay sharp however long it runs
    float2 turn = ocean.circle[(ocean.waves[index].turns * (frame % kTurn)) % kTurn];
    float4 start = ocean.spectrum[index];
    float2 height = complexMultiply(start.xy, float2(turn.x, -turn.y)) + complexMultiply(start.zw, turn);

    float2 k = waveVector(id.xy, cascade);
    float size = length(k);
    float2 direction = size > 0 ? k / size : 0;
    float2 sideways = timesI(height);
    float4 result;
    if (isSqueeze)
    {
        float2 xx = height * (-k.x * direction.x);
        float2 zz = height * (-k.y * direction.y);
        float2 xz = height * (-k.x * direction.y);
        result = float4(xx + timesI(zz), xz + timesI(height));
    }
    else
    {
        result = float4(sideways * direction.x + timesI(sideways * direction.y),
                        sideways * k.x + timesI(sideways * k.y));
    }
    ocean.fields[id.z * kTexels + texel] = result;
}

groupshared float4 values[kSize];

static const uint kQuarter = kSize / 4;

float4 rotate(float4 value, uint step)
{
    float2 turn = ocean.circle[step];
    return float4(complexMultiply(value.xy, turn), complexMultiply(value.zw, turn));
}

float4 timesI(float4 a)
{
    return float4(-a.y, a.x, -a.w, a.z);
}

// a radix 4 Stockham FFT, one line to a group
[shader("compute")]
[numthreads(kQuarter, 1, 1)]
void transform(uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
    uint start = group.y * kTexels + group.x * (push.isColumn != 0 ? 1 : kSize);
    uint stride = push.isColumn != 0 ? kSize : 1;
    float4 v[4];
    for (uint i = 0; i < 4; ++i) v[i] = ocean.fields[start + (thread + i * kQuarter) * stride];
    for (uint done = 1;; done *= 4)
    {
        uint part = thread % done;
        uint step = part * (kTurn / 4 / done);
        for (uint i = 1; i < 4; ++i) v[i] = rotate(v[i], step * i);
        float4 a = v[0] + v[2];
        float4 b = v[0] - v[2];
        float4 c = v[1] + v[3];
        float4 d = timesI(v[1] - v[3]);
        v[0] = a + c;
        v[1] = b + d;
        v[2] = a - c;
        v[3] = b - d;
        uint to = (thread - part) * 4 + part;
        if (done == kQuarter)
        {
            for (uint i = 0; i < 4; ++i) ocean.fields[start + (to + i * done) * stride] = v[i];
            break;
        }
        GroupMemoryBarrierWithGroupSync();
        for (uint i = 0; i < 4; ++i) values[to + i * done] = v[i];
        GroupMemoryBarrierWithGroupSync();
        for (uint i = 0; i < 4; ++i) v[i] = values[thread + i * kQuarter];
    }
}

// fades the old foam in even steps, so it only depends on the last few seconds
[shader("compute")]
[numthreads(8, 8, 1)]
void addFoam(uint3 id : SV_DispatchThreadID)
{
    uint texel = texelIndex(id.xy);
    uint index = id.z * kTexels + texel;
    float foam = ocean.foam[index];
    for (uint i = id.z; i < push.batches; i += kFoamCascades)
    {
        float4 field = ocean.fields[i * kTexels + texel];
        float fresh = foamFrom(squeeze(field.x, field.y, field.z, ocean.params.choppiness), ocean.params.foam);
        foam = max(foam - 1.0 / kFoamSteps, fresh);
    }
    ocean.foam[index] = foam;
}

[shader("compute")]
[numthreads(8, 8, 1)]
void clearFoam(uint3 id : SV_DispatchThreadID)
{
    ocean.foam[id.z * kTexels + texelIndex(id.xy)] = 0;
}
