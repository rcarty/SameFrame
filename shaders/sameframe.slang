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
