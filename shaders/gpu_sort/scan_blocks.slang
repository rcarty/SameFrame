#include "scan_common.slang"

struct ScanBlocksParams {
    ConstantBuffer<ScanConstants> constants;
    RWStructuredBuffer<uint> data;
    RWStructuredBuffer<uint> sums;
};
ParameterBlock<ScanBlocksParams> params;

groupshared uint running[kBlockSize];

[shader("compute")]
[numthreads(kBlockSize, 1, 1)]
void scanBlocks(uint thread: SV_GroupIndex, uint3 group: SV_GroupID) {
    // D3D12 has no built-in group count, so it's passed in
    uint block = group.x + group.y * params.constants.groupsPerRow;
    uint index = block * kBlockSize + thread;
    bool valid = index < params.constants.count;
    uint value = valid ? params.data[index] : 0;

    running[thread] = value;
    GroupMemoryBarrierWithGroupSync();
    for (uint offset = 1; offset < kBlockSize; offset *= 2) {
        uint add = 0;
        if (thread >= offset) {
            add = running[thread - offset];
        }
        GroupMemoryBarrierWithGroupSync();
        running[thread] += add;
        GroupMemoryBarrierWithGroupSync();
    }

    if (valid) {
        params.data[index] = running[thread] - value;
    }
    // a 2D dispatch can run past the last block
    if (thread == kBlockSize - 1 && block * kBlockSize < params.constants.count) {
        params.sums[block] = running[thread];
    }
}
