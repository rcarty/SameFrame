// turns things around an axis at a steady speed
static const float kTau = 6.2831853;

struct Spin
{
    float3 axis;
    float angle;

    // the axis is packed as an octahedron
    __init(float2 packedAxis, float turn, float turnsPerSecond, float seconds)
    {
        axis = unpackDirection(packedAxis);
        angle = frac(turn + turnsPerSecond * seconds) * kTau;
    }

    float3 apply(float3 v)
    {
        float c = cos(angle);
        return v * c + cross(axis, v) * sin(angle) + axis * dot(axis, v) * (1 - c);
    }
};

float3 unpackDirection(float2 packed)
{
    float3 v = float3(packed, 1 - abs(packed.x) - abs(packed.y));
    float under = max(-v.z, 0);
    v.x += v.x < 0 ? under : -under;
    v.y += v.y < 0 ? under : -under;
    return normalize(v);
}
