import mini_nanite_common;
import mini_nanite_geometry;

struct VertexOutput
{
    float4 position : SV_Position;
    nointerpolation uint id : ID;
};

// every cluster draws the same number of vertices, and the ones it doesn't have make empty triangles
[shader("vertex")]
VertexOutput vertexMain(uint corner : CORNER, uint number : NUMBER)
{
    Visible visible = geometry.visible[number];
    Cluster cluster = geometry.clusters[visible.cluster];
    uint triangle = corner / 3;
    VertexOutput output;
    output.position = 0;
    output.id = packId(number, triangle);
    if (triangle < cluster.triangleCount)
    {
        uint3 corners = unpackCorners(geometry.triangles[cluster.firstTriangle + triangle]);
        uint3 vertex = loadVertex(cluster.firstVertex + corners[corner % 3]);
        output.position = toClip(vertex, geometry.instances[visible.instance]);
    }
    return output;
}

[shader("fragment")]
uint fragmentMain(VertexOutput input) : SV_Target
{
    return input.id;
}
