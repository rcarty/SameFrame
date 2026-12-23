struct Ray
{
    float3 origin;
    uint mask;
    float3 direction;
    uint cull;  // 1 skips back faces, 2 skips front faces
};

struct Hit
{
    float distance;  // negative for a miss
    uint instance;
    uint triangle;
    uint front;
    float2 barycentrics;
    uint skipped;  // hits that weren't opaque and that the shader turned down
    uint padding;
};

struct RayBlock
{
    RaytracingAccelerationStructure world;
    StructuredBuffer<Ray> rays;
    RWStructuredBuffer<Hit> hits;
};
ParameterBlock<RayBlock> block;

// triangles that aren't opaque have a hole where the first barycentric is over a half
[shader("compute")]
[numthreads(1, 1, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    Ray input = block.rays[id.x];
    RayDesc ray;
    ray.Origin = input.origin;
    ray.Direction = input.direction;
    ray.TMin = 0;
    ray.TMax = 100;
    uint flags = RAY_FLAG_NONE;
    if (input.cull == 1) flags = RAY_FLAG_CULL_BACK_FACING_TRIANGLES;
    if (input.cull == 2) flags = RAY_FLAG_CULL_FRONT_FACING_TRIANGLES;

    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(block.world, flags, input.mask, ray);
    Hit hit = {};
    hit.distance = -1;
    while (query.Proceed())
    {
        if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) continue;
        if (query.CandidateTriangleBarycentrics().x > 0.5) ++hit.skipped;
        else query.CommitNonOpaqueTriangleHit();
    }
    if (query.CommittedStatus() == COMMITTED_TRIANGLE_HIT)
    {
        hit.distance = query.CommittedRayT();
        hit.instance = query.CommittedInstanceID();
        hit.triangle = query.CommittedPrimitiveIndex();
        hit.front = query.CommittedTriangleFrontFace() ? 1 : 0;
        hit.barycentrics = query.CommittedTriangleBarycentrics();
    }
    block.hits[id.x] = hit;
}
