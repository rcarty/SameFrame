static const float3x3 kIdentity = float3x3(1, 0, 0, 0, 1, 0, 0, 0, 1);

float3x3 diagonal(float3 v)
{
    return float3x3(v.x, 0, 0, 0, v.y, 0, 0, 0, v.z);
}

// f = u * diagonal(s) * vt, where u and vt are rotations and s.z is negative if f is inverted
struct Svd
{
    float3x3 u;
    float3 s;
    float3x3 vt;
};

// one Jacobi rotation, which zeroes a[p][q]
void jacobi(inout float3x3 a, inout float3x3 vt, int p, int q)
{
    float apq = a[p][q];
    if (abs(apq) < 1e-12) return;
    float theta = (a[q][q] - a[p][p]) / (2.0 * apq);
    float t = 1.0 / (abs(theta) + sqrt(theta * theta + 1.0));
    if (theta < 0.0) t = -t;
    float c = 1.0 / sqrt(t * t + 1.0);
    float s = t * c;
    float3x3 rotation = kIdentity;
    rotation[p][p] = c;
    rotation[q][q] = c;
    rotation[p][q] = s;
    rotation[q][p] = -s;
    float3x3 rotationT = transpose(rotation);
    a = mul(mul(rotationT, a), rotation);
    vt = mul(rotationT, vt);
}

Svd svd(float3x3 f)
{
    float3x3 a = mul(transpose(f), f);
    float3x3 vt = kIdentity;
    for (int i = 0; i < 5; ++i)
    {
        jacobi(a, vt, 0, 1);
        jacobi(a, vt, 0, 2);
        jacobi(a, vt, 1, 2);
    }

    // largest first
    float3 e = float3(a[0][0], a[1][1], a[2][2]);
    float3 v0 = vt[0];
    float3 v1 = vt[1];
    float3 v2 = vt[2];
    float3 swap;
    if (e.x < e.y)
    {
        e = e.yxz;
        swap = v0;
        v0 = v1;
        v1 = swap;
    }
    if (e.x < e.z)
    {
        e = e.zyx;
        swap = v0;
        v0 = v2;
        v2 = swap;
    }
    if (e.y < e.z)
    {
        swap = v1;
        v1 = v2;
        v2 = swap;
    }
    if (dot(cross(v0, v1), v2) < 0.0) v2 = -v2;

    float3 fv0 = mul(f, v0);
    float3 fv1 = mul(f, v1);
    float length0 = length(fv0);
    float3 u0 = length0 < 1e-6 ? float3(1, 0, 0) : fv0 / max(length0, 1e-6);
    float3 u1 = fv1 - dot(fv1, u0) * u0;
    float length1 = length(u1);
    if (length1 < 1e-6)
    {
        u1 = normalize(cross(u0, abs(u0.x) > 0.9 ? float3(0, 1, 0) : float3(1, 0, 0)));
    }
    else
    {
        u1 /= length1;
    }
    float3 u2 = cross(u0, u1);

    Svd result;
    result.u = transpose(float3x3(u0, u1, u2));
    result.s = float3(dot(u0, fv0), dot(u1, fv1), dot(u2, mul(f, v2)));
    result.vt = float3x3(v0, v1, v2);
    return result;
}
