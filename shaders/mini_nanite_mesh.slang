import mini_nanite_common;
import mini_nanite_geometry;
import ui;

// only GPUs with mesh shaders load this, so the others don't get this switch
struct Params
{
    [Group("Big triangles")] [Range(0, 1, 1)] uint meshShaders;
};

struct Settings
{
    ConstantBuffer<Params> params;
};
ParameterBlock<Settings> settings;

struct Push
{
    uint pass;
};
[[vk::push_constant]] ConstantBuffer<Push> push;

struct MeshVertex
{
    float4 position : SV_Position;
};

struct MeshTriangle
{
    uint id : SV_PrimitiveID;
};

[shader("mesh")]
[numthreads(64, 1, 1)]
[outputtopology("triangle")]
void meshMain(uint3 groupId : SV_GroupID, uint thread : SV_GroupIndex,
              out vertices MeshVertex vertices[kClusterVertices], out indices uint3 triangles[kClusterTriangles],
              out primitives MeshTriangle ids[kClusterTriangles])
{
    uint first = push.pass == 0 ? 0 : geometry.counts[kHardwareFirst];
    uint count = min(geometry.counts[kHardwareCount], kMaxVisible) - first;
    uint group = groupId.y * kRowGroups + groupId.x;
    // the last row can start more than it needs
    bool used = group < count;
    uint number = first + min(group, count - 1);
    Visible visible = geometry.visible[number];
    Cluster cluster = geometry.clusters[visible.cluster];
    // DXC can split this in two, which isn't allowed, if the code after it branches on used
    uint vertexCount = cluster.vertexCount * uint(used);
    uint triangleCount = cluster.triangleCount * uint(used);
    SetMeshOutputCounts(vertexCount, triangleCount);
    if (thread < vertexCount)
    {
        MeshVertex vertex;
        vertex.position = toClip(loadVertex(cluster.firstVertex + thread), geometry.instances[visible.instance]);
        vertices[thread] = vertex;
    }
    for (uint i = thread; i < triangleCount; i += 64)
    {
        triangles[i] = unpackCorners(geometry.triangles[cluster.firstTriangle + i]);
        MeshTriangle triangle;
        triangle.id = packId(number, i);
        ids[i] = triangle;
    }
}

[shader("fragment")]
uint meshFragment(uint id : SV_PrimitiveID) : SV_Target
{
    return id;
}
