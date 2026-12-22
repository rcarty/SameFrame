#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "backend.h"
#include "gpu_sort.h"
#include "sort_cases.h"
#include "sort_harness.h"

namespace sf = sameframe;

namespace {

constexpr uint32_t kSizes[] = {1u << 16, 1u << 20, 1u << 22, 1u << 24};
constexpr uint32_t kSeed = 987654321;  // the same keys as rc-gpu-sort
constexpr double kFailed = -1.0;

struct Options {
    std::string shaders;
    uint32_t runs = 30;
    uint32_t warmupMs = 1000;
    uint32_t maxKeys = 1u << 24;
};

struct Algorithm {
    const char* name;
    bool isScan;
    bool (*plan)(uint32_t count, sf::SortPlan* out);
};

constexpr Algorithm kAlgorithms[] = {
    {"radix", false,
     [](uint32_t count, sf::SortPlan* out) { return sf::planRadixSort(count, false, 32, out); }},
    {"bitonic", false, sf::planBitonicSort},
    {"prefix sum", true, sf::planScan},
};

struct Row {
    std::string name;
    std::vector<double> milliseconds;  // one per backend
};

void onLog(sf::LogLevel level, const char* message, void*) {
    if (level == sf::LogLevel::Error) std::fprintf(stderr, "%s\n", message);
}

void onTimes(sf::Result result, const void* data, uint64_t size, void* user) {
    if (result != sf::Result::Ok) return;
    auto* out = static_cast<std::vector<uint64_t>*>(user);
    out->resize(size / sizeof(uint64_t));
    std::memcpy(out->data(), data, size);
}

std::vector<uint32_t> expectedResult(const std::vector<uint32_t>& input, bool isScan) {
    std::vector<uint32_t> expected = input;
    if (!isScan) {
        std::sort(expected.begin(), expected.end());
        return expected;
    }
    uint32_t sum = 0;
    for (uint32_t& value : expected) {
        const uint32_t next = sum + value;
        value = sum;
        sum = next;
    }
    return expected;
}

// every run starts from the same input
sf::Result submitRun(sf::Device& device, const SortJob& job, sf::BufferHandle input,
                     sf::BufferHandle keys, uint64_t bytes, const sf::PassTimestamps& timestamps) {
    sf::Result result = device.beginFrame();
    if (result != sf::Result::Ok) return result;
    sf::CommandList* cmd = device.beginCommands("benchmark");
    if (cmd) {
        const sf::BufferBarrier toCopy[] = {{input, sf::Access::CopyWrite, sf::Access::CopyRead},
                                            {keys, sf::Access::None, sf::Access::CopyWrite}};
        cmd->barrier(toCopy, {});
        cmd->copyBuffer(keys, 0, input, 0, bytes);
        result = job.record(*cmd, sf::Access::CopyWrite, timestamps);
        sf::CommandList* const lists[] = {cmd};
        const sf::Result submitted = device.submit(lists);
        if (result == sf::Result::Ok) result = submitted;
    } else {
        result = sf::Result::OutOfMemory;
    }
    device.endFrame();
    return result;
}

// the timed runs follow the warm-up without a gap, so the GPU can't clock down again
sf::Result submitRuns(sf::Device& device, const SortJob& job, sf::BufferHandle input,
                      sf::BufferHandle keys, uint64_t bytes, const Options& options,
                      sf::TimestampHeapHandle heap) {
    using Clock = std::chrono::steady_clock;
    const Clock::time_point end = Clock::now() + std::chrono::milliseconds(options.warmupMs);
    sf::Result result = sf::Result::Ok;
    do {
        result = submitRun(device, job, input, keys, bytes, {});
    } while (result == sf::Result::Ok && Clock::now() < end);
    for (uint32_t run = 0; run < options.runs && result == sf::Result::Ok; ++run) {
        result = submitRun(device, job, input, keys, bytes, {heap, run * 2, run * 2 + 1});
    }
    return result;
}

double medianMilliseconds(const std::vector<uint64_t>& times) {
    std::vector<uint64_t> spans;
    for (size_t i = 0; i + 1 < times.size(); i += 2) {
        spans.push_back(times[i + 1] - times[i]);
    }
    if (spans.empty()) return kFailed;
    const auto middle = spans.begin() + static_cast<std::ptrdiff_t>(spans.size() / 2);
    std::nth_element(spans.begin(), middle, spans.end());
    return static_cast<double>(*middle) / 1e6;
}

double measure(sf::Device& device, const GpuSort& sort, const Algorithm& algorithm,
               const std::vector<uint32_t>& input, const Options& options) {
    const auto count = static_cast<uint32_t>(input.size());
    sf::SortPlan plan;
    if (!algorithm.plan(count, &plan)) return kFailed;

    sf::BufferHandle source;
    SortBuffers buffers;
    SortJob job;
    sf::TimestampHeapHandle heap;
    std::vector<uint64_t> times;
    std::vector<uint32_t> output;
    sf::Result result = createStorageBuffer(device, "input", count, &source);
    if (result == sf::Result::Ok) {
        result = createStorageBuffer(device, "keys", count, &buffers.keys);
    }
    if (result == sf::Result::Ok) {
        result = createStorageBuffer(device, "temporary keys", count, &buffers.tempKeys);
    }
    if (result == sf::Result::Ok) result = device.createTimestampHeap(options.runs * 2, &heap);
    if (result == sf::Result::Ok) result = job.init(device, sort, plan, buffers);
    if (result == sf::Result::Ok) result = upload(device, source, input);
    if (result == sf::Result::Ok) {
        result = submitRuns(device, job, source, buffers.keys, input.size() * sizeof(uint32_t),
                            options, heap);
    }
    if (result == sf::Result::Ok) {
        result = device.readTimestamps(heap, 0, options.runs * 2, onTimes, &times);
    }
    if (result == sf::Result::Ok) {
        result = download(device, buffers.keys, sf::Access::ComputeWrite, count, &output);
    }
    device.waitIdle();
    job.shutdown(device);
    device.destroy(heap);
    device.destroy(source);
    device.destroy(buffers.keys);
    device.destroy(buffers.tempKeys);
    if (result != sf::Result::Ok) return kFailed;
    if (output != expectedResult(input, algorithm.isScan)) {
        std::fprintf(stderr, "%s of %u gave the wrong answer\n", algorithm.name, count);
        return kFailed;
    }
    return medianMilliseconds(times);
}

bool parseOptions(int argc, char** argv, Options* out) {
    if (argc < 2 || argc % 2 != 0) return false;
    out->shaders = argv[1];
    for (int i = 2; i < argc; i += 2) {
        const auto value = static_cast<uint32_t>(std::strtoul(argv[i + 1], nullptr, 10));
        if (value == 0) return false;
        if (std::strcmp(argv[i], "--runs") == 0) {
            out->runs = value;
        } else if (std::strcmp(argv[i], "--warmup-ms") == 0) {
            out->warmupMs = value;
        } else if (std::strcmp(argv[i], "--max-keys") == 0) {
            out->maxKeys = value;
        } else {
            return false;
        }
    }
    return true;
}

void printTable(const std::vector<std::string>& backends, const std::vector<Row>& rows) {
    std::printf("\n%-24s", "median ms");
    for (const std::string& backend : backends) std::printf("%10s", backend.c_str());
    std::printf("\n");
    for (const Row& row : rows) {
        std::printf("%-24s", row.name.c_str());
        for (const double time : row.milliseconds) {
            if (time < 0.0) {
                std::printf("%10s", "failed");
            } else {
                std::printf("%10.3f", time);
            }
        }
        std::printf("\n");
    }
}

}

int main(int argc, char** argv) {
    Options options;
    if (!parseOptions(argc, argv, &options)) {
        std::fprintf(stderr,
                     "usage: gpu_sort_bench <shader folder> [--runs n] [--warmup-ms n] "
                     "[--max-keys n]\n");
        return 2;
    }
    std::vector<std::vector<uint32_t>> inputs;
    std::vector<Row> rows;
    for (const uint32_t size : kSizes) {
        if (size > options.maxKeys) continue;
        inputs.push_back(sf::randomKeys(size, kSeed));
        for (const Algorithm& algorithm : kAlgorithms) {
            rows.push_back({std::string(algorithm.name) + " " + std::to_string(size), {}});
        }
    }

    std::vector<std::string> backends;
    // one device at a time, as they share the GPU
    for (const sf::Backend backend : sf::compiledBackends()) {
        sf::DeviceDesc desc;
        desc.backend = backend;
        desc.rhiValidation = false;
        desc.nativeValidation = false;
        desc.log = onLog;
        sf::Result created = sf::Result::NotReady;
        sf::Device* device = createDeviceNow(desc, &created);
        if (!device) {
            std::printf("%s isn't available\n", backendName(backend));
            continue;
        }
        std::printf("%s on %s\n", backendName(backend), device->caps().adapterName);
        backends.emplace_back(backendName(backend));
        GpuSort sort;
        const bool ready = sf::hasAny(device->caps().features, sf::Feature::Timestamps) &&
                           sort.init(*device, options.shaders) == sf::Result::Ok;
        size_t row = 0;
        for (const std::vector<uint32_t>& input : inputs) {
            for (const Algorithm& algorithm : kAlgorithms) {
                const double time =
                    ready ? measure(*device, sort, algorithm, input, options) : kFailed;
                rows[row++].milliseconds.push_back(time);
            }
        }
        sort.shutdown(*device);
        sf::destroyDevice(device);
    }

    printTable(backends, rows);
    const bool failed = std::any_of(rows.begin(), rows.end(), [](const Row& row) {
        return std::any_of(row.milliseconds.begin(), row.milliseconds.end(),
                           [](double time) { return time < 0.0; });
    });
    return failed || backends.empty() ? 1 : 0;
}
