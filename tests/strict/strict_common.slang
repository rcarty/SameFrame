#include "strict_pick.slang"

struct StrictBlock
{
    StructuredBuffer<uint> input;
    RWStructuredBuffer<uint> output;
    RWStructuredBuffer<Atomic<uint>> counters;
};

ParameterBlock<StrictBlock> block;

float readFloat(uint index)
{
    return asfloat(block.input[index]);
}

void writeFloat(uint index, float value)
{
    block.output[index] = asuint(value);
}
