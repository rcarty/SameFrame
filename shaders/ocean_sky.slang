// light scattered once by the air, https://ebruneton.github.io/precomputed_atmospheric_scattering
import ocean_sky_common;
import ui;

struct Params
{
    [Group("Sun")] [Range(1, 80, 5.5)] float sunHeight;  // degrees
    [Group("Sky")] [Range(0, 6, 1)] float haze;
};

struct Sky
{
    ConstantBuffer<Params> params;
    [format("rgba16f")] WTexture2D<float4> picture;
    RWStructuredBuffer<SkyLight> light;
};
ParameterBlock<Sky> sky;

// distances are in kilometres
static const float kPi = 3.14159265;
static const float kGround = 6360;
static const float kTop = 6460;
static const float3 kRayleigh = float3(5.802, 13.558, 33.1) * 1e-3;
static const float kMie = 3.996e-3;
static const float3 kOzone = float3(0.65, 1.881, 0.085) * 1e-3;
static const float kSun = 20;  // how bright it is above the air

// how much air, haze and ozone there is at a height
float3 density(float height)
{
    return float3(exp(-height / 8), exp(-height / 1.2) * sky.params.haze, max(1 - abs(height - 25) / 15, 0));
}

float3 extinction(float3 amount)
{
    return kRayleigh * amount.x + kMie * 1.11 * amount.y + kOzone * amount.z;
}

float distanceToTop(float radius, float cosine)
{
    return -radius * cosine + sqrt(max(radius * radius * (cosine * cosine - 1) + kTop * kTop, 0));
}

float3 lightThrough(float radius, float cosine)
{
    const uint steps = 12;
    float reach = distanceToTop(radius, cosine);
    float3 amount = 0;
    for (uint i = 0; i < steps; ++i)
    {
        // closer together near the ground, where the air is thick
        float a = float(i) / float(steps);
        float b = float(i + 1) / float(steps);
        float t = 0.5 * (a * a + b * b) * reach;
        float height = max(sqrt(radius * radius + t * t + 2 * radius * t * cosine) - kGround, 0);
        amount += density(height) * ((b * b - a * a) * reach);
    }
    // the ground hides the sun gradually, as it isn't a point
    float horizon = -sqrt(max(1 - kGround * kGround / (radius * radius), 0));
    return exp(-extinction(amount)) * smoothstep(-0.01, 0.01, cosine - horizon);
}

float3 scatter(float3 direction, float3 sun, uint steps)
{
    float radius = kGround + 0.05;
    float reach = distanceToTop(radius, direction.y);
    float cosine = dot(direction, sun);
    float rayleigh = 3 / (16 * kPi) * (1 + cosine * cosine);
    const float g = 0.78;
    float mie = 3 / (8 * kPi) * (1 - g * g) * (1 + cosine * cosine) /
                ((2 + g * g) * pow(1 + g * g - 2 * g * cosine, 1.5));
    float3 through = 1;
    float3 result = 0;
    for (uint i = 0; i < steps; ++i)
    {
        float a = float(i) / float(steps);
        float b = float(i + 1) / float(steps);
        float t = 0.5 * (a * a + b * b) * reach;
        float size = (b * b - a * a) * reach;
        float3 position = float3(0, radius, 0) + direction * t;
        float r = length(position);
        float3 amount = density(max(r - kGround, 0));
        float3 lost = extinction(amount);
        float3 kept = exp(-lost * size);
        float3 lit = lightThrough(r, dot(position, sun) / r);
        float3 air = kRayleigh * amount.x;
        float haze = kMie * amount.y;
        // a guess at light that has bounced more than once, which comes from everywhere
        float3 bounced = (air + haze) * (lit * 0.6 + 0.4 * dot(lit, 1.0 / 3)) * 0.05;
        float3 source = lit * (air * rayleigh + haze * mie) + bounced;
        result += through * source * (1 - kept) / max(lost, 1e-7);
        through *= kept;
    }
    return result * kSun;
}

float3 sunDirection()
{
    float height = radians(sky.params.sunHeight);
    return float3(0, sin(height), cos(height));
}

[shader("compute")]
[numthreads(8, 8, 1)]
void drawSky(uint3 id : SV_DispatchThreadID)
{
    float2 uv = (float2(id.xy) + 0.5) / float2(kSkyWidth, kSkyHeight);
    float turn = uv.x * kPi;
    float up = uv.y * uv.y * kPi * 0.5;
    float3 direction = float3(sin(turn) * cos(up), sin(up), cos(turn) * cos(up));
    sky.picture.Store(id.xy, float4(scatter(direction, sunDirection(), 32), 1));
}

[shader("compute")]
[numthreads(1, 1, 1)]
void measureLight()
{
    const uint2 samples = uint2(16, 8);
    float3 sun = sunDirection();
    float3 sum = 0;
    for (uint y = 0; y < samples.y; ++y)
    {
        for (uint x = 0; x < samples.x; ++x)
        {
            float2 random = (float2(x, y) + 0.5) / float2(samples);
            float out = sqrt(random.y);
            float turn = random.x * kPi;
            sum += scatter(float3(sin(turn) * out, sqrt(1 - random.y), cos(turn) * out), sun, 12);
        }
    }
    SkyLight light;
    light.sun = float4(lightThrough(kGround + 0.05, sun.y) * kSun, 0);
    light.sky = float4(sum * kPi / float(samples.x * samples.y), 0);
    sky.light[0] = light;
}
