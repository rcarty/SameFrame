#include "strict_common.slang"

[shader("compute")]
[numthreads(64, 1, 1)]
void arithmetic(uint3 id : SV_DispatchThreadID)
{
    uint a = block.input[id.x * 2];
    uint b = block.input[id.x * 2 + 1];
    uint at = id.x * 7;
    block.output[at] = a + b;
    block.output[at + 1] = a - b;
    block.output[at + 2] = a * b;
    block.output[at + 3] = a / b;
    block.output[at + 4] = a % b;
    block.output[at + 5] = uint(int(a) / int(b));
    block.output[at + 6] = PICK(uint(int(a) % int(b)), a % b);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void shifts(uint3 id : SV_DispatchThreadID)
{
    uint value = block.input[id.x * 2];
    uint amount = block.input[id.x * 2 + 1];
    block.output[id.x * 3] = value << amount;
    block.output[id.x * 3 + 1] = value >> amount;
    block.output[id.x * 3 + 2] = PICK(uint(int(value) >> amount), value >> amount);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void bitCounting(uint3 id : SV_DispatchThreadID)
{
    uint value = block.input[id.x];
    block.output[id.x * 5] = countbits(value);
    block.output[id.x * 5 + 1] = reversebits(value);
    block.output[id.x * 5 + 2] = firstbitlow(value);
    block.output[id.x * 5 + 3] = firstbithigh(value);
    block.output[id.x * 5 + 4] = PICK(firstbithigh(int(value)), firstbithigh(value));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void conversions(uint3 id : SV_DispatchThreadID)
{
    float value = readFloat(id.x * 2);
    uint whole = block.input[id.x * 2 + 1];
    block.output[id.x * 4] = PICK(uint(int(value)), uint(int(floor(value))));
    block.output[id.x * 4 + 1] = uint(abs(value));
    writeFloat(id.x * 4 + 2, float(whole));
    writeFloat(id.x * 4 + 3, float(int(whole)));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void packing(uint3 id : SV_DispatchThreadID)
{
    uint at = id.x * 10;
    float4 value;
    for (uint i = 0; i < 4; ++i) value[i] = readFloat(id.x * 5 + i);
    uint bits = block.input[id.x * 5 + 4];
    block.output[at] = PICK(packUnorm4x8(value), packUnorm4x8(value.wzyx));
    block.output[at + 1] = packSnorm4x8(value);
    float4 plain = unpackUnorm4x8ToFloat(bits);
    float4 signed = unpackSnorm4x8ToFloat(bits);
    for (uint i = 0; i < 4; ++i)
    {
        writeFloat(at + 2 + i, plain[i]);
        writeFloat(at + 6 + i, signed[i]);
    }
}

[shader("compute")]
[numthreads(64, 1, 1)]
void halfFloats(uint3 id : SV_DispatchThreadID)
{
    float value = readFloat(id.x * 2);
    uint bits = block.input[id.x * 2 + 1];
    block.output[id.x * 3] = packHalf2x16(PICK(float2(value, -value), float2(-value, value)));
    float2 unpacked = unpackHalf2x16ToFloat(bits);
    writeFloat(id.x * 3 + 1, unpacked.x);
    writeFloat(id.x * 3 + 2, unpacked.y);
}

uint awkwardLoop(uint seed)
{
    uint total = 0;
    for (uint i = 0; i < 24; ++i)
    {
        if (i == (seed & 7)) continue;
        uint k = 0;
        while (true)
        {
            ++k;
            if (((i * k) ^ seed) % 5 == 0) break;
            if (k > 9) PICK(break, return total);
            total += k;
        }
        if (total > 4000) return total * 3;
        do
        {
            total = total * 3 + i;
            if ((total & 1) != 0) break;
            total >>= 1;
        } while (total > 900);
        if ((total & 31) == 7) break;
    }
    return total;
}

uint awkwardSwitch(uint seed)
{
    uint total = 1;
    for (uint i = 0; i < 6; ++i)
    {
        switch ((seed >> (i * 3)) & 7)
        {
        case 0:
        case 5:
            total += 10;
            break;
        case 1:
            if (total > 50) break;
            total *= 7;
            break;
        case 2:
            continue;
        case 3:
            return total ^ i;
        default:
            total = total * 2 + 1;
            break;
        }
        total += i;
    }
    return total;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void loops(uint3 id : SV_DispatchThreadID)
{
    uint seed = block.input[id.x];
    block.output[id.x * 2] = awkwardLoop(seed);
    block.output[id.x * 2 + 1] = awkwardSwitch(seed);
}

bool touch(inout uint calls, uint bit, bool answer)
{
    calls = calls * 4 + bit;
    return answer;
}

[shader("compute")]
[numthreads(64, 1, 1)]
void shortCircuit(uint3 id : SV_DispatchThreadID)
{
    uint seed = block.input[id.x];
    bool a = (seed & 1) != 0;
    bool b = (seed & 2) != 0;
    bool c = (seed & 4) != 0;
    uint calls = 0;
    bool both = PICK(touch(calls, 1, a) && touch(calls, 2, b), and(touch(calls, 1, a), touch(calls, 2, b)));
    bool either = touch(calls, 1, b) || touch(calls, 2, c);
    bool nested = (touch(calls, 1, a) || touch(calls, 2, b)) && touch(calls, 3, c);
    uint picked = touch(calls, 1, c) ? 5 : 9;
    block.output[id.x * 2] = calls;
    block.output[id.x * 2 + 1] = uint(both) | uint(either) << 1 | uint(nested) << 2 | picked << 3;
}

struct Pair
{
    uint key;
    uint value[2];
};

// an insertion sort, so every index is worked out as it runs
[shader("compute")]
[numthreads(64, 1, 1)]
void localArrays(uint3 id : SV_DispatchThreadID)
{
    Pair pairs[8];
    for (uint i = 0; i < 8; ++i)
    {
        pairs[i].key = block.input[(id.x * 8 + i) % 512];
        pairs[i].value[0] = i;
        pairs[i].value[1] = pairs[i].key ^ i;
    }
    for (int i = 1; i < 8; ++i)
    {
        Pair moving = pairs[i];
        int k = i - 1;
        while (k >= 0 && PICK(pairs[k].key > moving.key, pairs[k].key >= moving.key))
        {
            pairs[k + 1] = pairs[k];
            --k;
        }
        pairs[k + 1] = moving;
    }
    for (uint i = 0; i < 8; ++i)
    {
        block.output[id.x * 16 + i * 2] = pairs[i].value[0];
        block.output[id.x * 16 + i * 2 + 1] = pairs[i].value[1];
    }
}
