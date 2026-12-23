#include "strict_common.slang"

[shader("compute")]
[numthreads(64, 1, 1)]
void waves(uint3 id : SV_DispatchThreadID)
{
    uint value = block.input[id.x];
    uint at = id.x * 7;
    block.output[at] = WaveReadLaneFirst(id.x);
    block.output[at + 1] = WaveGetLaneIndex();
    block.output[at + 2] = WaveGetLaneCount();
    block.output[at + 3] = WaveActiveSum(value);
    block.output[at + 4] = PICK(WavePrefixSum(value), WavePrefixSum(value) + value);
    block.output[at + 5] = WaveActiveMax(value);
    block.output[at + 6] = WaveActiveSum(value & 1);
}
