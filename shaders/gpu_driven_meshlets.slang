// this matches gpu_driven.cpp
// one bucket's share of a mesh shader draw, where every instance needs all of its meshlets
struct TaskRange
{
    uint firstGroup;
    uint firstInstance;
    uint instanceCount;
    uint firstMeshlet;
    uint meshletCount;
};

static const uint kTaskThreads = 32;  // each one culls a meshlet
static const uint kGroupsPerRow = 65535;  // the most that every GPU can start along x
