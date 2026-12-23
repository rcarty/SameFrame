#include <algorithm>

#include "strict/tests.h"
#include "strict/values.h"

namespace sf = sameframe;

namespace {

constexpr const char* kFile = "strict_memory";
constexpr size_t kThreads = 64;
constexpr uint32_t kGroups = 16;
constexpr size_t kCount = kThreads * kGroups;

void atomics(Gpu& gpu, Check& check) {
    Compute job;
    job.file = kFile;
    job.steps = {{"atomics", kGroups}};
    job.input = testIntegers(kCount);
    job.counters[1] = UINT32_MAX;
    job.counters[5] = UINT32_MAX;
    job.outputWords = kCount;
    Words expected = job.counters;
    for (uint32_t i = 0; i < kCount; ++i) {
        const uint32_t value = job.input[i];
        expected[0] += value;
        expected[1] = std::min(expected[1], value);
        expected[2] = std::max(expected[2], value);
        expected[3] ^= value;
        expected[4] |= value & 0x0f0ff0f0;
        expected[5] &= value | 0xf0f00f0f;
        expected[6 + (i & 7)] -= i;
    }
    expected[14] = kCount;
    Words tickets = gpu.run(job);
    const char* const names[] = {"add", "min", "max", "xor", "or", "and"};
    for (size_t i = 0; i < 15; ++i) {
        const char* name = i < 6 ? names[i] : i < 14 ? "sub" : "tickets";
        check.exact(name, i, gpu.counters()[i], expected[i]);
    }
    // every thread gets its own ticket
    std::sort(tickets.begin(), tickets.end());
    for (uint32_t i = 0; i < kCount; ++i) check.exact("ticket", i, tickets[i], i);
}

void compareExchange(Gpu& gpu, Check& check) {
    gpu.run(kFile, "compareExchange", Words(1), 1, kGroups);
    check.exact("total", 0, gpu.counters()[0], kCount * (kCount + 1) / 2);
}

void atomicOrder(Gpu& gpu, Check& check) {
    const Words out = gpu.run(kFile, "atomicOrder", Words(1), kCount * 4, kGroups);
    for (size_t i = 0; i < kCount; ++i) {
        const uint32_t* got = &out[i * 4];
        // one thread never sees a counter go back
        check.that("counter went back", i, got[0] < got[1] && got[1] <= got[2] && got[2] < got[3]);
    }
    check.exact("total", 0, gpu.counters()[0], kCount * 2);
}

void memoryOrder(Gpu& gpu, Check& check) {
    const Words out = gpu.run(kFile, "memoryOrder", Words(1), kCount * 2, kGroups);
    Words values(kThreads);
    for (uint32_t round = 0; round < 8; ++round) {
        Words next(kThreads);
        for (uint32_t i = 0; i < kThreads; ++i) {
            const uint32_t message = values[i ^ (1u << (round % 6))] + round;
            next[i] = (message * 4) ^ i;
        }
        values = next;
    }
    for (size_t i = 0; i < kCount; ++i) check.exact("message", i, out[i], values[i % kThreads]);
}

void groupSort(Gpu& gpu, Check& check) {
    const Words input = testIntegers(kCount);
    const Words out = gpu.run(kFile, "groupSort", input, kCount, kGroups);
    Words sorted = input;
    for (size_t first = 0; first < kCount; first += kThreads) {
        std::sort(&sorted[first], &sorted[first] + kThreads);
    }
    for (size_t i = 0; i < kCount; ++i) check.exact("sorted", i, out[i], sorted[i]);
}

void prefixSum(Gpu& gpu, Check& check) {
    const Words input = testIntegers(kCount);
    const Words out = gpu.run(kFile, "prefixSum", input, kCount, kGroups);
    uint32_t sum = 0;
    for (size_t i = 0; i < kCount; ++i) {
        if (i % kThreads == 0) sum = 0;
        check.exact("sum", i, out[i], sum);
        sum += input[i];
    }
}

void readBeforeLoop(Gpu& gpu, Check& check) {
    const Words input = testIntegers(kCount);
    const Words out = gpu.run(kFile, "readBeforeLoop", input, kCount * 4, kGroups);
    for (uint32_t i = 0; i < kCount; ++i) {
        const uint32_t* got = &out[size_t{i} * 4];
        check.exact("from a buffer", i, got[0], input[i] + 3);
        check.exact("from the group", i, got[1], (i + 5) * 4);
        check.exact("array copy", i, got[2], i % 4 == 0 ? 7 : i);
        check.exact("array end", i, got[3], 1);
    }
}

void continueInSwitch(Gpu& gpu, Check& check) {
    const Words input = testIntegers(kCount);
    const Words out = gpu.run(kFile, "continueInSwitch", input, kCount, kGroups);
    for (size_t thread = 0; thread < kCount; ++thread) {
        uint32_t found = 0;
        for (uint32_t i = 0; i < 4; ++i) {
            if ((input[thread] >> (i * 8) & 3) != 1) found = found * 3 + i;
        }
        check.exact("found", thread, out[thread], found);
    }
}

// each dispatch needs the last one's answer
void dispatchChain(Gpu& gpu, Check& check) {
    constexpr uint32_t kLinks = 6;
    Compute job;
    job.file = kFile;
    job.outputWords = kCount * 2;
    for (uint32_t i = 0; i < kLinks; ++i) {
        job.steps.push_back({"copyLink", kGroups});
        job.steps.push_back({"addLink", kGroups});
    }
    const Words out = gpu.run(job);
    Words values(kCount);
    for (uint32_t link = 0; link < kLinks; ++link) {
        const Words last = values;
        for (uint32_t i = 0; i < kCount; ++i) {
            values[i] = last[i] * 3 + last[(i + kCount / 2) % kCount] + i;
        }
    }
    for (size_t i = 0; i < kCount; ++i) check.exact("value", i, out[i], values[i]);
}

void indirectDispatch(Gpu& gpu, Check& check) {
    constexpr uint32_t kAskedFor = 3;
    Compute job;
    job.file = kFile;
    job.steps = {{"chooseGroups"}, {"countThreads", 0, true}};
    job.input = {kAskedFor};
    job.outputWords = kThreads * 8;
    const Words out = gpu.run(job);
    for (uint32_t i = 0; i < job.outputWords; ++i) {
        check.exact("thread", i, out[i], i < kAskedFor * kThreads ? i + 1 : 0);
    }
    check.exact("threads run", 0, gpu.counters()[3], kAskedFor * kThreads);
}

struct Lane {
    uint32_t first, index, count, sum, before, max, odds;
};

void waves(Gpu& gpu, Check& check) {
    if (!sf::hasAny(gpu.caps().features, sf::Feature::WaveOps)) {
        check.skip("no wave operations");
        return;
    }
    const Words input = testIntegers(kThreads * 4);
    const Words out = gpu.run("strict_waves", "waves", input, kThreads * 4 * 7, 4);
    const auto* lanes = reinterpret_cast<const Lane*>(out.data());
    uint32_t biggest = 0;
    for (uint32_t i = 0; i < kThreads * 4; ++i) {
        const Lane& lane = lanes[i];
        Lane expected = {lane.first, lane.index, lane.count, 0, 0, 0, 0};
        uint32_t members = 0;
        bool alone = true;
        for (uint32_t k = 0; k < kThreads * 4; ++k) {
            if (lanes[k].first != lane.first) continue;
            ++members;
            alone = alone && (k == i || lanes[k].index != lane.index);
            expected.sum += input[k];
            if (lanes[k].index < lane.index) expected.before += input[k];
            expected.max = std::max(expected.max, input[k]);
            expected.odds += input[k] & 1;
        }
        biggest = std::max(biggest, lane.count);
        check.that("lane index", i, alone && lane.index < lane.count && members <= lane.count);
        check.that("wave crosses groups", i, lane.first / kThreads == i / kThreads);
        check.exact("WaveActiveSum", i, lane.sum, expected.sum);
        check.exact("WavePrefixSum", i, lane.before, expected.before);
        check.exact("WaveActiveMax", i, lane.max, expected.max);
        check.exact("sum of odd numbers", i, lane.odds, expected.odds);
    }
    check.note("exact, " + std::to_string(biggest) + " lanes");
}

void waveBranch(Gpu& gpu, Check& check) {
    if (!sf::hasAny(gpu.caps().features, sf::Feature::WaveOps)) {
        check.skip("no wave operations");
        return;
    }
    if (gpu.caps().backend == sf::Backend::WebGPU) {
        check.skip("WebGPU refuses it");
        return;
    }
    const Words input = testIntegers(kThreads);
    const Words out = gpu.run("strict_wave_branch", "waveBranch", input, kThreads * 2);
    for (size_t i = 0; i < kThreads; ++i) {
        uint32_t sum = 0;
        for (size_t k = 1; k < kThreads; k += 2) {
            if (i % 2 != 0 && out[k * 2] == out[i * 2]) sum += input[k];
        }
        check.exact("WaveActiveSum", i, out[i * 2 + 1], sum);
    }
}

constexpr StrictTest kTests[] = {
    {"atomics", atomics},
    {"compare exchange", compareExchange},
    {"atomic order", atomicOrder},
    {"memory order", memoryOrder},
    {"sort in a group", groupSort},
    {"prefix sum", prefixSum},
    {"read before a loop", readBeforeLoop},
    {"continue in switch", continueInSwitch},
    {"dispatch barriers", dispatchChain},
    {"indirect dispatch", indirectDispatch},
    {"wave operations", waves},
    {"waves in a branch", waveBranch},
};

}

StrictTests memoryTests() { return kTests; }
