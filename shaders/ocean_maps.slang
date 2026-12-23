import ocean_common;
import ui;

struct Params
{
    [Group("Waves")] [Range(0, 1.5, 1)] float choppiness;
    [Range(0.5, 1.2, 0.95)] float foam;
};

struct Maps
{
    ConstantBuffer<Params> params;
    StructuredBuffer<float4> fields;
    StructuredBuffer<float> foam;
    [format("rgba16f")] WTexture2DArray<float4> position;  // how far the water moves, then foam
    [format("rgba16f")] WTexture2DArray<float4> slope;     // the height's, then how x and z stretch
    [format("rgba16f")] WTexture2DArray<float4> detail;    // shear, slope squared, foam
};
ParameterBlock<Maps> maps;

struct Push
{
    uint sinceFoam;  // frames since the last foam step
};
[[vk::push_constant]] ConstantBuffer<Push> push;

[shader("compute")]
[numthreads(8, 8, 1)]
void writeMaps(uint3 id : SV_DispatchThreadID)
{
    uint texel = texelIndex(id.xy);
    float4 moves = maps.fields[id.z * 2 * kTexels + texel];
    float4 squeezes = maps.fields[(id.z * 2 + 1) * kTexels + texel];
    float choppiness = maps.params.choppiness;
    float2 slope = moves.zw;

    float foam = 0;
    if (id.z < kFoamCascades)
    {
        float old = maps.foam[id.z * kTexels + texel];
        float fade = float(push.sinceFoam) / float(kFoamSteps * kFoamStepFrames);
        foam = max(old - fade, foamFrom(squeeze(squeezes.x, squeezes.y, squeezes.z, choppiness), maps.params.foam));
    }
    maps.position.Store(id, float4(moves.x * choppiness, squeezes.w, moves.y * choppiness, foam));
    maps.slope.Store(id, float4(slope, squeezes.xy * choppiness));
    maps.detail.Store(id, float4(squeezes.z * choppiness, dot(slope, slope), foam, 0));
}
