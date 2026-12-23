#pragma once

#include <vector>

#include "gltf_scene.h"
#include "sameframe/rhi.h"

// a glTF scene for rays to hit, on GPUs that can trace them
class RayScene {
public:
    // the scene's own buffers and textures, already uploaded
    struct Source {
        sameframe::BufferHandle vertices;
        sameframe::BufferHandle indices;
        std::vector<sameframe::TextureViewHandle> images;  // the last is plain white
        sameframe::Span<const sameframe::SamplerHandle> samplers;
    };

    static bool isSupported(const sameframe::Device& device);

    // outside a frame, as it submits one of its own
    sameframe::Result init(sameframe::Device& device, const Scene& scene, const Source& source);
    void shutdown(sameframe::Device& device);

    // for the rays block in gltf.slang
    sameframe::Result createBindGroup(sameframe::Device& device,
                                      sameframe::BindGroupLayoutHandle layout,
                                      sameframe::BindGroupHandle* out) const;

private:
    sameframe::Result uploadMeshes(sameframe::Device& device, const Scene& scene,
                                   const Source& source);
    sameframe::Result createAccelStructs(sameframe::Device& device, const Scene& scene);
    sameframe::Result build(sameframe::Device& device, const Scene& scene) const;

    sameframe::BufferHandle vertices_;
    sameframe::BufferHandle indices_;
    sameframe::BufferHandle meshes_;
    std::vector<sameframe::AccelStructHandle> bottomLevels_;  // one for each mesh
    sameframe::AccelStructHandle topLevel_;
};
