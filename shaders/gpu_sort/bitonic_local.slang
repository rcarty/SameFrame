#include "bitonic_common.slang"

groupshared uint tile[kTileSize];

// every step with a stride of 256 or less
[shader("compute")]
[numthreads(kThreads, 1, 1)]
void bitonicLocal(uint thread: SV_GroupIndex, uint3 group: SV_GroupID) {
    uint base = (group.x + group.y * params.constants.groupsPerRow) * kTileSize;
    // a 2D dispatch can run past the last tile
    if (base >= params.constants.count) {
        return;
    }
    tile[thread] = params.keys[base + thread];
    tile[thread + kThreads] = params.keys[base + thread + kThreads];
    GroupMemoryBarrierWithGroupSync();

    uint mergeSize = params.constants.mergeSize;
    uint first = mergeSize == 0 ? 2 : mergeSize;
    uint last = mergeSize == 0 ? kTileSize : mergeSize;
    for (uint size = first; size <= last; size *= 2) {
        for (uint stride = min(size / 2, kThreads); stride > 0; stride /= 2) {
            uint left = leftOfPair(thread, stride);
            uint right = left + stride;
            bool ascending = ((base + left) & size) == 0;
            uint a = tile[left];
            uint b = tile[right];
            if ((a > b) == ascending) {
                tile[left] = b;
                tile[right] = a;
            }
            GroupMemoryBarrierWithGroupSync();
        }
    }

    params.keys[base + thread] = tile[thread];
    params.keys[base + thread + kThreads] = tile[thread + kThreads];
}
