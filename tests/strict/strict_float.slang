#include "strict_common.slang"

[shader("compute")]
[numthreads(64, 1, 1)]
void basics(uint3 id : SV_DispatchThreadID)
{
    float a = readFloat(id.x * 2);
    float b = readFloat(id.x * 2 + 1);
    writeFloat(id.x * 3, a + b);
    writeFloat(id.x * 3 + 1, a - b);
    writeFloat(id.x * 3 + 2, PICK(a * b, a * b * 1.0000002));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void division(uint3 id : SV_DispatchThreadID)
{
    float a = readFloat(id.x * 2);
    float b = readFloat(id.x * 2 + 1);
    writeFloat(id.x * 2, PICK(a / b, a / b * 1.000001));
    writeFloat(id.x * 2 + 1, 1 / b);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void squareRoots(uint3 id : SV_DispatchThreadID)
{
    float value = readFloat(id.x);
    writeFloat(id.x * 2, sqrt(value));
    writeFloat(id.x * 2 + 1, PICK(rsqrt(value), rsqrt(value) * 1.000001));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void sines(uint3 id : SV_DispatchThreadID)
{
    float value = readFloat(id.x);
    writeFloat(id.x * 2, PICK(sin(value), sin(value + 0.002)));
    writeFloat(id.x * 2 + 1, cos(value));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void exponents(uint3 id : SV_DispatchThreadID)
{
    float value = readFloat(id.x * 2);
    float positive = readFloat(id.x * 2 + 1);
    writeFloat(id.x * 4, PICK(exp(value), exp(value) * 1.00001));
    writeFloat(id.x * 4 + 1, exp2(value));
    writeFloat(id.x * 4 + 2, log(positive));
    writeFloat(id.x * 4 + 3, log2(positive));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void powers(uint3 id : SV_DispatchThreadID)
{
    float power = readFloat(id.x * 2 + 1);
    writeFloat(id.x, pow(readFloat(id.x * 2), PICK(power, power * 1.0001)));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void rounding(uint3 id : SV_DispatchThreadID)
{
    float value = readFloat(id.x);
    writeFloat(id.x * 5, floor(value));
    writeFloat(id.x * 5 + 1, ceil(value));
    writeFloat(id.x * 5 + 2, PICK(trunc(value), floor(value)));
    writeFloat(id.x * 5 + 3, round(value));
    writeFloat(id.x * 5 + 4, frac(value));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void nan(uint3 id : SV_DispatchThreadID)
{
    float a = readFloat(id.x * 2);
    float b = readFloat(id.x * 2 + 1);
    uint at = id.x * 7;
    block.output[at] = a == b ? 1 : 0;
    block.output[at + 1] = PICK(a != b, a == b) ? 1 : 0;
    block.output[at + 2] = a < b ? 1 : 0;
    block.output[at + 3] = !(a >= b) ? 1 : 0;
    block.output[at + 4] = isnan(a) ? 1 : 0;
    writeFloat(at + 5, min(a, b));
    writeFloat(at + 6, max(a, b));
}

[shader("compute")]
[numthreads(64, 1, 1)]
void infinity(uint3 id : SV_DispatchThreadID)
{
    float a = readFloat(id.x * 2);
    float b = readFloat(id.x * 2 + 1);
    uint at = id.x * 5;
    writeFloat(at, a * b);
    writeFloat(at + 1, a + b);
    block.output[at + 2] = a < b ? 1 : 0;
    block.output[at + 3] = PICK(isinf(a), isinf(a) || isnan(a) || a > 1) ? 1 : 0;
    writeFloat(at + 4, 1 / a);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void tinyNumbers(uint3 id : SV_DispatchThreadID)
{
    float a = readFloat(id.x * 2);
    float b = readFloat(id.x * 2 + 1);
    writeFloat(id.x * 3, PICK(a * b, a * b * 3));
    writeFloat(id.x * 3 + 1, a + b);
    block.output[id.x * 3 + 2] = a != 0 ? 1 : 0;
}
