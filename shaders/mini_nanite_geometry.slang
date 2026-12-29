// what both rasterisers read, and the shading that works out what they drew
import mini_nanite_common;

struct Geometry
{
    ConstantBuffer<Frame> frame;
    StructuredBuffer<Instance> instances;
    StructuredBuffer<Cluster> clusters;
    StructuredBuffer<uint> vertices;  // three for each vertex
    StructuredBuffer<uint> triangles;
    StructuredBuffer<Visible> visible;
    StructuredBuffer<uint> counts;
};
ParameterBlock<Geometry> geometry;

uint3 loadVertex(uint index)
{
    return uint3(geometry.vertices[index * 3], geometry.vertices[index * 3 + 1], geometry.vertices[index * 3 + 2]);
}

// takes a vertex to clip space, always in the same way so that edges line up
float4 toClip(uint3 packed, Instance instance)
{
    float seconds = geometry.frame.now.eye.w;
    float3 world = instance.centerRadius.xyz +
                   spinOf(instance, seconds).apply(vertexPosition(packed)) * instance.centerRadius.w;
    return mul(geometry.frame.now.clipFromWorld, float4(world, 1));
}
