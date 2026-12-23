// blurs the sky for rougher and rougher reflections, one cube face and mip at a time
struct Sky
{
    Texture2D picture;
    SamplerState pictureSampler;
};
ParameterBlock<Sky> sky;

struct Push
{
    uint face;
    float roughness;
    float pictureWidth;
};

[[vk::push_constant]] ConstantBuffer<Push> push;

static const float kPi = 3.14159265;
static const uint kSamples = 128;

struct VertexOutput
{
    float4 position : SV_Position;
    float2 corner : CORNER;
};

[shader("vertex")]
VertexOutput vertexMain(uint id : SV_VertexID)
{
    VertexOutput output;
    output.corner = float2(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0);
    output.position = float4(output.corner, 0, 1);
    return output;
}

float3 faceDirection(uint face, float2 c)
{
    switch (face)
    {
        case 0: return float3(1, c.y, -c.x);
        case 1: return float3(-1, c.y, c.x);
        case 2: return float3(c.x, 1, -c.y);
        case 3: return float3(c.x, -1, c.y);
        case 4: return float3(c.x, c.y, 1);
        default: return float3(-c.x, c.y, -1);
    }
}

float3 lookUp(float3 direction, float mip)
{
    float2 uv = float2(atan2(direction.x, -direction.z) / (2 * kPi) + 0.5, acos(clamp(direction.y, -1, 1)) / kPi);
    return sky.picture.SampleLevel(sky.pictureSampler, uv, mip).rgb;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target
{
    float3 n = normalize(faceDirection(push.face, input.corner));
    if (push.roughness == 0) return float4(lookUp(n, 0), 1);

    float3 up = abs(n.y) < 0.9 ? float3(0, 1, 0) : float3(1, 0, 0);
    float3 tangent = normalize(cross(up, n));
    float3 bitangent = cross(n, tangent);
    float a = push.roughness * push.roughness;
    float a2 = a * a;
    float texelAngle = 2 * kPi * kPi / (push.pictureWidth * push.pictureWidth * 0.5);
    float3 sum = 0;
    float total = 0;
    for (uint i = 0; i < kSamples; ++i)
    {
        // GGX directions around the normal, with the view along it too
        float2 random = float2((float(i) + 0.5) / float(kSamples), float(reversebits(i)) * 2.3283064365386963e-10);
        float cosine = sqrt((1 - random.x) / (1 + (a2 - 1) * random.x));
        float sine = sqrt(max(1 - cosine * cosine, 0));
        float angle = 2 * kPi * random.y;
        float3 h = tangent * (cos(angle) * sine) + bitangent * (sin(angle) * sine) + n * cosine;
        float3 l = 2 * cosine * h - n;
        float weight = dot(n, l);
        if (weight <= 0) continue;
        // a blurrier mip where samples are far apart, or the sun turns into dots
        float d = cosine * cosine * (a2 - 1) + 1;
        float density = a2 / (4 * kPi * d * d);
        float mip = max(0.5 * log2(1 / (float(kSamples) * density * texelAngle)) + 1, 0);
        sum += lookUp(l, mip) * weight;
        total += weight;
    }
    return float4(sum / total, 1);
}
