#include "strict_common.slang"

// only the threads that get inside should count
[shader("compute")]
[numthreads(64, 1, 1)]
void waveBranch(uint3 id : SV_DispatchThreadID)
{
    uint value = block.input[id.x];
    uint sum = 0;
    if ((id.x & 1) != 0) sum = WaveActiveSum(value) + PICK(0, 1);
    block.output[id.x * 2] = WaveReadLaneFirst(id.x);
    block.output[id.x * 2 + 1] = sum;
}
