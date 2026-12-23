// four squares of waves, from big slow ones down to ripples, which each repeat for ever
public static const uint kSize = 256;  // texels along each side of a square
public static const uint kCascades = 4;
public static const uint kTexels = kSize * kSize;
public static const float kPi = 3.14159265;
// in metres, and they don't divide into each other, so the repeats never line up
public static const float kLengths[kCascades] = { 797.0, 167.0, 37.0, 7.9 };

// time and angles are in steps of this many to a turn, so the sea loops every 273 seconds
public static const uint kTurn = 16384;

// foam lasts this many steps, and each is this many frames
public static const uint kFoamSteps = 64;
public static const uint kFoamStepFrames = 4;
// only the big waves break
public static const uint kFoamCascades = 2;

public uint texelIndex(uint2 at)
{
    return at.y * kSize + at.x;
}

public float2 complexMultiply(float2 a, float2 b)
{
    return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

// how much the water is squeezed sideways, where 1 is not at all and below 0 it folds over
public float squeeze(float xx, float zz, float xz, float choppiness)
{
    return (1 + choppiness * xx) * (1 + choppiness * zz) - choppiness * choppiness * xz * xz;
}

public float foamFrom(float squeezed, float amount)
{
    return saturate((amount - squeezed) * 2.5);
}
