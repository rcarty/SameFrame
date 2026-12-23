#include "strict_pick.slang"

struct DrawBlock
{
    StructuredBuffer<uint> input;
};

ParameterBlock<DrawBlock> drawBlock;

struct VertexOutput
{
    float4 position : SV_Position;
    float2 uv : TEXCOORD;
    nointerpolation uint2 number : NUMBER;
};

float readFloat(uint index)
{
    return asfloat(drawBlock.input[index]);
}

// one triangle that covers everything, with uv (0, 0) at the top left
[shader("vertex")]
VertexOutput fullScreen(uint vertex : SV_VertexID)
{
    VertexOutput output;
    output.uv = float2((vertex << 1) & 2, vertex & 2);
    output.position = float4(output.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    output.number = 0;
    return output;
}

[shader("fragment")]
float4 pixelCentres(VertexOutput input) : SV_Target
{
    return float4(input.position.xy, PICK(input.uv, 1 - input.uv));
}

// quads of 2 x 2 pixels, where the slope changes from pixel to pixel
[shader("fragment")]
float4 derivatives(VertexOutput input) : SV_Target
{
    float2 at = floor(input.position.xy);
    float value = at.x * at.x + 3 * at.y * at.y + at.x * at.y;
    return float4(PICK(ddx_fine(value), ddy_fine(value)), ddy_fine(value), ddx(value), ddy(value));
}

// a fan of triangles around a point, taking corners from the input
[shader("vertex")]
VertexOutput fan(uint vertex : SV_VertexID)
{
    uint triangle = vertex / 3;
    uint corner = vertex % 3;
    uint index = corner == 0 ? 0 : 1 + (triangle + corner - 1) % drawBlock.input[0];
    VertexOutput output;
    output.uv = float2(readFloat(1 + index * 2), readFloat(2 + index * 2));
    if (corner == 0) output.uv.x += PICK(0, 0.1 * (triangle & 1));
    output.position = float4(output.uv, 0.5, 1);
    output.number = 0;
    return output;
}

[shader("fragment")]
float4 countLayers(VertexOutput input) : SV_Target
{
    return 1 / 255.0;
}

// a column of pixels per instance, at the depth in the input
[shader("vertex")]
VertexOutput column(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    uint count = drawBlock.input[0];
    static const uint corners[] = { 0, 1, 2, 2, 1, 3 };
    float2 corner = float2(corners[vertex] & 1, corners[vertex] >> 1);
    uint place = instance % count;
    VertexOutput output;
    output.uv = corner;
    float depth = readFloat(1 + PICK(instance, 2 * count - 1 - instance));
    output.position = float4((place + corner.x) / count * 2 - 1, corner.y * 2 - 1, depth, 1);
    output.number = uint2(instance / count + 1, 0);
    return output;
}

[shader("fragment")]
uint4 showNumber(VertexOutput input) : SV_Target
{
    return uint4(input.number, 0, 0);
}

[shader("vertex")]
VertexOutput showIds(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    // works for any three vertices in a row
    VertexOutput output;
    uint corner = vertex % 3;
    output.uv = float2((corner << 1) & 2, corner & 2);
    output.position = float4(output.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    output.number = uint2(vertex / 3, PICK(instance, instance + 9));
    return output;
}

// one colour per pixel along the row
[shader("fragment")]
float4 showColor(VertexOutput input) : SV_Target
{
    uint2 at = uint2(input.position.xy);
    float4 color;
    for (uint i = 0; i < 4; ++i) color[i] = readFloat((at.y * 8 + at.x) * 4 + i);
    return PICK(color, color.bgra);
}
