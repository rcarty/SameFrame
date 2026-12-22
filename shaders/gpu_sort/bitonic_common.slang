static const uint kThreads = 256;
static const uint kTileSize = 2 * kThreads;

struct BitonicConstants {
    uint count;
    uint groupsPerRow;
    uint mergeSize;  // 0 sorts each tile from scratch
    uint stride;
};

struct BitonicParams {
    ConstantBuffer<BitonicConstants> constants;
    RWStructuredBuffer<uint> keys;
};
ParameterBlock<BitonicParams> params;

uint leftOfPair(uint pair, uint stride) {
    return 2 * stride * (pair / stride) + pair % stride;
}
