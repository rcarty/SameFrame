#include "sort_cases.h"

#include <algorithm>
#include <cstdio>
#include <numeric>
#include <utility>

namespace sameframe {
namespace {

using Words = std::vector<uint32_t>;

// xorshift32, the same keys as rc-gpu-sort
Words randomKeys(uint32_t count, uint32_t seed, uint32_t mask = 0xffffffff) {
    Words keys(count);
    uint32_t x = seed;
    for (uint32_t& key : keys) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        key = x & mask;
    }
    return keys;
}

Words steppedKeys(uint32_t count, uint32_t first, uint32_t step) {
    Words keys(count);
    for (uint32_t i = 0; i < count; i++) {
        keys[i] = first + i * step;
    }
    return keys;
}

// FNV-1a over whole words
uint32_t hashWords(const Words& words) {
    uint32_t hash = 2166136261u;
    for (uint32_t word : words) {
        hash = (hash ^ word) * 16777619u;
    }
    return hash;
}

struct KeySet {
    const char* name;
    Words keys;
    uint32_t sortedHash;  // worked out separately in Python
};

std::vector<KeySet> makeKeySets() {
    return {
        {"1 key", {7}, 0x020c5866},
        {"8 mixed keys", {5, 0xffffffff, 0, 0x80000000, 5, 0x7fffffff, 1, 0}, 0xfa01110e},
        {"1,000 random", randomKeys(1000, 1), 0xfd990485},
        {"1,023 random", randomKeys(1023, 2), 0xb7de53b6},
        {"1,024 random", randomKeys(1024, 3), 0xc38ecc99},
        {"1,025 random", randomKeys(1025, 4), 0x7d5763fd},
        {"512 random", randomKeys(512, 5), 0x33784f12},
        {"65,536 random", randomKeys(65536, 12345), 0x91abd5c7},
        {"100,003 random", randomKeys(100003, 7), 0xcc657e70},
        {"1,048,576 random", randomKeys(1048576, 987654321), 0xbbcec4d0},
        {"4,096 equal", Words(4096, 42), 0x65641dc5},
        {"4,096 of the largest key", Words(4096, 0xffffffff), 0x20b6cdc5},
        {"8,192 already sorted", steppedKeys(8192, 0, 3), 0xb93dddc5},
        {"8,192 reversed", steppedKeys(8192, 0xffffffff, 0u - 5), 0xc06cbdc5},
        {"20,000 with 8 distinct", randomKeys(20000, 3, 7), 0xf7063a62},
    };
}

SortCase makeScanCase(uint32_t count) {
    SortCase scan;
    scan.name = "scan: " + std::to_string(count);
    scan.isScan = true;
    planScan(count, &scan.plan);
    scan.keys.resize(count);
    scan.expectedKeys.resize(count);
    for (uint32_t i = 0; i < count; i++) {
        scan.keys[i] = (i * 2654435761u) >> 8;
        scan.expectedKeys[i] = scan.expectedTotal;
        scan.expectedTotal += scan.keys[i];
    }
    return scan;
}

SortCase makeKeyValueCase(uint32_t count, uint32_t mask, uint32_t keyBits) {
    SortCase sort;
    sort.name =
        "radix key-value: " + std::to_string(count) + ", " + std::to_string(keyBits) + " bits";
    planRadixSort(count, true, keyBits, &sort.plan);
    sort.keys = randomKeys(count, 99, mask);
    sort.values = steppedKeys(count, 0, 1);
    sort.expectedValues = sort.values;
    std::stable_sort(sort.expectedValues.begin(), sort.expectedValues.end(),
                     [&](uint32_t a, uint32_t b) { return sort.keys[a] < sort.keys[b]; });
    for (uint32_t index : sort.expectedValues) {
        sort.expectedKeys.push_back(sort.keys[index]);
    }
    return sort;
}

}

std::vector<SortCase> makeSortCases() {
    std::vector<SortCase> cases;
    bool ok = true;
    for (KeySet& set : makeKeySets()) {
        SortCase sort;
        sort.keys = std::move(set.keys);
        sort.expectedKeys = sort.keys;
        std::sort(sort.expectedKeys.begin(), sort.expectedKeys.end());
        const uint32_t hash = hashWords(sort.expectedKeys);
        if (hash != set.sortedHash) {
            std::printf("%s: sorted hash is 0x%08x, not 0x%08x\n", set.name, hash, set.sortedHash);
            ok = false;
        }

        const auto count = static_cast<uint32_t>(sort.keys.size());
        sort.name = std::string("radix: ") + set.name;
        planRadixSort(count, false, 32, &sort.plan);
        cases.push_back(sort);
        if (planBitonicSort(count, &sort.plan)) {
            sort.name = std::string("bitonic: ") + set.name;
            cases.push_back(std::move(sort));
        }
    }

    // each value is its key's old index, so an unstable pass shows up
    cases.push_back(makeKeyValueCase(5000, 0xffff, 16));
    cases.push_back(makeKeyValueCase(150000, 0xffff, 16));
    cases.push_back(makeKeyValueCase(150000, 0xf000000f, 32));

    // either side of each level, and the last needs a 2D dispatch
    for (uint32_t count : {1u, 255u, 256u, 257u, 65536u, 65537u, 1000003u, 17000000u}) {
        cases.push_back(makeScanCase(count));
    }
    return ok ? cases : std::vector<SortCase>();
}

}
