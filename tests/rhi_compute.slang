struct Params
{
    uint add;
    uint count;
};

struct Push
{
    uint scale;
};

struct ComputeBlock
{
    ConstantBuffer<Params> params;
    StructuredBuffer<uint> input;
    RWStructuredBuffer<uint> output;
};

ParameterBlock<ComputeBlock> computeBlock;
[[vk::push_constant]] ConstantBuffer<Push> push;

[shader("compute")]
[numthreads(64, 1, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= computeBlock.params.count) return;
    computeBlock.output[id.x] += computeBlock.input[id.x] * push.scale + computeBlock.params.add;
}
