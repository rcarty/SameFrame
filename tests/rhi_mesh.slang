// draws one square for each cell of a grid, and the task shader leaves some out
static const uint kCells = 8;
static const uint kPerTask = 4;

struct MeshBlock
{
    StructuredBuffer<uint> keep;  // whether to draw each cell
    RWStructuredBuffer<Atomic<uint>> drawn;
};
ParameterBlock<MeshBlock> block;

struct Push
{
    uint firstRow;
    uint blue;
};
[[vk::push_constant]] ConstantBuffer<Push> push;

struct Payload
{
    uint cells[kPerTask];
};
groupshared Payload payload;
groupshared uint kept;

struct Corner
{
    float4 position : SV_Position;
    nointerpolation float4 color : COLOR;
};

static const uint3 kSquare[2] = {uint3(0, 2, 1), uint3(1, 2, 3)};

// Slang loses what a function writes to a mesh shader's outputs in HLSL, so this returns it
Corner squareCorner(uint cell, uint i)
{
    float2 at = float2(cell % kCells + (i & 1), cell / kCells + (i >> 1)) / kCells;
    Corner corner;
    corner.position = float4(at.x * 2 - 1, 1 - at.y * 2, 0.5, 1);
    corner.color = float4(float(cell % kCells) / 255, float(cell / kCells) / 255, float(push.blue) / 255, 1);
    return corner;
}

// one row for each workgroup along y, starting at firstRow
[shader("amplification")]
[numthreads(kPerTask, 1, 1)]
void taskMain(uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
    if (thread == 0) kept = 0;
    GroupMemoryBarrierWithGroupSync();
    uint cell = (group.y + push.firstRow) * kCells + group.x * kPerTask + thread;
    if (block.keep[cell] != 0) InterlockedOr(kept, 1u << thread);
    GroupMemoryBarrierWithGroupSync();
    if ((kept >> thread & 1) != 0) payload.cells[countbits(kept & ((1u << thread) - 1))] = cell;
    uint count = countbits(kept);
    if (thread == 0) block.drawn[0].add(count);
    GroupMemoryBarrierWithGroupSync();
    DispatchMesh(count, 1, 1, payload);
}

[shader("mesh")]
[numthreads(1, 1, 1)]
[outputtopology("triangle")]
void meshMain(uint3 group : SV_GroupID, in payload Payload input, out vertices Corner corners[4],
              out indices uint3 triangles[2])
{
    SetMeshOutputCounts(4, 2);
    for (uint i = 0; i < 4; ++i) corners[i] = squareCorner(input.cells[group.x], i);
    for (uint i = 0; i < 2; ++i) triangles[i] = kSquare[i];
}

// without a task shader
[shader("mesh")]
[numthreads(1, 1, 1)]
[outputtopology("triangle")]
void aloneMain(uint3 group : SV_GroupID, out vertices Corner corners[4], out indices uint3 triangles[2])
{
    SetMeshOutputCounts(4, 2);
    for (uint i = 0; i < 4; ++i) corners[i] = squareCorner((group.y + push.firstRow) * kCells + group.x, i);
    for (uint i = 0; i < 2; ++i) triangles[i] = kSquare[i];
}

[shader("fragment")]
float4 fragmentMain(Corner input) : SV_Target
{
    return input.color;
}
