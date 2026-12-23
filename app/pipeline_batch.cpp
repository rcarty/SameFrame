#include "pipeline_batch.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <thread>
#include <utility>

namespace sf = sameframe;

void PipelineBatch::add(const sf::RenderPipelineDesc& desc, sf::PipelineHandle* out) {
    Job job;
    job.desc = desc;
    job.groups.assign(desc.layout.groups.begin(), desc.layout.groups.end());
    job.buffers.assign(desc.vertexBuffers.begin(), desc.vertexBuffers.end());
    job.attributes.assign(desc.vertexAttributes.begin(), desc.vertexAttributes.end());
    job.targets.assign(desc.colorTargets.begin(), desc.colorTargets.end());
    job.out = out;
    jobs_.push_back(std::move(job));
}

sf::Result PipelineBatch::create(sf::Device& device) {
    std::atomic<size_t> next{0};
    const auto work = [&] {
        for (size_t i = next++; i < jobs_.size(); i = next++) {
            Job& job = jobs_[i];
            job.desc.layout.groups = {job.groups.data(), job.groups.size()};
            job.desc.vertexBuffers = {job.buffers.data(), job.buffers.size()};
            job.desc.vertexAttributes = {job.attributes.data(), job.attributes.size()};
            job.desc.colorTargets = {job.targets.data(), job.targets.size()};
            job.result = device.createRenderPipeline(job.desc, job.out);
        }
    };
    std::vector<std::thread> threads;
#ifndef __EMSCRIPTEN__
    const size_t wanted = std::min<size_t>(std::thread::hardware_concurrency(), jobs_.size());
    for (size_t i = 1; i < wanted; ++i) threads.emplace_back(work);
#endif
    work();
    for (std::thread& thread : threads) thread.join();

    sf::Result result = sf::Result::Ok;
    for (const Job& job : jobs_) {
        if (result == sf::Result::Ok) result = job.result;
    }
    jobs_.clear();
    return result;
}
