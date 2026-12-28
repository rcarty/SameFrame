#include "ui.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "backend.h"
#include "image/image.h"
#include "live_shader.h"
#include "sameframe/rhi.h"
#include "shader_params.h"
#include "test_adapter.h"
#include "widgets.h"

namespace sf = sameframe;

namespace {

constexpr int kSkipped = 77;
constexpr uint32_t kWidth = 400;
constexpr uint32_t kHeight = 300;
int failures = 0;

void check(bool ok, const char* what) {
    if (ok) return;
    std::fprintf(stderr, "FAILED: %s\n", what);
    ++failures;
}

void onLog(sf::LogLevel level, const char* message, void* /*user*/) {
    std::fprintf(stderr, "%s\n", message);
    if (level == sf::LogLevel::Error) ++failures;
}

struct Created {
    sf::Result result = sf::Result::NotReady;
    sf::Device* device = nullptr;
};

void onDevice(sf::Result result, sf::Device* device, void* user) {
    *static_cast<Created*>(user) = {result, device};
}

void write(const std::filesystem::path& path, const std::string& text) {
    std::ofstream(path, std::ios::binary) << text;
    // file times can be too coarse to notice two quick saves
    static int saves = 0;
    std::error_code error;
    const auto now = std::filesystem::file_time_type::clock::now();
    std::filesystem::last_write_time(path, now + std::chrono::seconds(++saves), error);
}

const char* const kShared = "public static const float kGreen = 0.25;\n";
const std::string kShader = R"(
import ui;
import shared;
struct Params
{
    [Range(0, 2, 0.5)] float size;
    [Group("Paint")] [Color(1, 0.5, 0)] float3 tint;
    [Range(1, 8, 3)] uint count;
    bool on;
};
struct Block
{
    ConstantBuffer<Params> params;
    RWStructuredBuffer<float> output;
};
ParameterBlock<Block> block;
[shader("compute")]
[numthreads(8, 1, 1)]
void computeMain(uint3 id : SV_DispatchThreadID)
{
    block.output[id.x] = block.params.size * block.params.count + block.params.tint.y + kGreen;
}
)";

// each API packs a params buffer in its own way
template <typename T>
T valueOf(const ShaderParams& params, const sf::ShaderProgram& program, const char* name,
          uint32_t component = 0) {
    T value = {};
    const std::vector<uint8_t> bytes = params.pack(program);
    for (const sf::ShaderParam& param : program.params) {
        if (param.name != name) continue;
        std::memcpy(&value, &bytes[param.offset + component * sizeof(T)], sizeof(T));
    }
    return value;
}

void testSavedWhileCompiling(const std::filesystem::path& file) {
    write(file, "first");
    FileWatch files;
    files.watch({file.string()});
    write(file, "second");
    files.watch({file.string()});
    check(files.changed(), "a file saved while compiling is noticed");
    check(!files.changed(), "a change is only reported once");
}

void testNames() {
    check(friendlyName("sunTurn") == "Sun turn", "a name in camel case");
    check(friendlyName("cull seen before") == "Cull seen before", "a name with spaces");
    check(friendlyName("size") == "Size" && friendlyName("").empty(), "short names");
}

void testReload(sf::Backend backend, const std::string& shaderDir) {
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / (std::string("sameframe-") + backendName(backend));
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    std::filesystem::copy_file(shaderDir + "/ui.slang", folder / "ui.slang",
                               std::filesystem::copy_options::overwrite_existing, error);
    testSavedWhileCompiling(folder / "saved.txt");
    write(folder / "shared.slang", kShared);
    write(folder / "live.slang", kShader);

    sf::ShaderCompiler compiler(folder.string());
    LiveShader shader;
    check(shader.load(compiler, backend, "live"), "first compile");
    const sf::ShaderProgram& program = shader.program();
    check(program.entryPoints.size() == 1 && program.entryPoints[0].workgroupSize[0] == 8,
          "entry point");
    check(program.groups.size() == 1 && program.groups[0].entries.size() == 2, "bindings");
    check(program.params.size() == 4 && program.paramsBytes % 16 == 0, "params");
    if (failures > 0) {
        std::fprintf(stderr, "%s", shader.messages().c_str());
        return;
    }
    check(program.params[0].group.empty() && program.params[1].group == "Paint" &&
              program.params[3].group == "Paint",
          "a group covers the values after it");
    ShaderParams params;
    params.reset({&program, 1});
    check(valueOf<float>(params, program, "size") == 0.5f &&
              valueOf<float>(params, program, "tint", 1) == 0.5f,
          "defaults");
    check(valueOf<uint32_t>(params, program, "count") == 3, "integer default");
    check(!shader.update(compiler), "no change yet");

    const std::vector<uint8_t> before = program.entryPoints[0].code;
    write(folder / "shared.slang", "public static const float kGreen = 0.75;\n");
    check(shader.update(compiler), "an imported file changed");
    check(before != program.entryPoints[0].code, "new code");

    write(folder / "live.slang", "this isn't a shader");
    check(!shader.update(compiler) && !shader.messages().empty(), "a broken file is reported");
    check(program.params.size() == 4, "the last good program stays");

    std::string moved = kShader;
    moved.replace(moved.find("[Range(0, 2, 0.5)] float size;"), 30,
                  "[Range(0, 1, 0.1)] float fresh; [Range(0, 2, 1.5)] float size;");
    write(folder / "live.slang", moved);
    check(shader.update(compiler) && shader.messages().empty(), "a fixed file recovers");
    params.reset({&program, 1});
    check(valueOf<float>(params, program, "fresh") == 0.1f, "a new value starts at its default");
    check(valueOf<float>(params, program, "size") == 0.5f, "an old value is kept when it moves");
    std::filesystem::remove_all(folder, error);
}

// fixing only the file with the mistake is enough, even if the shader has never compiled
void testBrokenImport(sf::Backend backend, const std::string& shaderDir) {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() /
                                         (std::string("sameframe-import-") + backendName(backend));
    std::error_code error;
    std::filesystem::create_directories(folder / "parts", error);
    std::filesystem::create_directories(folder / "own", error);
    std::filesystem::copy_file(shaderDir + "/ui.slang", folder / "ui.slang",
                               std::filesystem::copy_options::overwrite_existing, error);
    const char* const broken = "public static const float kGreen = oops;\n";
    write(folder / "shared.slang", broken);
    write(folder / "live.slang", kShader);
    write(folder / "own" / "mine.slang", kShader);

    sf::ShaderCompiler compiler(folder.string());
    LiveShader shader;
    LiveShader mine;
    check(!shader.load(compiler, backend, "live") && shader.isBroken(), "starts broken");
    check(!mine.load(compiler, backend, (folder / "own" / "mine.slang").string().c_str()),
          "a shader in another folder starts broken");
    check(!shader.update(compiler), "nothing was saved yet");
    write(folder / "shared.slang", kShared);
    check(shader.update(compiler) && !shader.isBroken(), "fixing an import is noticed");
    check(mine.update(compiler), "fixing an import in the shared folder is noticed");

    write(folder / "extra.slang", broken);
    write(folder / "live.slang", "import extra;\n" + kShader);
    check(!shader.update(compiler) && shader.isBroken(), "a new import is broken");
    write(folder / "extra.slang", "public static const float kExtra = 1.0;\n");
    check(shader.update(compiler) && !shader.isBroken(), "fixing a new import is noticed");

    // Slang is fine with this one, but params can't hold a matrix
    std::string included = "#include \"parts/size.slang\"\n" + kShader;
    included.replace(included.find("float size;"), 11, "float size; Size other;");
    write(folder / "parts" / "size.slang", "typedef float4x4 Size;\n");
    write(folder / "live.slang", included);
    check(!shader.update(compiler) && shader.isBroken(), "a bad param is reported");
    write(folder / "parts" / "size.slang", "typedef float Size;\n");
    check(shader.update(compiler) && !shader.isBroken(), "fixing an included file is noticed");
    std::filesystem::remove_all(folder, error);
}

void drawPanel(ShaderParams& params) {
    ImGui::SetNextWindowPos({20, 20});
    ImGui::SetNextWindowSize({300, 200});
    ImGui::Begin("Panel");
    params.drawUi();
    ImGui::End();
}

struct Pixels {
    sf::Image image;
    uint32_t pitch = 0;
};

void onPixels(sf::Result result, const void* data, uint64_t /*size*/, void* user) {
    auto* pixels = static_cast<Pixels*>(user);
    if (result != sf::Result::Ok) return;
    pixels->image =
        sf::makeImage(static_cast<const uint8_t*>(data), kWidth / 2, kHeight, pixels->pitch);
}

// draws the left or right half of the window, as two panes would
sf::Image drawHalf(sf::Device& device, UiRenderer& renderer, const Ui& ui, uint32_t x) {
    Pixels pixels;
    pixels.pitch = 1024;
    sf::TextureDesc textureDesc;
    textureDesc.name = "ui target";
    textureDesc.format = sf::Format::RGBA8Unorm;
    textureDesc.size = {kWidth / 2, kHeight, 1};
    textureDesc.usage = sf::TextureUsage::RenderTarget | sf::TextureUsage::CopySrc;
    sf::BufferDesc bufferDesc;
    bufferDesc.name = "ui readback";
    bufferDesc.size = uint64_t{pixels.pitch} * kHeight;
    bufferDesc.usage = sf::BufferUsage::CopyDst;
    bufferDesc.memory = sf::Memory::Readback;
    sf::TextureHandle texture;
    sf::TextureViewHandle view;
    sf::BufferHandle buffer;
    check(device.createTexture(textureDesc, &texture) == sf::Result::Ok, "target");
    sf::TextureViewDesc viewDesc;
    viewDesc.texture = texture;
    check(device.createTextureView(viewDesc, &view) == sf::Result::Ok, "view");
    check(device.createBuffer(bufferDesc, &buffer) == sf::Result::Ok, "readback");

    check(device.beginFrame() == sf::Result::Ok, "beginFrame");
    sf::CommandList* cmd = device.beginCommands("ui");
    sf::TextureBarrier barrier[1];
    barrier[0].texture = texture;
    barrier[0].after = sf::Access::ColorTarget;
    cmd->barrier({}, barrier);
    sf::ColorAttachment colors[1];
    colors[0].view = view;
    colors[0].clear[3] = 1.0f;
    sf::RenderPassDesc clear;
    clear.colors = colors;
    cmd->beginRenderPass(clear);
    cmd->endRenderPass();
    // the clear has to finish before the next pass loads it
    barrier[0].before = sf::Access::ColorTarget;
    cmd->barrier({}, barrier);
    renderer.record(device, *cmd, ui, view, {x, 0, kWidth / 2, kHeight});
    barrier[0].after = sf::Access::CopyRead;
    cmd->barrier({}, barrier);
    sf::BufferTextureCopy copy;
    copy.buffer = buffer;
    copy.bytesPerRow = pixels.pitch;
    copy.rowsPerImage = kHeight;
    copy.texture = texture;
    copy.size = textureDesc.size;
    cmd->copyTextureToBuffer(copy);
    sf::CommandList* const lists[] = {cmd};
    check(device.submit(lists) == sf::Result::Ok, "submit");
    check(device.readBuffer(buffer, 0, bufferDesc.size, onPixels, &pixels) == sf::Result::Ok,
          "readBuffer");
    device.endFrame();
    check(device.waitIdle() == sf::Result::Ok, "waitIdle");
    device.destroy(buffer);
    device.destroy(view);
    device.destroy(texture);
    return pixels.image;
}

uint32_t pixelAt(const sf::Image& image, uint32_t x, uint32_t y) {
    uint32_t value = 0;
    const size_t at = (size_t{y} * image.width + x) * 4;
    if (at + 4 <= image.rgba.size()) std::memcpy(&value, &image.rgba[at], 4);
    return value;
}

void testDraw(sf::Device& device, const std::string& shaderDir) {
    const sf::Backend backend = device.caps().backend;
    sf::ShaderCompiler compiler(shaderDir);
    sf::ShaderProgram program;
    std::string messages;
    check(compiler.compile(backend, "imgui", &program, &messages), messages.c_str());
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
    check(SDL_Init(SDL_INIT_VIDEO), "SDL");
    SDL_Window* window = SDL_CreateWindow("ui", kWidth, kHeight, 0);
    Ui ui;
    UiRenderer renderer;
    check(window && ui.init(window), "ui");
    check(renderer.init(device, program, sf::Format::RGBA8Unorm) == sf::Result::Ok, "renderer");
    if (failures == 0) {
        sf::ShaderProgram fake;
        fake.paramsBytes = 16;
        sf::ShaderParam param;
        param.name = "tint";
        param.isColor = true;
        param.components = 3;
        param.value[1] = 1.0f;
        fake.params = {param};
        ShaderParams params;
        params.reset({&fake, 1});
        sf::Image left;
        sf::Image right;
        // the font texture grows as new letters turn up
        for (int frame = 0; frame < 4; ++frame) {
            ui.beginFrame();
            drawPanel(params);
            if (frame > 1) ImGui::GetForegroundDrawList()->AddText({30, 250}, ~0u, "New: @#&%");
            ui.endFrame();
            left = drawHalf(device, renderer, ui, 0);
            right = drawHalf(device, renderer, ui, kWidth / 2);
        }
        constexpr uint32_t kBlack = 0xff000000;
        check(pixelAt(left, 5, 5) == kBlack, "nothing outside the panel");
        check(pixelAt(left, 150, 150) != kBlack, "the panel is on the left");
        check(pixelAt(left, 199, 150) == pixelAt(right, 0, 150), "the panel crosses the panes");
        check(pixelAt(right, 125, 150) == kBlack, "the panel ends where it should");
        std::string error;
        const std::string name = std::string("ui-") + backendName(backend);
        check(sf::savePng((name + "-left.png").c_str(), left, &error), error.c_str());
        check(sf::savePng((name + "-right.png").c_str(), right, &error), error.c_str());
    }
    renderer.shutdown(device);
    ui.shutdown();
    if (window) SDL_DestroyWindow(window);
    SDL_Quit();
}

}

int main(int argc, char** argv) {
    sf::DeviceDesc desc;
    if (argc != 3 || !parseBackend(argv[2], &desc.backend)) return 2;
    desc.log = onLog;
    desc.adapterName = testAdapter();
    Created created;
    sf::createDevice(desc, onDevice, &created);
    if (created.result == sf::Result::Unsupported) return kSkipped;
    if (!created.device) return 1;
    std::printf("%s on %s\n", backendName(desc.backend), created.device->caps().adapterName);
    testNames();
    testReload(desc.backend, argv[1]);
    testBrokenImport(desc.backend, argv[1]);
    testDraw(*created.device, argv[1]);
    sf::destroyDevice(created.device);
    return failures == 0 ? 0 : 1;
}
