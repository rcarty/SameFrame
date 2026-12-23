// a float4x4 for push constants, where browsers don't allow the array that Slang turns it into
public struct PushMatrix
{
    float4 column0;
    float4 column1;
    float4 column2;
    float4 column3;

    // inline, or Slang passes a pointer that browsers reject
    [ForceInline]
    public float4 transform(float4 v)
    {
        return column0 * v.x + column1 * v.y + column2 * v.z + column3 * v.w;
    }
};
