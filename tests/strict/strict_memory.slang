#include "strict_common.slang"

groupshared uint shared[64];
groupshared uint ready[64];

[shader("compute")]
[numthreads(64, 1, 1)]
void atomics(uint3 id : SV_DispatchThreadID)
{
    uint value = block.input[id.x];
    block.counters[0].add(PICK(value, value | 1));
    block.counters[1].min(value);
    block.counters[2].max(value);
    block.counters[3].xor(value);
    block.counters[4].or(value & 0x0f0ff0f0);
    block.counters[5].and(value | 0xf0f00f0f);
    block.counters[6 + (id.x & 7)].sub(id.x);
    block.output[id.x] = block.counters[14].add(1);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void compareExchange(uint3 id : SV_DispatchThreadID)
{
    uint seen = block.counters[0].load();
    for (uint tries = 0; tries < 100000; ++tries)
    {
        uint found = block.counters[0].compareExchange(seen, PICK(seen + id.x + 1, id.x + 1));
        if (found == seen) break;
        seen = found;
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void atomicOrder(uint3 id : SV_DispatchThreadID)
{
    uint first = block.counters[0].add(1);
    uint second = block.counters[0].load();
    uint third = block.counters[0].add(1);
    uint fourth = block.counters[0].load();
    block.output[id.x * 4] = first;
    block.output[id.x * 4 + 1] = PICK(second, first);
    block.output[id.x * 4 + 2] = third;
    block.output[id.x * 4 + 3] = fourth;
}

// a neighbour writes the message, then says that it's ready
[shader("compute")]
[numthreads(64, 1, 1)]
void memoryOrder(uint3 id : SV_DispatchThreadID, uint local : SV_GroupIndex)
{
    uint base = id.x - local;
    for (uint round = 0; round < 8; ++round)
    {
        uint partner = local ^ (1u << (round % 6));
        shared[local] = block.output[id.x] + round;
        block.output[id.x + 1024] = shared[local] * 3;
        AllMemoryBarrierWithGroupSync();
        uint got = shared[partner] + block.output[base + partner + 1024];
        AllMemoryBarrierWithGroupSync();
        block.output[id.x] = PICK(got, got + round) ^ local;
        AllMemoryBarrierWithGroupSync();
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void groupSort(uint3 id : SV_DispatchThreadID, uint local : SV_GroupIndex)
{
    shared[local] = block.input[id.x];
    GroupMemoryBarrierWithGroupSync();
    for (uint size = 2; size <= 64; size *= 2)
    {
        for (uint span = size / 2; span > 0; span /= 2)
        {
            uint low = local & ~span;
            uint high = local | span;
            uint a = shared[low];
            uint b = shared[high];
            bool down = (local & size) != 0;
            bool swapped = down ? a < b : a > b;
            GroupMemoryBarrierWithGroupSync();
            shared[local] = (local == low) != swapped ? a : b;
            GroupMemoryBarrierWithGroupSync();
        }
    }
    block.output[id.x] = PICK(shared[local], shared[local ^ 1]);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void prefixSum(uint3 id : SV_DispatchThreadID, uint local : SV_GroupIndex)
{
    shared[local] = block.input[id.x];
    for (uint step = 1; step < 64; step *= 2)
    {
        GroupMemoryBarrierWithGroupSync();
        ready[local] = shared[local] + (local >= step ? shared[local - step] : 0);
        GroupMemoryBarrierWithGroupSync();
        shared[local] = ready[local];
    }
    // leaves out this thread's own number
    block.output[id.x] = PICK(shared[local] - block.input[id.x], shared[local]);
}

// each value is read before the loop, and has to stay as it was then
[shader("compute")]
[numthreads(64, 1, 1)]
void readBeforeLoop(uint3 id : SV_DispatchThreadID, uint local : SV_GroupIndex)
{
    uint at = id.x * 4;
    block.output[at] = block.input[id.x];
    uint fromBuffer = block.output[at];
    shared[local] = id.x + 5;
    uint fromGroup = shared[local];
    uint values[4] = {id.x, id.x + 1, id.x + 2, id.x + 3};
    values[id.x & 3] = 7;
    uint copy[4] = values;
    uint sum = 0;
    for (uint i = 0; i < 4; ++i)
    {
        block.output[at] = PICK(fromBuffer, block.output[at]) + i;
        sum += fromGroup;
        shared[local] = i;
        values = copy;
        values[i] = 1;
    }
    block.output[at + 1] = sum;
    block.output[at + 2] = values[0];
    block.output[at + 3] = values[3];
}

// leaves the optimiser with more than one version of a variable that's never set
[shader("compute")]
[numthreads(64, 1, 1)]
void continueInSwitch(uint3 id : SV_DispatchThreadID)
{
    uint found = 0;
    for (uint i = 0; i < 4; ++i)
    {
        switch (block.input[id.x] >> (i * 8) & 3)
        {
        case 1:
            if (found == 0) continue;
            break;
        default:
            found = PICK(found * 3 + i, i);
            break;
        }
    }
    block.output[id.x] = found;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void addLink(uint3 id : SV_DispatchThreadID)
{
    uint other = block.output[(id.x + 512) % 1024 + 1024];
    block.output[id.x] = block.output[id.x] * 3 + other + id.x;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void copyLink(uint3 id : SV_DispatchThreadID)
{
    block.output[id.x + 1024] = PICK(block.output[id.x], block.output[id.x] + 1);
}

[shader("compute")]
[numthreads(1, 1, 1)]
void chooseGroups()
{
    block.counters[0].store(PICK(block.input[0], block.input[0] + 1));
    block.counters[1].store(1);
    block.counters[2].store(1);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void countThreads(uint3 id : SV_DispatchThreadID)
{
    block.output[id.x] = id.x + 1;
    block.counters[3].add(1);
}
