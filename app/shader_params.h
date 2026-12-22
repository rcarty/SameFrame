#pragma once

#include <cstdint>
#include <vector>

#include "shader/shader_compiler.h"

// the values behind the params buffers of a demo's shaders, matched by name
class ShaderParams {
public:
    // keeps the value of anything whose name and type haven't changed
    void reset(sameframe::Span<const sameframe::ShaderProgram> programs);
    void drawUi();

    // laid out for this program, as offsets differ between backends
    std::vector<uint8_t> pack(const sameframe::ShaderProgram& program) const;

private:
    struct Value {
        sameframe::ShaderParam param;
        uint32_t bits[4] = {};
    };

    const Value* find(const sameframe::ShaderParam& param) const;

    std::vector<Value> values_;
};
