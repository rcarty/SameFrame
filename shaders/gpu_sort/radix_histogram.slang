#include "radix_common.slang"

struct HistogramParams {
    ConstantBuffer<RadixConstants> constants;
    StructuredBuffer<uint> keys;
    RWStructuredBuffer<uint> histogram;
};
ParameterBlock<HistogramParams> params;

groupshared Atomic<uint> counts[kDigits];

[shader("compute")]
[numthreads(kThreads, 1, 1)]
void radixHistogram(uint thread: SV_GroupIndex, uint3 group: SV_GroupID) {
    // only WGSL zeroes groupshared memory
    if (thread < kDigits) {
        counts[thread].store(0);
    }
    GroupMemoryBarrierWithGroupSync();

    for (uint round = 0; round < kRounds; round++) {
        uint index = group.x * kTileSize + round * kThreads + thread;
        if (index < params.constants.count) {
            counts[digitOf(params.keys[index], params.constants.shift)].add(1);
        }
    }
    GroupMemoryBarrierWithGroupSync();

    // grouped by digit, so one prefix sum gives every output offset
    if (thread < kDigits) {
        params.histogram[thread * params.constants.tileCount + group.x] = counts[thread].load();
    }
}
