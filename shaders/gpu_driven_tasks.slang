import gpu_driven_common;
import gpu_driven_meshlets;
import ui;

// only GPUs with mesh shaders load this, so the others don't get these switches
struct Params
{
    [Group("Mesh shaders")] [Range(0, 1, 0)] uint meshShaders;
    [Range(0, 1, 0)] uint showMeshlets;
};

struct MeshletList
{
    uint first;
    uint count;
};

struct Tasks
{
    ConstantBuffer<Params> params;
    StructuredBuffer<Bucket> buckets;
    StructuredBuffer<uint> counts;
    StructuredBuffer<MeshletList> meshlets;  // for each bucket
    RWStructuredBuffer<TaskRange> ranges;
    RWStructuredBuffer<uint> draws;
    RWStructuredBuffer<uint> drawn;
};
ParameterBlock<Tasks> tasks;

struct Push
{
    uint pass;
};
[[vk::push_constant]] ConstantBuffer<Push> push;

// one draw that covers every bucket, each starting at a new task group
[shader("compute")]
[numthreads(1, 1, 1)]
void tasksMain()
{
    if (push.pass == 0) tasks.drawn[0] = 0;
    uint groups = 0;
    for (uint bucket = 0; bucket < kBuckets; ++bucket)
    {
        // DXC can't compile a branch on the pass in here
        uint before = tasks.counts[kBuckets + bucket] * push.pass;
        MeshletList meshlets = tasks.meshlets[bucket];
        TaskRange range;
        range.firstGroup = groups;
        range.firstInstance = tasks.buckets[bucket].firstInstance + before;
        range.instanceCount = tasks.counts[bucket] - before;
        range.firstMeshlet = meshlets.first;
        range.meshletCount = meshlets.count;
        tasks.ranges[push.pass * kBuckets + bucket] = range;
        groups += (range.instanceCount * range.meshletCount + kTaskThreads - 1) / kTaskThreads;
    }
    uint rows = (groups + kGroupsPerRow - 1) / kGroupsPerRow;
    tasks.draws[push.pass * 3] = min(groups, kGroupsPerRow);
    tasks.draws[push.pass * 3 + 1] = rows;
    tasks.draws[push.pass * 3 + 2] = 1;
}
