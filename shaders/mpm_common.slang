// positions are in grid cells, and the grid is 64 cells along each side
static const int kGridSize = 64;
static const float kFloorHeight = 3.0;
static const float kCellsPerMetre = 16.0;

struct StartParticle
{
    float x;
    float y;
    float z;
    uint color;
    float covariance[6];  // xx, xy, xz, yy, yz, zz
    uint splatColor;      // with the light baked in, and opacity
    uint unused;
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

// a splat on the screen, with positions in pixels and y pointing up
struct ScreenSplat
{
    float2 center;
    float radius;  // 0 if it can't be seen
    uint color;
    float4 conic;  // xx, xy, yy
};

struct View
{
    float4x4 clipFromWorld;
    float4 right;
    float4 up;
    float4 back;
    float4 eye;
    float2 size;
    float2 focal;  // in pixels
    float2 depthRange;
    float2 unused;
};

float3x3 loadMatrix(float4 rows[3])
{
    return float3x3(rows[0].xyz, rows[1].xyz, rows[2].xyz);
}

float4 unpackColor(uint color)
{
    return float4(color & 255, color >> 8 & 255, color >> 16 & 255, color >> 24) / 255.0;
}

float3 worldFromGrid(float3 position)
{
    return (position - float3(kGridSize / 2, kFloorHeight, kGridSize / 2)) / kCellsPerMetre;
}
