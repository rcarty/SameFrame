struct Plain
{
    float3 position;
    bool isLit;
};

struct Material
{
    Texture2D.Handle texture;
    float3 color;
    bool isLit;
    bool isSolid;
};

struct Settings
{
    StructuredBuffer<Plain> plain;
    StructuredBuffer<Material> materials;
    RWStructuredBuffer<uint> output;
};

ParameterBlock<Settings> settings;

[shader("compute")]
[numthreads(1, 1, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    const Plain plain = settings.plain[id.x];
    const Material material = settings.materials[id.x];
    settings.output[0] = uint(plain.isLit) + uint(material.isLit) + uint(material.isSolid) +
        uint(material.texture.Load(int3(0)).x);
}
