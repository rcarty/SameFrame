// matches MaterialConstants in gltf_demo.cpp
public struct MaterialConstants
{
    public float4 baseColor;
    public float4 emissive;
    public float metallic;
    public float roughness;
    public float normalScale;
    public float occlusionStrength;
    public float alphaCutoff;
    public uint isBlended;
};

// a world matrix as rows, as browsers don't allow an array in push constants
public struct WorldRows
{
    public float4 x;
    public float4 y;
    public float4 z;
};
