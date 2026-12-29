import mini_nanite_common;

struct Args
{
    RWStructuredBuffer<uint> counts;
    RWStructuredBuffer<uint> args;
};
ParameterBlock<Args> args;

struct Push
{
    uint pass;
};
[[vk::push_constant]] ConstantBuffer<Push> push;

// these match Args in mini_nanite.cpp
static const uint kArgsStride = 20;

void setGroups(uint at, uint groups)
{
    args.args[at] = min(groups, kRowGroups);
    args.args[at + 1] = (groups + kRowGroups - 1) / kRowGroups;
    args.args[at + 2] = 1;
}

// turns the counts so far into draws and dispatches
[shader("compute")]
[numthreads(1, 1, 1)]
void argsMain()
{
    uint hardware = min(args.counts[kHardwareCount], kMaxVisible);
    uint compute = min(args.counts[kComputeCount], kMaxVisible);
    uint hardwareFirst = push.pass == 0 ? 0 : args.counts[kHardwareFirst];
    uint computeFirst = push.pass == 0 ? 0 : args.counts[kComputeFirst];
    uint start = push.pass * kArgsStride;
    setGroups(start, min(args.counts[kBatchCount + push.pass], kMaxBatches));
    setGroups(start + 3, compute - computeFirst);
    setGroups(start + 6, hardware - hardwareFirst);
    setGroups(start + 9, (args.counts[kLaterCount] + 63) / 64);
    args.args[start + 12] = kClusterTriangles * 3;
    args.args[start + 13] = hardware - hardwareFirst;
    args.args[start + 14] = 0;
    args.args[start + 15] = 0;
    args.args[start + 16] = hardwareFirst;
    if (push.pass != 0) return;
    args.counts[kHardwareFirst] = hardware;
    args.counts[kComputeFirst] = compute;
}
