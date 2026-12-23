#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "backend.h"
#include "strict/runner.h"
#include "test_adapter.h"

namespace sf = sameframe;

namespace {

constexpr int kSkipped = 77;

struct Created {
    sf::Result result = sf::Result::NotReady;
    sf::Device* device = nullptr;
};

struct Column {
    std::string name;
    std::vector<std::string> cells;
};

struct Options {
    std::string shaders;
    std::string only;
    bool broken = false;
    std::vector<sf::Backend> backends;
};

void onLog(sf::LogLevel level, const char* message, void* user) {
    if (level != sf::LogLevel::Error) return;
    auto* first = static_cast<std::string*>(user);
    if (first->empty()) *first = message;
}

void onDevice(sf::Result result, sf::Device* device, void* user) {
    *static_cast<Created*>(user) = {result, device};
}

std::vector<StrictTest> pickTests(const std::string& only) {
    std::vector<StrictTest> tests;
    for (const StrictTest& test : strictTests()) {
        if (only.empty() || only == test.name) tests.push_back(test);
    }
    return tests;
}

// true if the test did what it should, which for a broken one is to fail
bool runTest(const StrictTest& test, Gpu& gpu, std::string& error, bool broken, std::string* cell) {
    const StrictResult result = runStrictTest(test, gpu, error);
    *cell = result.summary;
    if (broken && result.status != StrictStatus::Broken && result.status != StrictStatus::Skipped) {
        const bool caught = result.status == StrictStatus::Failed;
        *cell = caught ? "caught" : "NOT CAUGHT";
        return caught;
    }
    if (!result.problem.empty()) {
        std::fprintf(stderr, "%s: %s\n", test.name, result.problem.c_str());
    }
    return result.status == StrictStatus::Passed || result.status == StrictStatus::Skipped;
}

void printTable(const std::vector<StrictTest>& tests, const std::vector<Column>& columns) {
    std::printf("%-18s", "");
    for (const Column& column : columns) std::printf("  %-36s", column.name.c_str());
    for (size_t i = 0; i < tests.size(); ++i) {
        std::printf("\n%-18s", tests[i].name);
        for (const Column& column : columns) std::printf("  %-36s", column.cells[i].c_str());
    }
    std::printf("\n");
}

bool parse(int argc, char** argv, Options* out) {
    if (argc < 2) return false;
    out->shaders = argv[1];
    for (int i = 2; i < argc; ++i) {
        sf::Backend backend = sf::Backend::Vulkan;
        if (std::strcmp(argv[i], "--broken") == 0) {
            out->broken = true;
        } else if (std::strcmp(argv[i], "--only") == 0 && i + 1 < argc) {
            out->only = argv[++i];
        } else if (parseBackend(argv[i], &backend)) {
            out->backends.push_back(backend);
        } else {
            return false;
        }
    }
    if (out->backends.empty()) {
        for (const sf::Backend backend : sf::compiledBackends()) out->backends.push_back(backend);
    }
    return true;
}

}

int main(int argc, char** argv) {
    Options options;
    if (!parse(argc, argv, &options)) {
        std::fprintf(stderr, "strict_test <shader folder> [--broken] [--only name] [backend...]\n");
        return 2;
    }
    const std::vector<StrictTest> tests = pickTests(options.only);
    if (tests.empty()) {
        std::fprintf(stderr, "no test is called %s\n", options.only.c_str());
        return 2;
    }
    std::vector<Column> columns;
    bool ok = true;
    for (const sf::Backend backend : options.backends) {
        std::string error;
        Created created;
        sf::DeviceDesc desc;
        desc.backend = backend;
        desc.adapterName = testAdapter();
        desc.log = onLog;
        desc.logUser = &error;
        sf::createDevice(desc, onDevice, &created);
        if (created.result == sf::Result::Unsupported) continue;
        if (!created.device) {
            std::fprintf(stderr, "%s: %s\n", backendName(backend), error.c_str());
            return 1;
        }
        const auto start = std::chrono::steady_clock::now();
        std::printf("%s on %s\n", backendName(backend), created.device->caps().adapterName);
        Column& column = columns.emplace_back();
        column.name = backendName(backend);
        {
            Gpu gpu(*created.device, options.shaders, options.broken);
            for (const StrictTest& test : tests) {
                ok = runTest(test, gpu, error, options.broken, &column.cells.emplace_back()) && ok;
            }
        }
        sf::destroyDevice(created.device);
        const std::chrono::duration<double> taken = std::chrono::steady_clock::now() - start;
        std::printf("%u tests in %.1f seconds\n", static_cast<unsigned>(tests.size()),
                    taken.count());
    }
    if (columns.empty()) return kSkipped;
    printTable(tests, columns);
    return ok ? 0 : 1;
}
