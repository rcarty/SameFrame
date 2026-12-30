import gpu_culling;
import gpu_driven_common;
import gpu_driven_meshlets;
import gpu_driven_shading;

static const uint kMeshletSize = 64;  // the most vertices, and the most triangles

struct Meshlet
{
    float4 sphere;
    float4 cone;  // around its normals, with the sine of its angle in w
    uint firstVertex;
    uint vertexCount;
    uint firstTriangle;
    uint triangleCount;
};

struct MeshletVertex
{
    float4 position;
    float4 normal;
};

struct MeshletData
{
    ConstantBuffer<Frame> culledFrame;  // the frame that was culled, which can be frozen
    StructuredBuffer<Meshlet> meshlets;
    StructuredBuffer<MeshletVertex> vertices;
    StructuredBuffer<uint> triangles;  // 8 bits for each corner
    StructuredBuffer<TaskRange> ranges;
    StructuredBuffer<uint> instances;
    StructuredBuffer<float> pyramid;
    RWStructuredBuffer<Atomic<uint>> drawn;  // triangles
};
ParameterBlock<MeshletData> data;

struct Push
{
    uint pass;
    uint occlusion;
    uint showMeshlets;
    uint padding;
};
[[vk::push_constant]] ConstantBuffer<Push> push;

struct Payload
{
    uint instances[kTaskThreads];
    uint meshlets[kTaskThreads];
};
groupshared Payload payload;
groupshared uint kept;  // a bit for each thread
groupshared uint triangleCount;

// the last bucket that starts at or before this group
TaskRange findRange(uint group)
{
    uint first = push.pass * kBuckets;
    uint bucket = 0;
    for (uint step = 32; step > 0; step /= 2)
    {
        uint next = bucket + step;
        if (next < kBuckets && data.ranges[first + next].firstGroup <= group) bucket = next;
    }
    return data.ranges[first + bucket];
}

bool isVisible(Meshlet meshlet, uint instance)
{
    Object object = drawing.objects[instance & 0xfffffff];
    float3 axis = unpackAxis(object.axis);
    float angle = spinAngle(object, data.culledFrame);
    float scale = object.centerRadius.w;
    float3 center = objectCenter(object, data.culledFrame) + spin(meshlet.sphere.xyz, axis, angle) * scale;
    float radius = meshlet.sphere.w * scale;
    View view = data.culledFrame.view;
    float3 viewCenter = toView(center, view);
    if (!inView(viewCenter, radius, view)) return false;
    // every triangle faces away, https://github.com/zeux/meshoptimizer#mesh-shading
    float3 fromEye = center - view.eye.xyz;
    if (dot(fromEye, spin(meshlet.cone.xyz, axis, angle)) >= meshlet.cone.w * length(fromEye) + radius) return false;
    // the first pass draws what the depth pyramid is made from
    if (push.pass == 0 || push.occlusion == 0) return true;
    return !isHidden(viewCenter, radius, view, data.culledFrame.screen, data.culledFrame.levels, data.pyramid);
}

[shader("amplification")]
[numthreads(kTaskThreads, 1, 1)]
void taskMain(uint3 groupId : SV_GroupID, uint thread : SV_GroupIndex)
{
    if (thread == 0)
    {
        kept = 0;
        triangleCount = 0;
    }
    GroupMemoryBarrierWithGroupSync();
    uint group = groupId.y * kGroupsPerRow + groupId.x;
    TaskRange range = findRange(group);
    uint item = (group - range.firstGroup) * kTaskThreads + thread;
    uint instance = 0;
    uint index = 0;
    if (item < range.instanceCount * range.meshletCount)
    {
        instance = data.instances[range.firstInstance + item / range.meshletCount];
        index = range.firstMeshlet + item % range.meshletCount;
        Meshlet meshlet = data.meshlets[index];
        if (isVisible(meshlet, instance))
        {
            InterlockedOr(kept, 1u << thread);
            InterlockedAdd(triangleCount, meshlet.triangleCount);
        }
    }
    GroupMemoryBarrierWithGroupSync();
    if ((kept >> thread & 1) != 0)
    {
        // counting the bits below keeps them in the same order every time
        uint slot = countbits(kept & ((1u << thread) - 1));
        payload.instances[slot] = instance;
        payload.meshlets[slot] = index;
    }
    if (thread == 0 && triangleCount > 0) data.drawn[0].add(triangleCount);
    GroupMemoryBarrierWithGroupSync();
    DispatchMesh(countbits(kept), 1, 1, payload);
}

[shader("mesh")]
[numthreads(kMeshletSize, 1, 1)]
[outputtopology("triangle")]
void meshMain(uint3 group : SV_GroupID, uint thread : SV_GroupIndex, in payload Payload input,
              out vertices VertexOutput vertices[kMeshletSize], out indices uint3 triangles[kMeshletSize])
{
    uint index = input.meshlets[group.x];
    Meshlet meshlet = data.meshlets[index];
    SetMeshOutputCounts(meshlet.vertexCount, meshlet.triangleCount);
    if (thread < meshlet.vertexCount)
    {
        MeshletVertex vertex = data.vertices[meshlet.firstVertex + thread];
        vertices[thread] = transform(vertex.position.xyz, vertex.normal.xyz, input.instances[group.x], index);
    }
    if (thread < meshlet.triangleCount)
    {
        uint corners = data.triangles[meshlet.firstTriangle + thread];
        triangles[thread] = uint3(corners & 255, corners >> 8 & 255, corners >> 16);
    }
}

float3 meshletColor(uint index)
{
    uint h = (index + 1) * 0x9e3779b1u;
    h = (h ^ h >> 15) * 0x2c1b3c6du;
    return 0.15 + 0.75 * float3(h >> 8 & 255, h >> 16 & 255, h >> 24) / 255;
}

[shader("fragment")]
float4 meshFragment(VertexOutput input) : SV_Target
{
    return shade(input, push.showMeshlets != 0 ? float4(meshletColor(input.lod >> 3), 1) : 0);
}
