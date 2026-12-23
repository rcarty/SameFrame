#include "shader_params.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace sf = sameframe;

namespace {

ImGuiDataType dataType(sf::ParamType type) {
    switch (type) {
        case sf::ParamType::Int:
            return ImGuiDataType_S32;
        case sf::ParamType::Uint:
        case sf::ParamType::Bool:
            return ImGuiDataType_U32;
        default:
            return ImGuiDataType_Float;
    }
}

void toBits(sf::ParamType type, float value, void* out) {
    if (type == sf::ParamType::Float) {
        std::memcpy(out, &value, 4);
    } else if (type == sf::ParamType::Int) {
        const auto number = static_cast<int32_t>(value);
        std::memcpy(out, &number, 4);
    } else {
        const auto number = static_cast<uint32_t>(std::max(value, 0.0f));
        std::memcpy(out, &number, 4);
    }
}

void setDefault(const sf::ShaderParam& param, uint32_t* out) {
    for (uint32_t i = 0; i < param.components; ++i) toBits(param.type, param.value[i], &out[i]);
}

void drawBools(const sf::ShaderParam& param, uint32_t* values) {
    for (uint32_t i = 0; i < param.components; ++i) {
        ImGui::PushID(static_cast<int>(i));
        bool on = values[i] != 0;
        if (i > 0) ImGui::SameLine();
        const bool last = i + 1 == param.components;
        if (ImGui::Checkbox(last ? param.name.c_str() : "##", &on)) values[i] = on ? 1 : 0;
        ImGui::PopID();
    }
}

}

bool ShaderParams::set(const std::string& name, const std::string& text) {
    Override item;
    item.name = name;
    const char* at = text.c_str();
    while (item.components < 4) {
        char* end = nullptr;
        item.value[item.components++] = std::strtof(at, &end);
        if (end == at) return false;
        at = end;
        if (*at != ',') break;
        ++at;
    }
    if (name.empty() || *at != 0) return false;
    overrides_.push_back(item);
    return true;
}

std::string ShaderParams::text(const sf::ShaderParam& param) const {
    uint32_t bits[4] = {};
    setStart(param, bits);
    if (const Value* known = find(param)) std::copy_n(known->bits, 4, bits);
    std::string out;
    for (uint32_t i = 0; i < param.components; ++i) {
        char number[32];
        if (param.type == sf::ParamType::Float) {
            float value = 0.0f;
            std::memcpy(&value, &bits[i], sizeof(value));
            std::snprintf(number, sizeof(number), "%.9g", static_cast<double>(value));
        } else if (param.type == sf::ParamType::Int) {
            std::snprintf(number, sizeof(number), "%d", static_cast<int>(bits[i]));
        } else {
            std::snprintf(number, sizeof(number), "%u", bits[i]);
        }
        out += (i > 0 ? "," : "") + std::string(number);
    }
    return out;
}

bool ShaderParams::checkNames(sf::Span<const sf::ShaderProgram> programs) const {
    bool ok = true;
    for (const Override& item : overrides_) {
        bool known = false;
        for (const sf::ShaderProgram& program : programs) {
            for (const sf::ShaderParam& param : program.params) {
                known = known || (param.name == item.name && param.components == item.components);
            }
        }
        if (known) continue;
        std::fprintf(stderr, "no slider called %s with %u values\n", item.name.c_str(),
                     item.components);
        ok = false;
    }
    return ok;
}

void ShaderParams::setStart(const sf::ShaderParam& param, uint32_t* out) const {
    setDefault(param, out);
    for (const Override& item : overrides_) {
        if (item.name != param.name || item.components != param.components) continue;
        for (uint32_t i = 0; i < param.components; ++i) toBits(param.type, item.value[i], &out[i]);
    }
}

const ShaderParams::Value* ShaderParams::find(const sf::ShaderParam& param) const {
    for (const Value& value : values_) {
        if (value.param.name == param.name && value.param.type == param.type &&
            value.param.components == param.components) {
            return &value;
        }
    }
    return nullptr;
}

std::vector<uint8_t> ShaderParams::pack(const sf::ShaderProgram& program) const {
    std::vector<uint8_t> bytes(program.paramsBytes);
    for (const sf::ShaderParam& param : program.params) {
        uint32_t bits[4] = {};
        setStart(param, bits);
        const Value* known = find(param);
        std::memcpy(&bytes[param.offset], known ? known->bits : bits, param.components * size_t{4});
    }
    return bytes;
}

void ShaderParams::reset(sf::Span<const sf::ShaderProgram> programs) {
    ShaderParams next;
    for (const sf::ShaderProgram& program : programs) {
        for (const sf::ShaderParam& param : program.params) {
            if (next.find(param)) continue;
            Value value;
            setStart(param, value.bits);
            if (const Value* old = find(param)) value = *old;
            value.param = param;
            next.values_.push_back(std::move(value));
        }
    }
    values_ = std::move(next.values_);
}

void ShaderParams::drawUi() {
    ImGui::PushID(this);
    for (Value& item : values_) {
        const sf::ShaderParam& param = item.param;
        uint32_t* value = item.bits;
        const char* name = param.name.c_str();
        const ImGuiDataType type = dataType(param.type);
        const auto count = static_cast<int>(param.components);
        if (param.type == sf::ParamType::Bool) {
            drawBools(param, value);
        } else if (param.isColor && count == 3) {
            ImGui::ColorEdit3(name, reinterpret_cast<float*>(value));
        } else if (param.isColor) {
            ImGui::ColorEdit4(name, reinterpret_cast<float*>(value));
        } else if (param.hasRange) {
            uint32_t low = 0;
            uint32_t high = 0;
            toBits(param.type, param.min, &low);
            toBits(param.type, param.max, &high);
            ImGui::SliderScalarN(name, type, value, count, &low, &high);
        } else {
            ImGui::DragScalarN(name, type, value, count, 0.01f);
        }
    }
    if (!values_.empty() && ImGui::Button("Reset sliders")) {
        for (Value& item : values_) setDefault(item.param, item.bits);
    }
    ImGui::PopID();
}
