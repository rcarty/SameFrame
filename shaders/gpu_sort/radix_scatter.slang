#include "radix_common.slang"

struct ScatterParams {
    ConstantBuffer<RadixConstants> constants;
    StructuredBuffer<uint> keysIn;
    RWStructuredBuffer<uint> keysOut;
    StructuredBuffer<uint> offsets;
#ifdef KEY_VALUE
    StructuredBuffer<uint> valuesIn;
    RWStructuredBuffer<uint> valuesOut;
#endif
};
ParameterBlock<ScatterParams> params;

// one 16-bit counter per digit, two to a lane
groupshared uint4 countsLow[kThreads];
groupshared uint4 countsHigh[kThreads];
groupshared uint nextOffset[kDigits];

uint counterShift(uint digit) {
    return 16 * (digit & 1);
}

uint readCounter(uint thread, uint digit) {
    uint lane = digit >> 1;
    uint pair = lane < 4 ? countsLow[thread][lane] : countsHigh[thread][lane - 4];
    return (pair >> counterShift(digit)) & 0xffff;
}

[shader("compute")]
[numthreads(kThreads, 1, 1)]
void radixScatter(uint thread: SV_GroupIndex, uint3 group: SV_GroupID) {
    if (thread < kDigits) {
        nextOffset[thread] = params.offsets[thread * params.constants.tileCount + group.x];
    }
    GroupMemoryBarrierWithGroupSync();

    for (uint round = 0; round < kRounds; round++) {
        uint index = group.x * kTileSize + round * kThreads + thread;
        bool valid = index < params.constants.count;
        uint key = 0;
        uint digit = 0;
        uint4 low = uint4(0);
        uint4 high = uint4(0);
        if (valid) {
            key = params.keysIn[index];
            digit = digitOf(key, params.constants.shift);
            uint lane = digit >> 1;
            uint one = 1u << counterShift(digit);
            if (lane < 4) {
                low[lane] = one;
            } else {
                high[lane - 4] = one;
            }
        }
        countsLow[thread] = low;
        countsHigh[thread] = high;
        GroupMemoryBarrierWithGroupSync();

        for (uint offset = 1; offset < kThreads; offset *= 2) {
            uint4 addLow = uint4(0);
            uint4 addHigh = uint4(0);
            if (thread >= offset) {
                addLow = countsLow[thread - offset];
                addHigh = countsHigh[thread - offset];
            }
            GroupMemoryBarrierWithGroupSync();
            countsLow[thread] += addLow;
            countsHigh[thread] += addHigh;
            GroupMemoryBarrierWithGroupSync();
        }

        if (valid) {
            uint target = nextOffset[digit] + readCounter(thread, digit) - 1;
            params.keysOut[target] = key;
#ifdef KEY_VALUE
            params.valuesOut[target] = params.valuesIn[index];
#endif
        }
        GroupMemoryBarrierWithGroupSync();
        if (thread < kDigits) {
            nextOffset[thread] += readCounter(kThreads - 1, thread);
        }
        GroupMemoryBarrierWithGroupSync();
    }
}
