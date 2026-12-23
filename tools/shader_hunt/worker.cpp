#include "worker.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <sstream>
#include <thread>

#include "backend.h"
#include "case_files.h"
#include "gpu_runner.h"
#include "test_adapter.h"

#if defined(_WIN32)
#include <windows.h>
#elif defined(__linux__)
#include <sys/prctl.h>
#endif

namespace sf = sameframe;

namespace hunt {

namespace {

void say(const std::string& text) {
    std::printf("@ %s\n", text.c_str());
    std::fflush(stdout);
}

std::string oneLine(std::string text) {
    for (char& c : text) {
        if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    }
    return text;
}

bool contains(const std::string& text, const char* part) {
    return text.find(part) != std::string::npos;
}

class Worker {
public:
    explicit Worker(const WorkerOptions& options) : options_(options), compiler_(".") {}

    bool start() {
        for (const sf::Backend backend : options_.backends) {
            std::unique_ptr<GpuRunner> runner =
                GpuRunner::create(backend, testAdapter(), options_.validate);
            if (!runner) continue;
            say("device\t" + shortName(backend) + "\t" + oneLine(runner->caps().adapterName) +
                "\t" + oneLine(runner->caps().driver));
            runners_.push_back(std::move(runner));
        }
        say("ready\t" + sf::ShaderCompiler::version());
        return !runners_.empty();
    }

    void run(const std::vector<sf::Backend>& backends, const std::string& folder) {
        Case item;
        if (!readCase(folder, &item)) {
            say("unreadable");
            return;
        }
        for (const auto& runner : runners_) {
            const sf::Backend backend = runner->caps().backend;
            if (std::find(backends.begin(), backends.end(), backend) == backends.end()) continue;
            name_ = shortName(backend);
            std::string file = folder + "/shader.slang";
            if (runner == runners_.front() && options_.plant != Plant::None) {
                say("at\t" + name_ + "\tcompile");
                file = plant(item.source, folder, file);
            }
            const auto onStage = [](Stage stage, void* user) {
                say("at\t" + static_cast<Worker*>(user)->name_ + "\t" + stageName(stage));
            };
            const RunResult result = runner->run(compiler_, file, item.input, onStage, this);
            report(result, item.expected);
        }
        say("done");
    }

    void save(const std::vector<sf::Backend>& backends, const std::string& folder) {
        for (const sf::Backend backend : backends) {
            sf::ShaderProgram program;
            std::string messages;
            const std::string file = folder + "/shader.slang";
            say("at\t" + shortName(backend) + "\tcompile");
            if (!compiler_.compile(backend, file.c_str(), &program, &messages)) continue;
            const std::vector<uint8_t>& code = program.entryPoints[0].code;
            writeText(folder + "/" + shortName(backend) + shaderExtension(backend),
                      std::string(code.begin(), code.end()));
        }
        say("done");
    }

private:
    // the file to use instead
    std::string plant(std::string source, const std::string& folder, const std::string& file) {
        const std::string from = " ^ ";
        size_t at = source.find(from);
        switch (options_.plant) {
            case Plant::Wrong:
                if (at == std::string::npos) return file;
                for (; at != std::string::npos; at = source.find(from, at)) {
                    source.replace(at, from.size(), " | ");
                }
                writeText(folder + "/planted.slang", source);
                return folder + "/planted.slang";
            case Plant::Crash:
                if (contains(source, "reversebits")) std::abort();
                return file;
            case Plant::Hang:
                while (contains(source, "countbits")) {
                    std::this_thread::sleep_for(std::chrono::seconds(1));
                }
                return file;
            case Plant::None:
                break;
        }
        return file;
    }

    void report(const RunResult& result, const Words& expected) {
        if (result.stage != Stage::Finished) {
            say("failed\t" + name_ + "\t" + stageName(result.stage) + "\t" +
                oneLine(firstError(result.message)));
            return;
        }
        size_t wrong = 0;
        size_t first = 0;
        for (size_t i = expected.size(); i > 0; --i) {
            if (result.output[i - 1] == expected[i - 1]) continue;
            ++wrong;
            first = i - 1;
        }
        if (wrong == 0) {
            say("right\t" + name_);
            return;
        }
        char text[128];
        std::snprintf(text, sizeof(text), "\t%zu\t%zu\t%zu\t%08x\t%08x", wrong, first / kOutputs,
                      first % kOutputs, result.output[first], expected[first]);
        say("wrong\t" + name_ + text);
    }

    const WorkerOptions& options_;
    sf::ShaderCompiler compiler_;
    std::vector<std::unique_ptr<GpuRunner>> runners_;
    std::string name_;
};

}

std::string shortName(sf::Backend backend) {
    std::string name = backendName(backend);
    for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return name;
}

std::string firstError(const std::string& messages) {
    std::istringstream lines(messages);
    std::string first;
    std::string failed;
    for (std::string line; std::getline(lines, line);) {
        if (first.empty()) first = line;
        // Vulkan's checks put the reason on the next line
        if (contains(line, "spirv-val produced an error")) {
            std::getline(lines, line);
            return "invalid SPIR-V: " + line;
        }
        // and Dawn puts DXC's further down
        if (contains(line, "DXC compile failed")) {
            failed = line;
        } else if (contains(line, failed.empty() ? "error" : "error:")) {
            if (!failed.empty()) failed += " ";
            return failed + line;
        }
    }
    return failed.empty() ? first : failed;
}

std::string joinBackends(const std::vector<sf::Backend>& backends) {
    std::string out;
    for (const sf::Backend backend : backends) out += (out.empty() ? "" : ",") + shortName(backend);
    return out;
}

bool splitBackends(const std::string& text, std::vector<sf::Backend>* out) {
    std::istringstream names(text);
    for (std::string name; std::getline(names, name, ',');) {
        sf::Backend backend = sf::Backend::Vulkan;
        if (!parseBackend(name.c_str(), &backend)) return false;
        out->push_back(backend);
    }
    return !out->empty();
}

int runWorker(const WorkerOptions& options) {
    // Ctrl+C reaches every process, and the one in charge decides when to stop
    std::signal(SIGINT, SIG_IGN);
#if defined(_WIN32)
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#elif defined(__linux__)
    prctl(PR_SET_DUMPABLE, 0);  // saving a core dump takes far longer than the test
#endif
    Worker worker(options);
    if (!worker.start()) return 1;
    for (std::string line; std::getline(std::cin, line);) {
        std::istringstream words(line);
        std::string order;
        std::string names;
        std::string folder;
        words >> order >> names >> std::ws;
        std::getline(words, folder);
        std::vector<sf::Backend> backends;
        if (!splitBackends(names, &backends)) return 2;
        if (order == "run") worker.run(backends, folder);
        if (order == "save") worker.save(backends, folder);
    }
    return 0;
}

}
