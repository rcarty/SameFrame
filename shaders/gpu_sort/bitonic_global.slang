#include "bitonic_common.slang"

// one step with a stride over 256
[shader("compute")]
[numthreads(kThreads, 1, 1)]
void bitonicGlobal(uint thread: SV_GroupIndex, uint3 group: SV_GroupID) {
    uint pair = (group.x + group.y * params.constants.groupsPerRow) * kThreads + thread;
    if (pair >= params.constants.count / 2) {
        return;
    }
    uint left = leftOfPair(pair, params.constants.stride);
    uint right = left + params.constants.stride;
    bool ascending = (left & params.constants.mergeSize) == 0;
    uint a = params.keys[left];
    uint b = params.keys[right];
    if ((a > b) == ascending) {
        params.keys[left] = b;
        params.keys[right] = a;
    }
}
