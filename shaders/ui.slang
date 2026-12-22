// sets up the slider for a value in a params buffer
[__AttributeUsage(_AttributeTargets.Var)]
public struct RangeAttribute
{
    float min;
    float max;
    float value;
};

[__AttributeUsage(_AttributeTargets.Var)]
public struct ColorAttribute
{
    float r;
    float g;
    float b;
};
