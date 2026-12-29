#include "report.h"

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_time.h>
#include <version.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <system_error>

#include "backend.h"
#include "camera_controllers.h"
#include "data_files.h"
#include "files.h"
#include "private_paths.h"
#include "strict/runner.h"
#include "timing.h"

namespace sf = sameframe;
namespace fs = std::filesystem;

namespace {

constexpr ReportDemo kDemos[] = {{"cube", 60},       {"shader", 60},      {"gltf", 60},
                                 {"gpu_driven", 60}, {"mini_nanite", 60}, {"mpm", 100},
                                 {"ocean", 60}};

struct FeatureName {
    sf::Feature feature;
    const char* name;
};

constexpr FeatureName kFeatures[] = {{sf::Feature::Bindless, "bindless"},
                                     {sf::Feature::DrawIndirectCount, "draw indirect count"},
                                     {sf::Feature::WaveOps, "wave operations"},
                                     {sf::Feature::Timestamps, "timestamps"},
                                     {sf::Feature::RayQuery, "ray queries"},
                                     {sf::Feature::MeshShader, "mesh shaders"},
                                     {sf::Feature::Atomic64MinMax, "64-bit atomics"}};

// each is a piece of JSON, so a report can be saved before it's finished
struct Report {
    std::string start;
    std::string strict;
    std::string demos;
    std::string pictures;
    std::string running;  // what a crash would be the fault of
};

std::string titleOf(const ReportDemo& demo) {
    const std::string name = demo.name;
    return name == "shader" ? "Example shader" : demoTitle(name);
}

std::string clean(const std::string& text) {
    std::error_code error;
    std::vector<std::string> folders = {dataPath(""), fs::current_path(error).u8string(),
                                        fs::temp_directory_path(error).u8string()};
    const char* home = SDL_GetUserFolder(SDL_FOLDER_HOME);
    if (home) folders.emplace_back(home);
    return withoutPaths(text, folders);
}

// safe inside a <script> too
std::string quoted(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        const auto code = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else if (code < 0x20 || c == '<') {
            char buffer[8];
            std::snprintf(buffer, sizeof(buffer), "\\u%04x", code);
            out += buffer;
        } else {
            // nothing says what encoding a driver uses
            out += code < 0x7f ? c : '?';
        }
    }
    return out + "\"";
}

std::string number(double value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.4g", value);
    return buffer;
}

void add(std::string* list, const std::string& item) {
    if (!list->empty()) *list += ",\n";
    *list += item;
}

std::string field(const char* name, const std::string& json) { return quoted(name) + ":" + json; }

std::string object(const std::string& fields) { return "{" + fields + "}"; }

std::string array(const std::vector<double>& values) {
    std::string out;
    for (const double value : values) out += (out.empty() ? "" : ",") + number(value);
    return "[" + out + "]";
}

std::string base64(const std::vector<uint8_t>& bytes) {
    constexpr char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((bytes.size() + 2) / 3 * 4);
    for (size_t i = 0; i < bytes.size(); i += 3) {
        uint32_t bits = 0;
        for (size_t k = 0; k < 3; ++k) {
            bits = bits << 8 | (i + k < bytes.size() ? bytes[i + k] : 0u);
        }
        for (size_t k = 0; k < 4; ++k) {
            out += i + k <= bytes.size() ? kDigits[bits >> (18 - 6 * k) & 63] : '=';
        }
    }
    return out;
}

std::string today() {
    SDL_Time now = 0;
    SDL_DateTime date = {};
    if (!SDL_GetCurrentTime(&now) || !SDL_TimeToDateTime(now, &date, false)) return {};
    char buffer[48];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", date.year, date.month, date.day);
    return buffer;
}

std::string describeApi(const sf::Caps& caps) {
    std::string features;
    for (const FeatureName& feature : kFeatures) {
        if (sf::hasAny(caps.features, feature.feature)) add(&features, quoted(feature.name));
    }
    return object(field("name", quoted(backendName(caps.backend))) + "," +
                  field("gpu", quoted(clean(caps.adapterName))) + "," +
                  field("driver", quoted(clean(caps.driver))) + "," +
                  field("minWaveSize", std::to_string(caps.minWaveSize)) + "," +
                  field("maxWaveSize", std::to_string(caps.maxWaveSize)) + "," +
                  field("features", "[" + features + "]"));
}

std::string describeStart(const std::vector<CheckDevice>& devices) {
    std::string apis;
    std::string missing;
    for (const CheckDevice& target : devices) add(&apis, describeApi(target.device->caps()));
    for (const sf::Backend backend : sf::compiledBackends()) {
        if (std::none_of(devices.begin(), devices.end(), [&](const CheckDevice& target) {
                return target.device->caps().backend == backend;
            })) {
            add(&missing, quoted(backendName(backend)));
        }
    }
#if defined(NDEBUG)
    const char* build = "release";
#else
    const char* build = "debug";
#endif
    return field("format", quoted("sameframe-report")) + ",\n" + field("version", "1") + ",\n" +
           field("date", quoted(today())) + ",\n" + field("system", quoted(systemName())) + ",\n" +
           field("sameframe", quoted(SAMEFRAME_VERSION)) + ",\n" +
           field("slang", quoted(sf::ShaderCompiler::version())) + ",\n" +
           field("build", quoted(build)) + ",\n" + field("apis", "[" + apis + "]") + ",\n" +
           field("missing", "[" + missing + "]");
}

bool save(const std::string& path, const std::string& content) {
    std::ofstream file(path, std::ios::binary);
    file << content;
    file.close();
    if (file) return true;
    std::fprintf(stderr, "can't write %s\n", path.c_str());
    return false;
}

bool fill(std::string* page, const std::string& name, const std::string& json) {
    const size_t at = page->find(name);
    if (at == std::string::npos) return false;
    page->replace(at, name.size(), json);
    return true;
}

bool saveReport(const std::string& path, const Report& report) {
    const std::string json = "{\n" + report.start + ",\n" +
                             field("stoppedAt", quoted(report.running)) + ",\n" +
                             field("strict", "[\n" + report.strict + "]") + ",\n" +
                             field("demos", "[\n" + report.demos + "]") + "\n}\n";
    std::vector<uint8_t> bytes;
    std::fflush(stdout);
    if (!readFile(dataPath("app/report.html"), &bytes)) return false;
    std::string page(bytes.begin(), bytes.end());
    // last one first, so that nothing in the data can be mistaken for a gap
    if (!fill(&page, "@PICTURES@", object(report.pictures)) || !fill(&page, "@REPORT@", json)) {
        return false;
    }
    return save(path, page) && save(fs::path(path).replace_extension(".json").string(), json);
}

void runStrictTests(const std::vector<CheckDevice>& devices, Report* report) {
    constexpr const char* kStatus[] = {"passed", "skipped", "failed", "broken"};
    const std::vector<StrictTest> tests = strictTests();
    std::vector<std::string> results(tests.size());
    for (const CheckDevice& target : devices) {
        const char* api = backendName(target.device->caps().backend);
        Gpu gpu(*target.device, dataPath("tests/strict"), false);
        size_t failed = 0;
        for (size_t i = 0; i < tests.size(); ++i) {
            const StrictResult result = runStrictTest(tests[i], gpu, *target.lastError);
            const bool ok =
                result.status == StrictStatus::Passed || result.status == StrictStatus::Skipped;
            if (!ok) ++failed;
            std::string fields =
                field("status", quoted(kStatus[static_cast<size_t>(result.status)])) + "," +
                field("detail", quoted(result.summary));
            if (!ok) fields += "," + field("problem", quoted(clean(result.problem)));
            add(&results[i], field(api, object(fields)));
        }
        std::printf("%s: %u of %u strict tests failed\n", api, static_cast<unsigned>(failed),
                    static_cast<unsigned>(tests.size()));
    }
    for (size_t i = 0; i < tests.size(); ++i) {
        add(&report->strict, object(field("name", quoted(tests[i].name)) + "," +
                                    field("results", object(results[i]))));
    }
}

void addPicture(const std::string& name, const sf::Image& image, Report* report) {
    std::vector<uint8_t> png;
    if (!sf::encodePng(image, &png)) return;
    add(&report->pictures, field(name.c_str(), quoted("data:image/png;base64," + base64(png))));
}

std::string describePictures(const ShaderCheck& check, const std::vector<CheckDevice>& devices,
                             Report* report) {
    constexpr const char* kVerdicts[] = {"identical", "close", "different", "failed"};
    std::string results;
    for (size_t i = 0; i < check.backends.size(); ++i) {
        const BackendCheck& backend = check.backends[i];
        const char* api = backendName(backend.caps.backend);
        // a device can complain and still draw something
        const std::string& problem = backend.error.empty() ? *devices[i].lastError : backend.error;
        add(&results,
            field(
                api,
                object(field("picture", quoted(kVerdicts[static_cast<size_t>(backend.verdict)])) +
                       "," +
                       field("pixelsDifferent", std::to_string(backend.result.pixelsDifferent)) +
                       "," + field("pixelsOver", std::to_string(backend.result.pixelsOver)) + "," +
                       field("maxDifference", std::to_string(backend.result.maxDifference)) + "," +
                       field("steady", backend.steady ? "true" : "false") + "," +
                       field("problem", quoted(clean(problem))))));
        // one is enough when they match, which keeps the page small
        const bool different = backend.verdict == Verdict::Different;
        if (backend.image.rgba.empty() || (i != check.reference && !different)) continue;
        const std::string name = check.setup.demo.name + "/" + api;
        addPicture(name, backend.image, report);
        if (different) addPicture(name + "/difference", backend.heatMap, report);
    }
    return object(results);
}

std::string describeTimes(const TimingReport& times) {
    std::string out;
    for (const BackendTimes& backend : times.backends) {
        const std::vector<double> cpu = frameTimes(backend, "CPU");
        const std::vector<double> gpu = frameTimes(backend, "GPU");
        std::string fields =
            field("cpu", number(median(cpu))) + "," + field("cpuFrames", array(cpu));
        // all 0 if this backend can't time the GPU
        if (median(gpu) > 0.0) {
            std::string passes;
            for (const std::string& name : timeNames(times)) {
                if (name == "CPU" || name == "GPU") continue;
                add(&passes, field(name.c_str(), number(median(frameTimes(backend, name)))));
            }
            fields += "," + field("gpu", number(median(gpu))) + "," +
                      field("gpuFrames", array(gpu)) + "," + field("passes", object(passes));
        }
        add(&out, field(backendName(backend.backend), object(fields)));
    }
    return object(out);
}

ShaderCheck drawDemo(const ReportDemo& demo, const std::vector<CheckDevice>& devices,
                     sf::ShaderCompiler& compiler, const ReportSetup& setup) {
    CheckSetup check;
    check.demo.name = demo.name;
    check.frame.number = demo.frame;
    check.width = setup.width;
    check.height = setup.height;
    sf::OrbitController orbit;
    makeDemo(check.demo)->startCamera(orbit, check.frame.camera);
    return checkShader(devices, compiler, check);
}

std::string timeDemo(const ShaderCheck& check, const std::vector<CheckDevice>& devices,
                     sf::ShaderCompiler& compiler, const ReportSetup& setup) {
    TimingSetup timing;
    timing.demo = check.setup.demo;
    timing.camera = check.setup.frame.camera;
    timing.width = setup.width;
    timing.height = setup.height;
    timing.frames = setup.timedFrames;
    timing.warmUp = setup.warmUp;
    std::vector<sf::Device*> working;
    for (size_t i = 0; i < devices.size(); ++i) {
        if (check.backends[i].error.empty()) working.push_back(devices[i].device);
    }
    TimingRun run;
    constexpr double kNoRush = 1000.0;
    if (working.empty() || !run.start(working, compiler, timing)) return "{}";
    while (run.step(kNoRush)) continue;
    if (run.failed()) return "{}";
    printTimes(run.report());
    return object(field("firstFrame", std::to_string(run.report().firstFrame)) + "," +
                  field("results", describeTimes(run.report())));
}

}

bool makeReport(const std::string& path, const std::vector<CheckDevice>& devices,
                sf::ShaderCompiler& compiler, const ReportSetup& setup) {
    Report report;
    report.start = describeStart(devices);
    report.running = "Strict tests";
    // saved before each step, so there's still a report if the driver crashes
    if (!saveReport(path, report)) return false;
    runStrictTests(devices, &report);

    std::vector<ReportDemo> demos = setup.demos;
    if (demos.empty()) demos.assign(std::begin(kDemos), std::end(kDemos));
    for (const ReportDemo& demo : demos) {
        const std::string title = titleOf(demo);
        report.running = title;
        if (!saveReport(path, report)) return false;
        std::printf("\n%s\n", title.c_str());
        const ShaderCheck check = drawDemo(demo, devices, compiler, setup);
        for (const std::string& line : describeCheck(check)) std::printf("%s\n", line.c_str());
        const std::string pictures = describePictures(check, devices, &report);
        const char* reference = backendName(check.backends[check.reference].caps.backend);
        add(&report.demos,
            object(field("name", quoted(demo.name)) + "," + field("title", quoted(title)) + "," +
                   field("frame", std::to_string(demo.frame)) + "," +
                   field("width", std::to_string(setup.width)) + "," +
                   field("height", std::to_string(setup.height)) + "," +
                   field("reference", quoted(reference)) + "," + field("pictures", pictures) + "," +
                   field("times", timeDemo(check, devices, compiler, setup))));
    }
    report.running.clear();
    if (!saveReport(path, report)) return false;
    std::printf("\nSaved %s\n", path.c_str());
    return true;
}
