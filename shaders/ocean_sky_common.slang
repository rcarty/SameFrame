// half the sky, as the other half is its mirror image, with more detail near the horizon
public static const uint kSkyWidth = 192;
public static const uint kSkyHeight = 128;

public struct SkyLight
{
    public float4 sun;  // on a surface facing it
    public float4 sky;  // on the ground, from the whole sky
};
