#include "shader_check.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <system_error>
#include <utility>

#include "backend.h"
#include "camera_preset.h"
#include "headless.h"

namespace sf = sameframe;
namespace fs = std::filesystem;

namespace {

constexpr uint64_t kPixelsPerOddOne = 1000;

std::string lowerName(sf::Backend backend) {
    std::string name = backendName(backend);
    for (char& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return name;
}

bool writeFile(const fs::path& path, const void* data, size_t size) {
    std::ofstream file(path, std::ios::binary);
    file.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    file.close();
    if (!file) std::fprintf(stderr, "can't write %s\n", path.string().c_str());
    return !file.fail();
}

bool writePicture(const fs::path& path, const sf::Image& image) {
    std::string error;
    if (sf::savePng(path.string().c_str(), image, &error)) return true;
    std::fprintf(stderr, "can't write %s: %s\n", path.string().c_str(), error.c_str());
    return false;
}

sf::CompareResult compare(const sf::Image& a, const sf::Image& b, sf::Image* heatMap) {
    sf::CompareOptions options;
    options.compareAlpha = false;
    return sf::compareImages(a, b, options, heatMap);
}

// other people don't need to see where your files are
std::string withoutFolder(std::string text, const std::string& file) {
    std::string folder = fs::path(file).parent_path().string();
    if (folder.empty()) return text;
    folder += file[folder.size()];
    for (size_t at = text.find(folder); at != std::string::npos; at = text.find(folder, at)) {
        text.erase(at, folder.size());
    }
    return text;
}

void draw(const CheckDevice& target, sf::ShaderCompiler& compiler, const CheckSetup& setup,
          BackendCheck* out) {
    const std::unique_ptr<Demo> demo = makeDemo(setup.demo);
    HeadlessDemo headless;
    sf::Device& device = *target.device;
    sf::Result result = headless.init(device, *demo, compiler, setup.width, setup.height);
    if (headless.programs().count > 0) out->program = headless.programs()[0];
    sf::Image again;
    if (result == sf::Result::Ok) {
        result = headless.drawImage(device, setup.frame, setup.params, &out->image);
    }
    if (result == sf::Result::Ok) {
        result = headless.drawImage(device, setup.frame, setup.params, &again);
    }
    if (result == sf::Result::Ok) {
        out->steady = again.rgba == out->image.rgba;
    } else {
        out->image = {};
        out->error = headless.messages();
        if (target.lastError) out->error += *target.lastError;
        out->error = withoutFolder(out->error, setup.demo.shader);
        if (out->error.empty()) out->error = "It compiled, but the GPU couldn't run it.";
    }
    headless.shutdown(device);
}

// with three or more, the odd one out is the one that differs
size_t pickReference(const std::vector<BackendCheck>& backends) {
    size_t best = 0;
    size_t bestCount = 0;
    for (size_t i = 0; i < backends.size(); ++i) {
        const sf::Image& image = backends[i].image;
        if (image.rgba.empty()) continue;
        size_t count = 1;
        for (size_t k = 0; k < backends.size(); ++k) {
            if (k == i || backends[k].image.rgba.empty()) continue;
            const sf::CompareResult result = compare(image, backends[k].image, nullptr);
            if (verdictOf(result, image.rgba.size() / 4) != Verdict::Different) ++count;
        }
        if (count > bestCount) best = i;
        bestCount = std::max(count, bestCount);
    }
    return best;
}

std::string oneLine(std::string text) {
    for (char& c : text) {
        if (c == '\n' || c == '\r' || c == '|') c = ' ';
    }
    return text;
}

// the shader and whatever it imports, laid out so that it still compiles
bool copyShaders(const fs::path& folder, const ShaderCheck& check, std::string* mainName) {
    const std::vector<std::string>* files = nullptr;
    for (const BackendCheck& backend : check.backends) {
        if (!files && !backend.program.files.empty()) files = &backend.program.files;
    }
    if (!files) return false;
    const fs::path main = fs::path((*files)[0]);
    *mainName = main.filename().string();
    std::error_code error;
    const fs::path root = fs::canonical(main, error).parent_path();
    for (const std::string& file : *files) {
        fs::path name = fs::canonical(file, error).lexically_relative(root);
        if (name.empty() || *name.begin() == "..") name = fs::path(file).filename();
        fs::create_directories((folder / name).parent_path(), error);
        if (fs::copy_file(file, folder / name, fs::copy_options::overwrite_existing, error))
            continue;
        std::fprintf(stderr, "can't copy %s\n", file.c_str());
        return false;
    }
    return true;
}

bool usesFrame(const ShaderCheck& check) {
    for (const BackendCheck& backend : check.backends) {
        for (const sf::ShaderGroup& group : backend.program.groups) {
            for (const sf::ShaderBinding& binding : group.bindings) {
                if (binding.name == "frame") return true;
            }
        }
    }
    return false;
}

std::string command(const ShaderCheck& check, const std::string& shader, bool camera) {
    const CheckSetup& setup = check.setup;
    std::string out = "sameframe --shader \"" + shader + "\" --check result --size " +
                      std::to_string(setup.width) + "x" + std::to_string(setup.height) +
                      " --frame " + std::to_string(setup.frame.number);
    if (camera) out += " --camera camera.txt";
    for (const BackendCheck& backend : check.backends) {
        if (backend.program.entryPoints.empty()) continue;
        for (const sf::ShaderParam& param : backend.program.params) {
            out += " --set " + param.name + "=" + setup.params.text(param);
        }
        break;
    }
    return out;
}

std::string readme(const ShaderCheck& check, const std::string& shader, bool camera,
                   const TimingReport* times) {
    std::string out = "# " + shader + " gives different results on different graphics APIs\n\n";
    for (const std::string& line : describeCheck(check)) out += "- " + oneLine(line) + "\n";
    out += "\n| API | GPU | Driver |\n| --- | --- | --- |\n";
    for (const BackendCheck& backend : check.backends) {
        out += std::string("| ") + backendName(backend.caps.backend) + " | " +
               oneLine(backend.caps.adapterName) + " | " + oneLine(backend.caps.driver) + " |\n";
    }
    out += "\nRun on " + std::string(systemName()) + ", with shaders compiled by Slang " +
           sf::ShaderCompiler::version() +
           ".\n\n## Run it again\n\nFrom this folder, with SameFrame:\n\n" + "```sh\n" +
           command(check, shader, camera) + "\n```\n\n## What's here\n\n" + "- `" + shader +
           "`, and any files it imports\n" +
           "- each API's picture, and `-difference.png` for the ones that don't match. Blue is a "
           "difference too small to matter, and red to white is a bigger one\n" +
           "- the compiled shader that each API ran, as SPIR-V, DXIL or WGSL\n";
    if (times) {
        out += "\n## Times\n\nMedian ms per frame, with one API running at a time.\n\n| |";
        for (const BackendTimes& item : times->backends) {
            out += std::string(" ") + backendName(item.backend) + " |";
        }
        out += "\n| --- |";
        for (size_t i = 0; i < times->backends.size(); ++i) out += " --- |";
        for (const std::string& name : timeNames(*times)) {
            out += "\n| " + name + " |";
            for (const BackendTimes& item : times->backends) {
                char number[32];
                std::snprintf(number, sizeof(number), " %.3f |", median(frameTimes(item, name)));
                out += number;
            }
        }
        out += "\n";
#if !defined(NDEBUG)
        out += "\nThis was a debug build, so they're slower than they should be.\n";
#endif
    }
    for (const BackendCheck& backend : check.backends) {
        if (backend.error.empty()) continue;
        out += std::string("\n## ") + backendName(backend.caps.backend) + "'s error\n\n```\n" +
               backend.error + "\n```\n";
    }
    return out;
}

}

const char* systemName() {
#if defined(_WIN32)
    return "Windows";
#elif defined(__APPLE__)
    return "macOS";
#elif defined(__EMSCRIPTEN__)
    return "a browser";
#else
    return "Linux";
#endif
}

Verdict verdictOf(const sf::CompareResult& result, uint64_t pixels) {
    if (!result.sameSize) return Verdict::Different;
    if (result.pixelsDifferent == 0) return Verdict::Identical;
    return result.pixelsOver * kPixelsPerOddOne <= pixels ? Verdict::Close : Verdict::Different;
}

bool ShaderCheck::worksAnywhere() const {
    return std::any_of(backends.begin(), backends.end(),
                       [](const BackendCheck& item) { return item.error.empty(); });
}

bool ShaderCheck::matches() const {
    return std::all_of(backends.begin(), backends.end(), [](const BackendCheck& item) {
        return item.verdict == Verdict::Identical || item.verdict == Verdict::Close;
    });
}

ShaderCheck checkShader(const std::vector<CheckDevice>& devices, sf::ShaderCompiler& compiler,
                        const CheckSetup& setup) {
    ShaderCheck check;
    check.setup = setup;
    for (const CheckDevice& target : devices) {
        BackendCheck& backend = check.backends.emplace_back();
        backend.caps = target.device->caps();
        if (target.lastError) target.lastError->clear();
        draw(target, compiler, setup, &backend);
    }
    check.reference = pickReference(check.backends);
    for (BackendCheck& backend : check.backends) {
        if (backend.image.rgba.empty()) continue;
        const sf::Image& reference = check.backends[check.reference].image;
        backend.result = compare(reference, backend.image, &backend.heatMap);
        backend.verdict = verdictOf(backend.result, reference.rgba.size() / 4);
    }
    return check;
}

std::vector<std::string> describeCheck(const ShaderCheck& check) {
    std::vector<std::string> lines;
    const std::string reference = backendName(check.backends[check.reference].caps.backend);
    for (size_t i = 0; i < check.backends.size(); ++i) {
        const BackendCheck& backend = check.backends[i];
        const sf::CompareResult& result = backend.result;
        std::string line = std::string(backendName(backend.caps.backend)) + ": ";
        if (backend.verdict == Verdict::Failed) {
            line += "can't run it, " + backend.error.substr(0, backend.error.find('\n'));
        } else if (i == check.reference) {
            line += "ran, and the others are compared with it";
        } else if (backend.verdict == Verdict::Identical) {
            line += "identical to " + reference;
        } else {
            line += backend.verdict == Verdict::Close ? "matches " : "DIFFERENT from ";
            line += reference + ", " + std::to_string(result.pixelsDifferent) +
                    " pixels differ by up to " + std::to_string(result.maxDifference) +
                    " of 255, and " + std::to_string(result.pixelsOver) + " by more than 2";
        }
        if (!backend.steady) line += ". Its picture changes each time it's drawn";
        lines.push_back(std::move(line));
    }
    return lines;
}

bool saveTestCase(const std::string& folder, const ShaderCheck& check, const TimingReport* times) {
    const fs::path root = folder;
    std::error_code error;
    fs::create_directories(root, error);
    std::string shader;
    bool ok = copyShaders(root, check, &shader);
    for (size_t i = 0; i < check.backends.size(); ++i) {
        const BackendCheck& backend = check.backends[i];
        const std::string name = lowerName(backend.caps.backend);
        for (const sf::ShaderEntryPoint& entry : backend.program.entryPoints) {
            const std::string file =
                name + "-" + entry.name + shaderExtension(backend.caps.backend);
            ok = ok && writeFile(root / file, entry.code.data(), entry.code.size());
        }
        if (backend.image.rgba.empty()) continue;
        ok = ok && writePicture(root / (name + ".png"), backend.image);
        if (backend.verdict != Verdict::Different) continue;
        ok = ok && writePicture(root / (name + "-difference.png"), backend.heatMap);
    }
    const bool camera = usesFrame(check);
    if (camera) {
        ok = ok && sf::savePreset((root / "camera.txt").string(),
                                  {check.setup.frame.camera, check.setup.orbitDistance});
    }
    const std::string text = readme(check, shader, camera, times);
    return ok && writeFile(root / "README.md", text.data(), text.size());
}
