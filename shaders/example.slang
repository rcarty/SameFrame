import sameframe;
import ui;

struct Params
{
    [Range(0, 1, 0.35)] float blend;
    [Range(0, 3, 1)] float speed;
    [Range(16, 128, 64)] uint steps;
    [Color(0.95, 0.5, 0.25)] float3 tint;
};

struct Example
{
    ConstantBuffer<Frame> frame;
    ConstantBuffer<Params> params;
};
ParameterBlock<Example> example;

float smoothMin(float a, float b, float k)
{
    float h = max(k - abs(a - b), 0.0) / max(k, 0.0001);
    return min(a, b) - h * h * k * 0.25;
}

// two balls circling each other over a floor
float distanceTo(float3 at, float time, float blend)
{
    float3 swing = float3(cos(time), 0.3 * sin(time * 2.0), sin(time));
    float balls = smoothMin(length(at - swing) - 0.9, length(at + swing) - 0.7, blend * 2.0);
    return min(balls, at.y + 1.5);
}

[shader("fragment")]
float4 fragmentMain(float4 position : SV_Position) : SV_Target
{
    Frame frame = example.frame;
    Params params = example.params;
    float time = frame.time * params.speed;
    float3 origin = frame.cameraPosition.xyz;
    float3 ray = cameraRay(frame, position.xy);

    float travelled = 0;
    float gap = 1;
    for (uint i = 0; i < params.steps && gap > 0.001 && travelled < 60.0; ++i)
    {
        gap = distanceTo(origin + ray * travelled, time, params.blend);
        travelled += gap;
    }
    float3 sky = lerp(float3(0.1, 0.12, 0.18), float3(0.35, 0.5, 0.7), saturate(ray.y * 0.5 + 0.5));
    if (gap > 0.05) return float4(sky, 1);

    float3 at = origin + ray * travelled;
    float2 e = float2(0.002, 0);
    float here = distanceTo(at, time, params.blend);
    float3 slope = float3(distanceTo(at + e.xyy, time, params.blend), distanceTo(at + e.yxy, time, params.blend),
                          distanceTo(at + e.yyx, time, params.blend)) - here;
    float light = 0.2 + 0.8 * saturate(dot(normalize(slope), normalize(float3(0.5, 0.8, 0.4))));
    float3 color = at.y > -1.49 ? params.tint : float3(0.4);
    return float4(lerp(color * light, sky, saturate(travelled / 60.0)), 1);
}
