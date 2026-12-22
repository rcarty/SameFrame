#include "scan_common.slang"

struct ScanAddParams {
    ConstantBuffer<ScanConstants> constants;
    RWStructuredBuffer<uint> data;
    StructuredBuffer<uint> sums;
};
ParameterBlock<ScanAddParams> params;

[shader("compute")]
[numthreads(kBlockSize, 1, 1)]
void scanAdd(uint thread: SV_GroupIndex, uint3 group: SV_GroupID) {
    uint block = group.x + group.y * params.constants.groupsPerRow;
    uint index = block * kBlockSize + thread;
    if (index < params.constants.count) {
        params.data[index] += params.sums[block];
    }
}
