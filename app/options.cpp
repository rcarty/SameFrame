#include "options.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iterator>

#include "backend.h"

namespace sf = sameframe;

namespace {

constexpr const char* kViews[] = {"split", "grid", "single", "difference"};

bool parseBackends(const std::string& text, std::vector<sf::Backend>* out) {
    out->clear();
    if (text == "all") return true;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t end = std::min(text.find(',', start), text.size());
        sf::Backend backend = sf::Backend::Vulkan;
        if (!parseBackend(text.substr(start, end - start).c_str(), &backend)) return false;
        out->push_back(backend);
        start = end + 1;
    }
    return true;
}

bool parseDemo(const std::string& text, std::string* out) {
    const sf::Span<const DemoInfo> demos = demoInfos();
    *out = text;
    return std::any_of(demos.begin(), demos.end(),
                       [&](const DemoInfo& demo) { return text == demo.name; });
}

bool parseView(const std::string& text, Options* out) {
    if (text == "timing") {
        out->startsTiming = true;
        return true;
    }
    for (size_t i = 0; i < std::size(kViews); ++i) {
        if (text != kViews[i]) continue;
        out->view = static_cast<PictureView>(i);
        return true;
    }
    return false;
}

bool parseNumber(const std::string& text, uint32_t* out) {
    char* end = nullptr;
    const unsigned long value = std::strtoul(text.c_str(), &end, 10);
    *out = static_cast<uint32_t>(value);
    return !text.empty() && *end == 0 && text[0] != '-' && value <= 1000000;
}

bool parseShader(const std::string& text, DemoOptions* out) {
    out->name = "shader";
    out->shader = text;
    if (std::filesystem::path(text).extension() == ".slang") return true;
    std::fprintf(stderr, "--shader needs a .slang file\n");
    return false;
}

bool parseReport(const std::string& text, std::string* out) {
    *out = text;
    if (std::filesystem::path(text).extension() == ".html") return true;
    std::fprintf(stderr, "--report needs a .html file\n");
    return false;
}

bool parseSize(const std::string& text, Options* out) {
    constexpr uint32_t kMost = 8192;
    const size_t cross = std::min(text.find('x'), text.size());
    return parseNumber(text.substr(0, cross), &out->width) &&
           parseNumber(text.substr(std::min(cross + 1, text.size())), &out->height) &&
           out->width > 0 && out->height > 0 && out->width <= kMost && out->height <= kMost;
}

bool parseSetting(const std::string& text, ShaderParams* out) {
    const size_t equals = text.find('=');
    return equals != std::string::npos && out->set(text.substr(0, equals), text.substr(equals + 1));
}

bool parseOption(const std::string& name, const std::string& value, Options* out) {
    struct Text {
        const char* name;
        std::string* out;
    };
    const Text texts[] = {{"--image", &out->image},     {"--difference", &out->difference},
                          {"--time", &out->times},      {"--check", &out->check},
                          {"--adapter", &out->adapter}, {"--scene", &out->demo.scene},
                          {"--camera", &out->camera}};
    for (const Text& text : texts) {
        if (name != text.name) continue;
        *text.out = value;
        return !value.empty();
    }
    if (name == "--demo") return parseDemo(value, &out->demo.name);
    if (name == "--shader") return parseShader(value, &out->demo);
    if (name == "--report") return parseReport(value, &out->report);
    if (name == "--size") return parseSize(value, out);
    if (name == "--switch-to") return parseDemo(value, &out->switchTo);
    if (name == "--backend") return parseBackends(value, &out->backends);
    if (name == "--view") return parseView(value, out);
    if (name == "--set") return parseSetting(value, &out->params);
    if (name == "--frames") return parseNumber(value, &out->frames);
    if (name == "--frame") {
        uint32_t number = 0;
        const bool ok = parseNumber(value, &number);
        out->frame = number;
        return ok;
    }
    return false;
}

void printUsage() {
    std::fprintf(stderr,
                 "usage: sameframe [options]\n"
                 "  --backend all|vulkan,d3d12,webgpu,metal,opengl\n"
                 "  --adapter name\n"
                 "  --demo name             one of:");
    for (const DemoInfo& demo : demoInfos()) std::fprintf(stderr, " %s", demo.name);
    std::fprintf(
        stderr,
        "\n"
        "  --scene file.glb        a .glb or .gltf for the gltf demo\n"
        "  --shader file.slang     draws a shader of your own\n"
        "  --camera file.txt       a camera saved from the panel\n"
        "  --set name=value        starts a slider there, colours are r,g,b\n"
        "in a window:\n"
        "  --view split|grid|single|difference|timing\n"
        "  --frames n              quits after this many\n"
        "  --switch-to demo        changes demo halfway through --frames\n"
        "without a window:\n"
        "  --image out.png         one picture per backend\n"
        "  --difference out.png    how each backend differs from the first\n"
        "  --check folder          says if your --shader matches on every backend, and\n"
        "                          saves a test case to the folder if it doesn't\n"
        "  --report out.html       tests and times this GPU on every backend, as a page you\n"
        "                          can share, with its numbers in out.json\n"
        "  --frame n               which frame the first three draw\n"
        "  --size 1280x720         how big, for all of these\n"
        "  --time out.csv          times one backend at a time, and draws out.svg\n"
        "  --frames n              how many frames to time\n");
}

}

bool parseOptions(int argc, char** argv, Options* out) {
    for (int i = 1; i < argc; i += 2) {
        if (i + 1 < argc && parseOption(argv[i], argv[i + 1], out)) continue;
        const bool help = std::string(argv[i]) == "--help";
        if (!help)
            std::fprintf(stderr, "can't use %s %s\n", argv[i], i + 1 < argc ? argv[i + 1] : "");
        printUsage();
        return false;
    }
    if (!out->check.empty() && out->demo.name != "shader") {
        std::fprintf(stderr, "--check needs --shader\n");
        return false;
    }
    if (!out->switchTo.empty() && out->frames < 2) {
        std::fprintf(stderr, "--switch-to needs --frames\n");
        return false;
    }
    return true;
}
