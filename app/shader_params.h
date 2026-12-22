#pragma once

#include <cstdint>
#include <vector>

#include "shader/shader_compiler.h"

// the values behind a shader's params buffer
class ShaderParams {
public:
    // keeps the value of anything whose name and type haven't changed
    void reset(const sameframe::ShaderProgram& program);
    void drawUi();

    // laid out for this program, as offsets differ between backends
    std::vector<uint8_t> pack(const sameframe::ShaderProgram& program) const;

private:
    std::vector<sameframe::ShaderParam> params_;
    std::vector<uint8_t> bytes_;
};
