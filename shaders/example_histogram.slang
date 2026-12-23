import sameframe;
import ui;

static const uint kBins = 128;

struct Params
{
    [Range(0, 2, 1)] float exposure;
    [Range(0.05, 0.6, 0.3)] float height;
};

struct Example
{
    ConstantBuffer<Frame> frame;
    ConstantBuffer<Params> params;
    // [File("photo.jpg")] in front would show your own picture
    Texture2D<float4> picture;
    [Clamp] SamplerState smooth;
    [Count(128)] RWStructuredBuffer<Atomic<uint>> bins;
    [Count(1)] RWStructuredBuffer<uint> tallest;
};
ParameterBlock<Example> example;

float3 colorAt(float2 pixel)
{
    float2 at = pixel / example.frame.resolution;
    return saturate(example.picture.SampleLevel(example.smooth, at, 0).rgb * example.params.exposure);
}

// how many pixels have each brightness
[shader("compute")]
[numthreads(8, 8, 1)]
void countPixels(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= uint2(example.frame.resolution))) return;
    float light = dot(colorAt(id.xy + 0.5), float3(0.2126, 0.7152, 0.0722));
    example.bins[min(uint(light * kBins), kBins - 1)].add(1);
}

[shader("compute")]
[Run(1, 1, 1)]
[numthreads(1, 1, 1)]
void findTallest()
{
    uint tallest = 1;
    for (uint i = 0; i < kBins; ++i) tallest = max(tallest, example.bins[i].load());
    example.tallest[0] = tallest;
}

[shader("fragment")]
float4 fragmentMain(float4 position : SV_Position) : SV_Target
{
    float2 at = position.xy / example.frame.resolution;
    float3 color = colorAt(position.xy);
    uint bin = min(uint(at.x * kBins), kBins - 1);
    float bar = float(example.bins[bin].load()) / float(example.tallest[0]) * example.params.height;
    return float4(1.0 - at.y < bar ? lerp(color, float3(1), 0.8) : color * 0.8, 1);
}
