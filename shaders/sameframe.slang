// what SameFrame can give your shader, if its ParameterBlock has a ConstantBuffer<Frame> called frame
public struct Frame
{
    public float2 resolution;  // in pixels
    public float time;         // in seconds, at 60 frames a second
    public uint number;
    public float4 cameraPosition;
    // the edges of the view are at 1 and -1 times these
    public float4 cameraRight;
    public float4 cameraUp;
    public float4 cameraForward;
};

// the direction from the camera through a point on the screen, such as SV_Position.xy
public float3 cameraRay(Frame frame, float2 pixel)
{
    float2 at = pixel / frame.resolution * 2.0 - 1.0;
    return normalize(frame.cameraForward.xyz + frame.cameraRight.xyz * at.x - frame.cameraUp.xyz * at.y);
}

// fills a Texture2D from a PNG or JPEG, or a StructuredBuffer from raw bytes
// the path starts from the shader's folder
[__AttributeUsage(_AttributeTargets.Var)]
public struct FileAttribute
{
    string path;
};

// how many items a RWStructuredBuffer has, and they're all 0 at the start of each frame
[__AttributeUsage(_AttributeTargets.Var)]
public struct CountAttribute
{
    int count;
};

// gives a RWStructuredBuffer one item for each pixel
[__AttributeUsage(_AttributeTargets.Var)]
public struct PerPixelAttribute
{
};

// samplers blend and repeat unless they have these
[__AttributeUsage(_AttributeTargets.Var)]
public struct NearestAttribute
{
};

[__AttributeUsage(_AttributeTargets.Var)]
public struct ClampAttribute
{
};

// how many threads a compute shader has in all, instead of one for each pixel
[__AttributeUsage(_AttributeTargets.Function)]
public struct RunAttribute
{
    int x;
    int y;
    int z;
};
