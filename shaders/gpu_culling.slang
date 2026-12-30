// finds what the camera can't see, for demos that cull on the GPU
static const uint kPyramidLevels = 16;

// this matches CullingView in gpu_culling.h
struct View
{
    float4x4 clipFromWorld;
    float4 rows[3];
    float4 eye;         // w is the time in seconds
    float4 sides;       // the edges of the view, as cos and sin for x then y
    float4 projection;  // x scale, y scale, near plane, pixels for one unit at a distance of one
};

float3 toView(float3 world, View view)
{
    float4 p = float4(world, 1);
    return float3(dot(view.rows[0], p), dot(view.rows[1], p), dot(view.rows[2], p));
}

// this and isHidden() take a sphere that's already been through toView()
bool inView(float3 center, float radius, View view)
{
    float depth = -center.z;
    return depth + radius > view.projection.z &&
           abs(center.x) * view.sides.x - depth * view.sides.y < radius &&
           abs(center.y) * view.sides.z - depth * view.sides.w < radius;
}

// the edges of a sphere on one axis of the screen, https://jcgt.org/published/0002/02/05/
float2 sphereBounds(float side, float depth, float radius)
{
    float t = sqrt(side * side + depth * depth - radius * radius);
    return float2((t * side - radius * depth) / (t * depth + radius * side),
                  (t * side + radius * depth) / (t * depth - radius * side));
}

// whether everything it could cover is in front of it
bool isHidden(float3 center, float radius, View view, uint4 screen, uint4 levels[kPyramidLevels],
              StructuredBuffer<float> pyramid)
{
    float depth = -center.z;
    float near = view.projection.z;
    // too close to have edges
    if (depth - radius <= near) return false;
    float2 size = float2(screen.xy);
    float2 x = sphereBounds(center.x, depth, radius) * view.projection.x;
    float2 y = sphereBounds(center.y, depth, radius) * view.projection.y;
    float2 low = clamp(float2(x.x, -y.y) * 0.5 + 0.5, 0, 1) * size;
    float2 high = clamp(float2(x.y, -y.x) * 0.5 + 0.5, 0, 1) * size;

    // the level where four texels cover it, and level 0 is half size
    float widest = max(max(high.x - low.x, high.y - low.y), 1);
    uint level = min(uint(max(ceil(log2(widest)) - 1, 0)), screen.z - 1);
    uint4 info = levels[level];
    uint2 last = info.yz - 1;
    uint2 a = min(uint2(low) >> (level + 1), last);
    uint2 b = min(uint2(high) >> (level + 1), last);
    float farthest = min(min(pyramid[info.x + a.y * info.y + a.x], pyramid[info.x + a.y * info.y + b.x]),
                         min(pyramid[info.x + b.y * info.y + a.x], pyramid[info.x + b.y * info.y + b.x]));
    // depth is reversed, so farther away is smaller
    return near / (depth - radius) < farthest;
}
