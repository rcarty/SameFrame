#include "strict_pick.slang"

// nothing fills the gaps, so where each value goes depends on the API
struct Loose
{
    uint a;
    uint3 b;
    uint c;
    uint2 d;
};

struct LooseBlock
{
    StructuredBuffer<Loose> items;
    RWStructuredBuffer<uint> output;
};

ParameterBlock<LooseBlock> looseBlock;

[shader("compute")]
[numthreads(1, 1, 1)]
void loose()
{
    // the buffer counts up, so each value is its own place in it
    Loose item = looseBlock.items[1];
    looseBlock.output[0] = item.a;
    looseBlock.output[1] = PICK(item.b.x, item.b.y);
    looseBlock.output[2] = item.c;
    looseBlock.output[3] = item.d.x;
}
