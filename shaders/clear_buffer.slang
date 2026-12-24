struct ClearBlock
{
    RWStructuredBuffer<uint4> buffer;
};
ParameterBlock<ClearBlock> clearBlock;

struct Push
{
    uint count;
};
[[vk::push_constant]] ConstantBuffer<Push> push;

[shader("compute")]
[numthreads(256, 1, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    if (id.x < push.count) clearBlock.buffer[id.x] = uint4(0);
}
