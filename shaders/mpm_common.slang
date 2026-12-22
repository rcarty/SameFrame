// positions are in grid cells, and the grid is 64 cells along each side
static const int kGridSize = 64;
static const float kFloorHeight = 3.0;

struct StartParticle
{
    float x;
    float y;
    float z;
    uint color;
};

// float4 rows, because float3x3 is laid out differently on each API
struct Particle
{
    float4 positionMass;
    float4 velocityVolume;
    float4 affine[3];
    float4 deformation[3];
    float4 stress[3];
    float4 plasticVolume;
};
