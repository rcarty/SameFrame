#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "shader/shader_compiler.h"

// the values behind the params buffers of a demo's shaders, matched by name
class ShaderParams {
public:
    // sets a value by name, such as "tint" to "1,0.5,0", even before its shader is known
    bool set(const std::string& name, const std::string& text);
    // the other way round
    std::string text(const sameframe::ShaderParam& param) const;
    // false, with a message, if set() was given a name these shaders don't have
    bool checkNames(sameframe::Span<const sameframe::ShaderProgram> programs) const;

    // keeps the value of anything whose name and type haven't changed
    void reset(sameframe::Span<const sameframe::ShaderProgram> programs);
    void drawUi();
    // back to what the shaders ask for
    void setDefaults();
    bool isEmpty() const { return values_.empty(); }

    // laid out for this program, as offsets differ between backends
    std::vector<uint8_t> pack(const sameframe::ShaderProgram& program) const;

private:
    struct Value {
        sameframe::ShaderParam param;
        uint32_t bits[4] = {};
    };

    struct Override {
        std::string name;
        float value[4] = {};
        uint32_t components = 0;
    };

    void setStart(const sameframe::ShaderParam& param, uint32_t* out) const;
    const Value* find(const sameframe::ShaderParam& param) const;

    std::vector<Value> values_;
    std::vector<Override> overrides_;
};
