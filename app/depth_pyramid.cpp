#include "depth_pyramid.h"

namespace sf = sameframe;

namespace {

constexpr uint32_t kGroupSize = 8;

}

sf::Result PyramidPipelines::init(sf::Device& device, const sf::ShaderProgram& program,
                                  size_t bindings) {
    if (!hasEntries(program, 0, bindings)) return sf::Result::InvalidArgument;
    sf::Result result = layout.init(device, withPlainDepth(program, 0, 0));
    if (result == sf::Result::Ok) {
        result = createKernel(device, program, layout, "firstMain", &first);
    }
    if (result == sf::Result::Ok) {
        result = createKernel(device, program, layout, "nextMain", &next);
    }
    return result;
}

void PyramidPipelines::shutdown(sf::Device& device) {
    device.destroy(first);
    device.destroy(next);
    layout.shutdown(device);
}

sf::Result DepthPyramid::init(sf::Device& device, const char* name, uint32_t width,
                              uint32_t height) {
    uint32_t texels = 0;
    depthSize_.width = width;
    depthSize_.height = height;
    Level level = depthSize_;
    do {
        level.start = texels;
        level.width = (level.width + 1) / 2;
        level.height = (level.height + 1) / 2;
        texels += level.width * level.height;
        levels_.push_back(level);
    } while ((level.width > 1 || level.height > 1) && levels_.size() < kMaxPyramidLevels);
    sf::BufferDesc desc;
    desc.name = name;
    desc.size = uint64_t{texels} * sizeof(float);
    desc.usage = sf::BufferUsage::Storage;
    return device.createBuffer(desc, &buffer_);
}

void DepthPyramid::shutdown(sf::Device& device) {
    device.destroy(buffer_);
    *this = {};
}

void DepthPyramid::build(sf::CommandList& cmd, const PyramidPipelines& pipelines,
                         sf::BindGroupHandle group, sf::Access readers) const {
    sf::BufferBarrier barrier[] = {{buffer_, readers, sf::Access::ComputeWrite}};
    cmd.barrier(barrier, {});
    barrier[0].before = sf::Access::ComputeWrite;
    struct {
        Level from;
        Level to;
    } push;
    for (size_t i = 0; i < levels_.size(); ++i) {
        if (i > 0) cmd.barrier(barrier, {});
        push.from = i > 0 ? levels_[i - 1] : depthSize_;
        push.to = levels_[i];
        cmd.setPipeline(i == 0 ? pipelines.first : pipelines.next);
        cmd.setBindGroup(0, group);
        cmd.setPushConstants(&push, sizeof(push));
        cmd.dispatch(groupsFor(push.to.width, kGroupSize), groupsFor(push.to.height, kGroupSize),
                     1);
    }
    barrier[0].after = readers;
    cmd.barrier(barrier, {});
}
