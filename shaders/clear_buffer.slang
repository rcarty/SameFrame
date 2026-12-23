struct ClearBlock
{
    RWStructuredBuffer<uint4> buffer;
};
ParameterBlock<ClearBlock> clearBlock;

[shader("compute")]
[numthreads(256, 1, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    uint count;
    uint stride;
    clearBlock.buffer.GetDimensions(count, stride);
    if (id.x < count) clearBlock.buffer[id.x] = uint4(0);
}
