#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "../test_adapter.h"
#include "backend.h"
#include "gpu_sort.h"
#include "sort_cases.h"
#include "sort_harness.h"

namespace sf = sameframe;

namespace {

constexpr int kSkipped = 77;
constexpr uint32_t kGuardWords = 64;
constexpr uint32_t kPoison = 0xdeadbeef;
constexpr size_t kMaxRepeated = 8192;

void onLog(sf::LogLevel level, const char* message, void* user) {
    std::fprintf(stderr, "%s\n", message);
    if (level == sf::LogLevel::Error) ++*static_cast<int*>(user);
}

// puts words at the start of a buffer, and fills the rest and a guard with poison
sf::Result fill(sf::Device& device, sf::BufferHandle buffer, uint32_t size,
                std::vector<uint32_t> words) {
    words.resize(size_t{size} + kGuardWords, kPoison);
    return upload(device, buffer, words);
}

sf::Result submitSort(sf::Device& device, const SortJob& job, int times) {
    sf::Result result = device.beginFrame();
    if (result != sf::Result::Ok) return result;
    sf::CommandList* cmd = device.beginCommands("sort");
    result = cmd ? sf::Result::Ok : sf::Result::OutOfMemory;
    sf::Access before = sf::Access::CopyWrite;
    for (int i = 0; i < times && result == sf::Result::Ok; ++i) {
        result = job.record(*cmd, before);
        before = sf::Access::ComputeWrite;
    }
    if (cmd) {
        sf::CommandList* const lists[] = {cmd};
        const sf::Result submitted = device.submit(lists);
        if (result == sf::Result::Ok) result = submitted;
    }
    device.endFrame();
    return result;
}

// 16M values need 65,536 groups, one more than fits in a row
bool splitsEvenly() {
    sf::SortPlan plan;
    return sf::planScan(1u << 24, &plan) && plan.steps[0].groupsX == 32768 &&
           plan.steps[0].groupsY == 2;
}

bool startsWith(const std::vector<uint32_t>& words, const std::vector<uint32_t>& expected) {
    return words.size() >= expected.size() &&
           std::equal(expected.begin(), expected.end(), words.begin());
}

bool checkBuffers(sf::Device& device, const sf::SortCase& test, const SortJob& job) {
    const std::vector<uint32_t>& sizes = test.plan.bufferSizes;
    for (uint32_t i = 0; i < sizes.size(); ++i) {
        if (sizes[i] == 0) continue;
        std::vector<uint32_t> words;
        const sf::Access before = i == sf::kSortKeys || i == sf::kSortValues
                                      ? sf::Access::ComputeWrite
                                      : sf::Access::None;
        const size_t size = size_t{sizes[i]} + kGuardWords;
        if (download(device, job.buffer(i), before, size, &words) != sf::Result::Ok) return false;
        // nothing may write past the end
        if (std::any_of(words.end() - kGuardWords, words.end(),
                        [](uint32_t word) { return word != kPoison; })) {
            return false;
        }
        if (i == sf::kSortKeys && !startsWith(words, test.expectedKeys)) return false;
        if (i == sf::kSortValues && !startsWith(words, test.expectedValues)) return false;
        const bool isTotal = test.isScan && i + 1 == sizes.size();
        if (isTotal && words[0] != test.expectedTotal) return false;
    }
    return true;
}

bool runCase(sf::Device& device, const GpuSort& sort, const sf::SortCase& test, int times) {
    SortBuffers buffers;
    sf::BufferHandle* const handles[] = {&buffers.keys, &buffers.tempKeys, &buffers.values,
                                         &buffers.tempValues};
    const std::vector<uint32_t>* const contents[] = {&test.keys, nullptr, &test.values, nullptr};
    sf::Result result = sf::Result::Ok;
    sf::SortPlan guarded = test.plan;
    for (uint32_t i = 0; i < guarded.bufferSizes.size(); ++i) {
        const uint32_t size = test.plan.bufferSizes[i];
        guarded.bufferSizes[i] = size == 0 ? 0 : size + kGuardWords;
        if (i >= sf::kSortScratch || size == 0 || result != sf::Result::Ok) continue;
        result = createStorageBuffer(device, "sort buffer", guarded.bufferSizes[i], handles[i]);
        if (result != sf::Result::Ok) continue;
        result =
            fill(device, *handles[i], size, contents[i] ? *contents[i] : std::vector<uint32_t>());
    }
    SortJob job;
    if (result == sf::Result::Ok) result = job.init(device, sort, guarded, buffers);
    for (uint32_t i = sf::kSortScratch; i < guarded.bufferSizes.size(); ++i) {
        if (result == sf::Result::Ok) {
            result = fill(device, job.buffer(i), test.plan.bufferSizes[i], {});
        }
    }
    if (result == sf::Result::Ok) result = submitSort(device, job, times);
    const bool ok = result == sf::Result::Ok && checkBuffers(device, test, job);
    device.waitIdle();
    job.shutdown(device);
    for (const sf::BufferHandle* handle : handles) device.destroy(*handle);
    return ok;
}

}

int main(int argc, char** argv) {
    sf::DeviceDesc desc;
    if (argc != 3 || !parseBackend(argv[2], &desc.backend)) return 2;
    std::vector<sf::SortCase> cases = sf::makeSortCases();
    if (cases.empty()) return 1;
    if (!splitsEvenly()) {
        std::printf("a 16M prefix sum runs more groups than it needs\n");
        return 1;
    }

    int errors = 0;
    desc.log = onLog;
    desc.adapterName = testAdapter();
    desc.logUser = &errors;
    sf::Result created = sf::Result::NotReady;
    sf::Device* device = createDeviceNow(desc, &created);
    if (created == sf::Result::Unsupported) return kSkipped;
    if (!device) return 1;
    std::printf("%s on %s\n", backendName(desc.backend), device->caps().adapterName);

    int failed = 0;
    GpuSort sort;
    if (sort.init(*device, argv[1]) == sf::Result::Ok) {
        for (const sf::SortCase& test : cases) {
            bool ok = runCase(*device, sort, test, 1);
            // checks that a job can follow itself
            if (!test.isScan && test.keys.size() <= kMaxRepeated) {
                ok = runCase(*device, sort, test, 2) && ok;
            }
            std::printf("%s  %s\n", ok ? "ok  " : "FAIL", test.name.c_str());
            failed += ok ? 0 : 1;
        }
    } else {
        std::printf("can't create the pipelines\n");
        ++failed;
    }
    sort.shutdown(*device);
    sf::destroyDevice(device);
    std::printf("%d of %d failed, %d errors logged\n", failed, static_cast<int>(cases.size()),
                errors);
    return failed == 0 && errors == 0 ? 0 : 1;
}
