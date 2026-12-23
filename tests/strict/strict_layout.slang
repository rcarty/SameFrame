#include "strict_pick.slang"

// each float3 has something to fill its fourth slot, so every API agrees
struct Careful
{
    float3 a;
    float b;
    uint2 c;
    float2 d;
    float4x4 matrix;
    uint4 e[2];
};

struct LayoutBlock
{
    ConstantBuffer<Careful> uniform;
    StructuredBuffer<Careful> careful;
    RWStructuredBuffer<uint> output;
};

ParameterBlock<LayoutBlock> layoutBlock;

void writeCareful(uint at, Careful value)
{
    float4 product = mul(value.matrix, PICK(float4(1, 2, 3, 4), float4(4, 3, 2, 1)));
    for (uint i = 0; i < 3; ++i) layoutBlock.output[at + i] = asuint(value.a[i]);
    layoutBlock.output[at + 3] = asuint(value.b);
    for (uint i = 0; i < 2; ++i)
    {
        layoutBlock.output[at + 4 + i] = value.c[i];
        layoutBlock.output[at + 6 + i] = asuint(value.d[i]);
    }
    for (uint i = 0; i < 4; ++i)
    {
        layoutBlock.output[at + 8 + i] = asuint(product[i]);
        layoutBlock.output[at + 12 + i] = value.e[1][i];
    }
}

[shader("compute")]
[numthreads(1, 1, 1)]
void careful(uint3 id : SV_DispatchThreadID)
{
    writeCareful(0, layoutBlock.uniform);
    writeCareful(16, layoutBlock.careful[0]);
    writeCareful(32, layoutBlock.careful[1]);
}
