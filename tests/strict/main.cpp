#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "backend.h"
#include "strict/tests.h"
#include "test_adapter.h"

namespace sf = sameframe;

namespace {

constexpr int kSkipped = 77;

struct Log {
    int errors = 0;
    std::string first;
};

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
    auto* log = static_cast<Log*>(user);
    if (log->errors++ == 0) log->first = message;
}

void onDevice(sf::Result result, sf::Device* device, void* user) {
    *static_cast<Created*>(user) = {result, device};
}

std::vector<StrictTest> pickTests(const std::string& only) {
    std::vector<StrictTest> tests;
    for (const StrictTests& group : {integerTests(), memoryTests(), floatTests(), layoutTests(),
                                     textureTests(), drawTests()}) {
        for (const StrictTest& test : group) {
            if (only.empty() || only == test.name) tests.push_back(test);
        }
    }
    return tests;
}

// true if the test did what it should, which for a broken one is to fail
bool runTest(const StrictTest& test, Gpu& gpu, Log& log, bool broken, std::string* cell) {
    log = {};
    gpu.clearProblem();
    Check check;
    test.run(gpu, check);
    std::string trouble = gpu.problem();
    if (trouble.empty() && log.errors != 0) trouble = log.first;
    if (!trouble.empty()) {
        std::fprintf(stderr, "%s: %s\n", test.name, trouble.c_str());
        *cell = "FAILED to run";
        return false;
    }
    *cell = check.summary();
    if (broken && !check.skipped()) {
        *cell = check.passed() ? "NOT CAUGHT" : "caught";
        return !check.passed();
    }
    if (!check.passed()) {
        std::fprintf(stderr, "%s: %s\n", test.name, check.firstFailure().c_str());
    }
    return check.passed();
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
        Log log;
        Created created;
        sf::DeviceDesc desc;
        desc.backend = backend;
        desc.adapterName = testAdapter();
        desc.log = onLog;
        desc.logUser = &log;
        sf::createDevice(desc, onDevice, &created);
        if (created.result == sf::Result::Unsupported) continue;
        if (!created.device) {
            std::fprintf(stderr, "%s: %s\n", backendName(backend), log.first.c_str());
            return 1;
        }
        const auto start = std::chrono::steady_clock::now();
        std::printf("%s on %s\n", backendName(backend), created.device->caps().adapterName);
        Column& column = columns.emplace_back();
        column.name = backendName(backend);
        {
            Gpu gpu(*created.device, options.shaders, options.broken);
            for (const StrictTest& test : tests) {
                ok = runTest(test, gpu, log, options.broken, &column.cells.emplace_back()) && ok;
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
