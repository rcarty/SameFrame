#include "shader_params.h"

#include <imgui.h>

#include <algorithm>
#include <cstring>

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

void setDefault(const sf::ShaderParam& param, uint8_t* out) {
    for (uint32_t i = 0; i < param.components; ++i) {
        toBits(param.type, param.value[i], out + size_t{i} * 4);
    }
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

std::vector<uint8_t> ShaderParams::pack(const sf::ShaderProgram& program) const {
    std::vector<uint8_t> bytes(program.paramsBytes);
    for (const sf::ShaderParam& param : program.params) {
        const auto known = std::find_if(params_.begin(), params_.end(), [&](const auto& other) {
            return other.name == param.name && other.type == param.type &&
                   other.components == param.components;
        });
        if (known == params_.end()) {
            setDefault(param, &bytes[param.offset]);
        } else {
            std::memcpy(&bytes[param.offset], &bytes_[known->offset], param.components * size_t{4});
        }
    }
    return bytes;
}

void ShaderParams::reset(const sf::ShaderProgram& program) {
    bytes_ = pack(program);
    params_ = program.params;
}

void ShaderParams::drawUi() {
    ImGui::PushID(this);
    for (const sf::ShaderParam& param : params_) {
        void* value = &bytes_[param.offset];
        const char* name = param.name.c_str();
        const ImGuiDataType type = dataType(param.type);
        const auto count = static_cast<int>(param.components);
        if (param.type == sf::ParamType::Bool) {
            drawBools(param, static_cast<uint32_t*>(value));
        } else if (param.isColor && count == 3) {
            ImGui::ColorEdit3(name, static_cast<float*>(value));
        } else if (param.isColor) {
            ImGui::ColorEdit4(name, static_cast<float*>(value));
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
    if (!params_.empty() && ImGui::Button("Reset")) {
        for (const sf::ShaderParam& param : params_) setDefault(param, &bytes_[param.offset]);
    }
    ImGui::PopID();
}
