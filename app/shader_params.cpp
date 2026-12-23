#include "shader_params.h"

#include <imgui.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

#include "widgets.h"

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

bool isSwitch(const sf::ShaderParam& param) {
    if (param.type == sf::ParamType::Bool) return true;
    return param.type != sf::ParamType::Float && param.hasRange && param.min == 0.0f &&
           param.max == 1.0f;
}

const char* formatOf(const sf::ShaderParam& param) {
    if (param.type == sf::ParamType::Int) return "%d";
    if (param.type != sf::ParamType::Float) return "%u";
    constexpr float kWide = 100.0f;
    constexpr float kNarrow = 0.5f;
    const float range = param.hasRange ? param.max - param.min : 1.0f;
    if (range > kWide) return "%.0f";
    return range <= kNarrow ? "%.3f" : "%.2f";
}

void drawSwitches(const sf::ShaderParam& param, uint32_t* values) {
    const float width = ImGui::GetContentRegionAvail().x;
    const float left = ImGui::GetCursorPosX();
    ImGui::TextUnformatted(friendlyName(param.name).c_str());
    for (uint32_t i = 0; i < param.components; ++i) {
        const auto fromRight = static_cast<float>(param.components - i);
        ImGui::SameLine(left + width - scaled(40.0f) * fromRight + scaled(8.0f));
        ImGui::PushID(static_cast<int>(i));
        bool on = values[i] != 0;
        if (toggleSwitch("on", &on)) values[i] = on ? 1 : 0;
        ImGui::PopID();
    }
}

void drawSliders(const sf::ShaderParam& param, uint32_t* values) {
    const ImGuiDataType type = dataType(param.type);
    const char* format = formatOf(param);
    uint32_t low = 0;
    uint32_t high = 0;
    toBits(param.type, param.min, &low);
    toBits(param.type, param.max, &high);
    for (uint32_t i = 0; i < param.components; ++i) {
        constexpr const char* kParts[] = {" x", " y", " z", " w"};
        ImGui::PushID(static_cast<int>(i));
        const std::string name = friendlyName(param.name) + (param.components > 1 ? kParts[i] : "");
        ImGui::BeginGroup();
        ImGui::TextUnformatted(name.c_str());
        ImGui::SameLine();
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() - scaled(2.0f));
        valueBox("value", type, &values[i], &low, &high, format);
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() - ImGui::GetStyle().ItemSpacing.y);
        thinSlider("slider", type, &values[i], &low, &high, format);
        ImGui::EndGroup();
        ImGui::PopID();
    }
}

void drawValue(const sf::ShaderParam& param, uint32_t* values) {
    if (isSwitch(param)) {
        drawSwitches(param, values);
        return;
    }
    if (param.hasRange) {
        drawSliders(param, values);
        return;
    }
    ImGui::TextUnformatted(friendlyName(param.name).c_str());
    ImGui::SetNextItemWidth(-1.0f);
    auto* numbers = reinterpret_cast<float*>(values);
    if (param.isColor && param.components == 3) {
        ImGui::ColorEdit3("##color", numbers);
    } else if (param.isColor) {
        ImGui::ColorEdit4("##color", numbers);
    } else {
        ImGui::DragScalarN("##value", dataType(param.type), values,
                           static_cast<int>(param.components), 0.01f);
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
    std::vector<std::string> groups;
    for (const Value& item : values_) {
        const std::string& group = item.param.group;
        if (std::find(groups.begin(), groups.end(), group) == groups.end()) groups.push_back(group);
    }
    ImGui::PushID(this);
    for (const std::string& group : groups) {
        if (&group != groups.data()) {
            ImGui::Dummy({0.0f, scaled(2.0f)});
            ImGui::Separator();
            ImGui::Dummy({0.0f, scaled(2.0f)});
        }
        if (!group.empty()) showText(group.c_str(), UiFont::Bold, 14.0f);
        for (Value& item : values_) {
            if (item.param.group != group) continue;
            ImGui::PushID(item.param.name.c_str());
            ImGui::BeginGroup();
            drawValue(item.param, item.bits);
            ImGui::EndGroup();
            ImGui::PopID();
        }
    }
    ImGui::PopID();
}

void ShaderParams::setDefaults() {
    for (Value& item : values_) setDefault(item.param, item.bits);
}
