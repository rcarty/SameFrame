static const uint kThreads = 256;
static const uint kRounds = 4;
static const uint kTileSize = kThreads * kRounds;
static const uint kDigits = 16;

struct RadixConstants {
    uint count;
    uint shift;
    uint tileCount;
    uint pad;
};

uint digitOf(uint key, uint shift) {
    return (key >> shift) & (kDigits - 1);
}
