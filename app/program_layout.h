#pragma once

#include <vector>

#include "sameframe/rhi.h"
#include "shader/shader_compiler.h"

// the bind group layouts for a compiled shader, without what this GPU can't do
class ProgramLayout {
public:
    sameframe::Result init(sameframe::Device& device, const sameframe::ShaderProgram& program);
    void shutdown(sameframe::Device& device);

    sameframe::BindGroupLayoutHandle group(size_t index) const { return groups_[index]; }
    sameframe::PipelineLayout pipelineLayout() const;

private:
    std::vector<sameframe::BindGroupLayoutHandle> groups_;
    uint32_t pushConstantBytes_ = 0;
    uint32_t pushConstantNativeSlot_ = 0;
    bool bindless_ = false;
};

// empty if there's no entry point like that
sameframe::ShaderCode shaderCode(const sameframe::ShaderProgram& program,
                                 sameframe::ShaderStage stage);
sameframe::ShaderCode shaderCode(const sameframe::ShaderProgram& program, const char* name);

// task can be null
void setMeshShaders(const sameframe::ShaderProgram& program, const char* task, const char* mesh,
                    sameframe::RenderPipelineDesc* out);

bool findParam(const sameframe::ShaderProgram& program, const char* name, sameframe::ParamType type,
               uint32_t* offset);

sameframe::Result createKernel(sameframe::Device& device, const sameframe::ShaderProgram& program,
                               const ProgramLayout& layout, const char* name,
                               sameframe::PipelineHandle* out);
// for a shader with one block, with the entries in the same order
sameframe::Result createGroup(sameframe::Device& device, const sameframe::ShaderProgram& program,
                              const ProgramLayout& layout,
                              sameframe::Span<sameframe::BindGroupEntry> entries,
                              sameframe::BindGroupHandle* out);
