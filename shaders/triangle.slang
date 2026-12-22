struct VertexOutput
{
    float4 position : SV_Position;
    float3 color : COLOR;
};

[shader("vertex")]
VertexOutput vertexMain(uint id : SV_VertexID)
{
    static const float2 positions[] = { float2(0, 0.6), float2(-0.6, -0.6), float2(0.6, -0.6) };
    static const float3 colors[] = { float3(1, 0, 0), float3(0, 1, 0), float3(0, 0, 1) };
    VertexOutput output;
    output.position = float4(positions[id], 0, 1);
    output.color = colors[id];
    return output;
}

[shader("fragment")]
float4 fragmentMain(VertexOutput input) : SV_Target
{
    return float4(input.color, 1);
}
