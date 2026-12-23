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

// a heading for this value and the ones after it
[__AttributeUsage(_AttributeTargets.Var)]
public struct GroupAttribute
{
    string name;
};
