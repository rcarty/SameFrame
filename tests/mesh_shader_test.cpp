#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "backend.h"
#include "gpu_sort/sort_harness.h"
#include "gpu_upload.h"
#include "program_layout.h"
#include "shader/shader_compiler.h"
#include "test_adapter.h"

namespace sf = sameframe;

namespace {

constexpr int kSkipped = 77;
// these match rhi_mesh.slang
constexpr uint32_t kCells = 8;
constexpr uint32_t kPerTask = 4;

constexpr uint32_t kSize = 64;
constexpr uint32_t kBytesPerRow = kSize * 4;
constexpr uint32_t kWords = kSize * kSize;
constexpr uint32_t kBlue = 200;

struct Push {
    uint32_t firstRow = 0;
    uint32_t blue = kBlue;
};

struct Log {
    int errors = 0;
    bool expected = false;
};

void onLog(sf::LogLevel level, const char* message, void* user) {
    auto* log = static_cast<Log*>(user);
    if (level == sf::LogLevel::Error) ++log->errors;
    std::fprintf(stderr, "%s%s\n", log->expected ? "expected: " : "", message);
}

bool check(bool ok, const char* what) {
    if (!ok) std::fprintf(stderr, "FAILED: %s\n", what);
    return ok;
}

bool testWithout(sf::Device& device, Log& log) {
    const uint8_t code[8] = {};
    sf::RenderPipelineDesc desc;
    desc.name = "mesh";
    desc.mesh.code = code;
    sf::PipelineHandle pipeline;
    log.expected = true;
    const sf::Result result = device.createRenderPipeline(desc, &pipeline);
    log.expected = false;
    const bool reported = log.errors == 1;
    log.errors = 0;
    return check(result == sf::Result::Unsupported && reported && !pipeline,
                 "no pipeline without Feature::MeshShader");
}

bool isKept(uint32_t cell) { return cell % 3 != 0; }

class MeshShaderTest {
public:
    explicit MeshShaderTest(sf::Device& device) : device_(device) {}

    bool run(const sf::ShaderProgram& program) {
        const bool ok = create(program) && drawAll();
        shutdown();
        return ok;
    }

private:
    bool create(const sf::ShaderProgram& program) {
        std::vector<uint32_t> keep(size_t{kCells} * kCells);
        for (uint32_t i = 0; i < keep.size(); ++i) keep[i] = isKept(i) ? 1 : 0;
        // the first is only there to be skipped
        const std::vector<sf::DispatchArgs> args = {
            {9, 9, 9}, {1, kCells, 1}, {kCells / kPerTask, 1, 1}};
        const std::vector<uint32_t> counts = {7, 1};
        const std::vector<uint32_t> zero = {0};
        GpuUpload uploads(device_);
        constexpr sf::BufferUsage kStorage = sf::BufferUsage::Storage;
        bool ok = uploads.create("mesh keep", keep, kStorage, sf::Access::GraphicsRead, &keep_) ==
                      sf::Result::Ok &&
                  uploads.create("mesh args", args, sf::BufferUsage::Indirect,
                                 sf::Access::IndirectRead, &args_) == sf::Result::Ok &&
                  uploads.create("mesh counts", counts, sf::BufferUsage::Indirect,
                                 sf::Access::IndirectRead, &counts_) == sf::Result::Ok &&
                  uploads.create("mesh drawn", zero, kStorage | sf::BufferUsage::CopySrc,
                                 sf::Access::GraphicsWrite, &drawn_) == sf::Result::Ok &&
                  uploads.finish() == sf::Result::Ok;
        ok = check(ok, "upload") && check(createStorageBuffer(device_, "mesh picture", kWords,
                                                              &picture_) == sf::Result::Ok,
                                          "picture buffer");

        sf::TextureDesc texture;
        texture.name = "mesh target";
        texture.format = sf::Format::RGBA8Unorm;
        texture.size = {kSize, kSize, 1};
        texture.usage = sf::TextureUsage::RenderTarget | sf::TextureUsage::CopySrc;
        ok = ok && check(device_.createTexture(texture, &target_) == sf::Result::Ok, "target");
        sf::TextureViewDesc view;
        view.texture = target_;
        ok = ok && check(device_.createTextureView(view, &view_) == sf::Result::Ok, "view") &&
             check(layout_.init(device_, program) == sf::Result::Ok, "layout");
        if (!ok) return false;
        sf::BindGroupEntry entries[2];
        entries[0].buffer = keep_;
        entries[1].buffer = drawn_;
        if (!check(createGroup(device_, program, layout_, entries, &group_) == sf::Result::Ok,
                   "bind group")) {
            return false;
        }

        sf::ColorTargetState targets[1];
        targets[0].format = texture.format;
        sf::RenderPipelineDesc desc;
        desc.name = "task and mesh";
        desc.task = shaderCode(program, "taskMain");
        desc.mesh = shaderCode(program, "meshMain");
        desc.fragment = shaderCode(program, "fragmentMain");
        desc.layout = layout_.pipelineLayout();
        desc.colorTargets = targets;
        ok = check(device_.createRenderPipeline(desc, &withTask_) == sf::Result::Ok, "with a task");
        desc.name = "mesh alone";
        desc.task = {};
        desc.mesh = shaderCode(program, "aloneMain");
        return check(device_.createRenderPipeline(desc, &alone_) == sf::Result::Ok, "alone") && ok;
    }

    template <typename Fn>
    bool draw(sf::PipelineHandle pipeline, uint32_t firstRow, Fn record) {
        if (!check(device_.beginFrame() == sf::Result::Ok, "beginFrame")) return false;
        sf::CommandList* cmd = device_.beginCommands("mesh");
        sf::TextureBarrier toTarget[1];
        toTarget[0].texture = target_;
        toTarget[0].after = sf::Access::ColorTarget;
        const sf::BufferBarrier again[] = {{drawn_, drawnAccess_, sf::Access::GraphicsWrite},
                                           {picture_, sf::Access::None, sf::Access::CopyWrite}};
        cmd->barrier(again, toTarget);
        sf::ColorAttachment colors[1];
        colors[0].view = view_;
        sf::RenderPassDesc pass;
        pass.name = "mesh";
        pass.colors = colors;
        cmd->beginRenderPass(pass);
        cmd->setPipeline(pipeline);
        cmd->setBindGroup(0, group_);
        const Push push = {firstRow, kBlue};
        cmd->setPushConstants(&push, sizeof(push));
        record(*cmd);
        cmd->endRenderPass();
        toTarget[0].before = sf::Access::ColorTarget;
        toTarget[0].after = sf::Access::CopyRead;
        cmd->barrier({}, toTarget);
        sf::BufferTextureCopy copy;
        copy.buffer = picture_;
        copy.bytesPerRow = kBytesPerRow;
        copy.rowsPerImage = kSize;
        copy.texture = target_;
        copy.size = {kSize, kSize, 1};
        cmd->copyTextureToBuffer(copy);
        sf::CommandList* const lists[] = {cmd};
        const bool ok = check(device_.submit(lists) == sf::Result::Ok, "submit");
        device_.endFrame();
        return ok;
    }

    template <typename Fn>
    bool compare(const char* what, uint32_t meshlets, Fn isDrawn) {
        std::vector<uint32_t> pixels;
        std::vector<uint32_t> drawn;
        if (!check(download(device_, picture_, sf::Access::CopyWrite, kWords, &pixels) ==
                           sf::Result::Ok &&
                       download(device_, drawn_, sf::Access::GraphicsWrite, 1, &drawn) ==
                           sf::Result::Ok,
                   what)) {
            return false;
        }
        drawnAccess_ = sf::Access::CopyRead;
        const uint32_t added = drawn[0] - drawnBefore_;
        drawnBefore_ = drawn[0];
        if (added != meshlets) {
            std::fprintf(stderr, "%s: %u meshlets, not %u\n", what, added, meshlets);
            return false;
        }
        for (uint32_t i = 0; i < kWords; ++i) {
            const uint32_t x = i % kSize / (kSize / kCells);
            const uint32_t y = i / kSize / (kSize / kCells);
            const uint32_t wanted = isDrawn(x, y) ? 0xff000000u | kBlue << 16 | y << 8 | x : 0;
            if (pixels[i] == wanted) continue;
            std::fprintf(stderr, "%s: pixel %u, %u is %08x, not %08x\n", what, i % kSize, i / kSize,
                         pixels[i], wanted);
            return false;
        }
        return true;
    }

    bool drawAll() {
        const auto keptIn = [](auto inDraw) {
            return [=](uint32_t x, uint32_t y) { return inDraw(x, y) && isKept(y * kCells + x); };
        };
        const auto count = [](auto isDrawn) {
            uint32_t total = 0;
            for (uint32_t i = 0; i < kCells * kCells; ++i) {
                total += isDrawn(i % kCells, i / kCells) ? 1 : 0;
            }
            return total;
        };
        constexpr uint64_t kSecond = sizeof(sf::DispatchArgs);

        bool ok = draw(alone_, 3, [](sf::CommandList& cmd) { cmd.drawMesh({kCells, 2, 1}); }) &&
                  compare("mesh alone", 0, [](uint32_t, uint32_t y) { return y == 3 || y == 4; });

        const auto everything = keptIn([](uint32_t, uint32_t) { return true; });
        ok = draw(withTask_, 0,
                  [](sf::CommandList& cmd) { cmd.drawMesh({kCells / kPerTask, kCells, 1}); }) &&
             compare("task and mesh", count(everything), everything) && ok;

        // the second draw covers some of the first one again
        const auto left = keptIn([](uint32_t x, uint32_t) { return x < kPerTask; });
        const auto top = keptIn([](uint32_t, uint32_t y) { return y == 0; });
        ok = draw(withTask_, 0,
                  [&](sf::CommandList& cmd) { cmd.drawMeshIndirect(args_, kSecond, 2); }) &&
             compare("indirect", count(left) + count(top),
                     [&](uint32_t x, uint32_t y) { return left(x, y) || top(x, y); }) &&
             ok;

        if (sf::hasAny(device_.caps().features, sf::Feature::DrawIndirectCount)) {
            ok = draw(withTask_, 0,
                      [&](sf::CommandList& cmd) {
                          cmd.drawMeshIndirectCount(args_, kSecond, counts_, sizeof(uint32_t), 2);
                      }) &&
                 compare("indirect count", count(left), left) && ok;
        }
        return ok;
    }

    void shutdown() {
        device_.destroy(withTask_);
        device_.destroy(alone_);
        device_.destroy(group_);
        layout_.shutdown(device_);
        device_.destroy(view_);
        device_.destroy(target_);
        for (const sf::BufferHandle buffer : {keep_, args_, counts_, drawn_, picture_}) {
            device_.destroy(buffer);
        }
    }

    sf::Device& device_;
    sf::BufferHandle keep_;
    sf::BufferHandle args_;
    sf::BufferHandle counts_;
    sf::BufferHandle drawn_;
    sf::BufferHandle picture_;
    sf::TextureHandle target_;
    sf::TextureViewHandle view_;
    ProgramLayout layout_;
    sf::BindGroupHandle group_;
    sf::PipelineHandle withTask_;
    sf::PipelineHandle alone_;
    sf::Access drawnAccess_ = sf::Access::GraphicsWrite;
    uint32_t drawnBefore_ = 0;
};

}

int main(int argc, char** argv) {
    sf::DeviceDesc desc;
    if (argc != 3 || !parseBackend(argv[2], &desc.backend)) return 2;
    Log log;
    desc.log = onLog;
    desc.adapterName = testAdapter();
    desc.logUser = &log;
    sf::Result result = sf::Result::NotReady;
    sf::Device* device = createDeviceNow(desc, &result);
    if (result == sf::Result::Unsupported) return kSkipped;
    if (!device) return 1;
    const char* name = backendName(desc.backend);
    bool ok = true;
    if (sf::hasAny(device->caps().features, sf::Feature::MeshShader)) {
        std::printf("%s has mesh shaders\n", name);
        sf::ShaderCompiler compiler(argv[1]);
        sf::ShaderProgram program;
        std::string messages;
        ok = compiler.compile(desc.backend, "rhi_mesh", &program, &messages);
        std::fprintf(stderr, "%s", messages.c_str());
        ok = check(ok && messages.empty(), "compiles without warnings") &&
             MeshShaderTest(*device).run(program);
    } else {
        std::printf("%s has no mesh shaders\n", name);
        ok = testWithout(*device, log);
    }
    sf::destroyDevice(device);
    return ok && log.errors == 0 ? 0 : 1;
}
