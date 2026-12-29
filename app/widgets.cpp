#include "widgets.h"

#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <system_error>

#include "data_files.h"

namespace {

constexpr float kControlHeight = 32.0f;
constexpr float kLabelSize = 14.0f;
constexpr float kIconSize = 16.0f;
constexpr float kSegmentPadding = 14.0f;
constexpr float kSegmentInset = 3.0f;

// found again from the font list, so there's nothing to keep in step with the context
ImFont* fontOf(UiFont font) {
    const ImVector<ImFont*>& fonts = ImGui::GetIO().Fonts->Fonts;
    const int index = std::min(static_cast<int>(font), fonts.Size - 1);
    return fonts[index];
}

ImVec4 toVec4(uint32_t rgb, float alpha = 1.0f) {
    return ImGui::ColorConvertU32ToFloat4(packColor(rgb, alpha));
}

void loadFonts() {
    constexpr std::array<const char*, 4> kFiles = {"Inter-Regular.ttf", "Inter-SemiBold.ttf",
                                                   "JetBrainsMono-Regular.ttf", "lucide-icons.ttf"};
    ImFontAtlas& atlas = *ImGui::GetIO().Fonts;
    const std::string folder = dataPath("assets/fonts/");
    std::error_code error;
    for (const char* file : kFiles) {
        if (!std::filesystem::exists(folder + file, error)) {
            atlas.Clear();
            atlas.AddFontDefaultVector();
            return;
        }
        atlas.AddFontFromFileTTF((folder + file).c_str());
    }
}

void setColors(ImVec4* colors) {
    colors[ImGuiCol_Text] = toVec4(theme::kText);
    colors[ImGuiCol_TextDisabled] = toVec4(theme::kDim);
    colors[ImGuiCol_WindowBg] = toVec4(theme::kPanel);
    colors[ImGuiCol_PopupBg] = toVec4(theme::kPanel);
    colors[ImGuiCol_Border] = toVec4(theme::kLine);
    colors[ImGuiCol_FrameBg] = toVec4(theme::kBack);
    colors[ImGuiCol_FrameBgHovered] = toVec4(theme::kRaised);
    colors[ImGuiCol_FrameBgActive] = toVec4(theme::kRaised);
    colors[ImGuiCol_TitleBg] = toVec4(theme::kPanel);
    colors[ImGuiCol_TitleBgActive] = toVec4(theme::kPanel);
    colors[ImGuiCol_ScrollbarBg] = toVec4(theme::kPanel, 0.0f);
    colors[ImGuiCol_ScrollbarGrab] = toVec4(theme::kLine);
    colors[ImGuiCol_CheckMark] = toVec4(theme::kAccent);
    colors[ImGuiCol_SliderGrab] = toVec4(theme::kAccent);
    colors[ImGuiCol_SliderGrabActive] = toVec4(theme::kAccent);
    colors[ImGuiCol_Button] = toVec4(theme::kRaised);
    colors[ImGuiCol_ButtonHovered] = toVec4(theme::kLine);
    colors[ImGuiCol_ButtonActive] = toVec4(theme::kLine);
    colors[ImGuiCol_Header] = toVec4(theme::kRaised);
    colors[ImGuiCol_HeaderHovered] = toVec4(theme::kRaised);
    colors[ImGuiCol_HeaderActive] = toVec4(theme::kLine);
    colors[ImGuiCol_Separator] = toVec4(theme::kLine);
    colors[ImGuiCol_PlotHistogram] = toVec4(theme::kAccent);
    colors[ImGuiCol_TextSelectedBg] = toVec4(theme::kAccent, 0.4f);
    colors[ImGuiCol_NavCursor] = toVec4(theme::kAccent);
    colors[ImGuiCol_ResizeGrip] = toVec4(theme::kLine);
    colors[ImGuiCol_ResizeGripHovered] = toVec4(theme::kAccent);
    colors[ImGuiCol_ResizeGripActive] = toVec4(theme::kAccent);
    colors[ImGuiCol_TableHeaderBg] = toVec4(theme::kPanel);
}

double numberOf(ImGuiDataType type, const void* value) {
    if (type == ImGuiDataType_Float) return static_cast<double>(*static_cast<const float*>(value));
    if (type == ImGuiDataType_S32) return *static_cast<const int32_t*>(value);
    return *static_cast<const uint32_t*>(value);
}

std::string shownNumber(ImGuiDataType type, const void* value, const char* format) {
    std::array<char, 64> text = {};
    ImGui::DataTypeFormatString(text.data(), static_cast<int>(text.size()), type, value, format);
    std::string out = text.data();
    if (type == ImGuiDataType_Float) return out;
    const int start = !out.empty() && out[0] == '-' ? 1 : 0;
    for (int at = static_cast<int>(out.size()) - 3; at > start; at -= 3) {
        out.insert(static_cast<size_t>(at), ",");
    }
    return out;
}

}

void setupStyle(float scale) {
    loadFonts();
    ImGuiStyle& style = ImGui::GetStyle();
    setColors(style.Colors);
    style.FontSizeBase = kLabelSize;
    style.WindowRounding = 8.0f;
    style.ChildRounding = 0.0f;
    style.PopupRounding = 6.0f;
    style.FrameRounding = 5.0f;
    style.GrabRounding = 5.0f;
    style.ScrollbarRounding = 4.0f;
    style.ScrollbarSize = 8.0f;
    style.GrabMinSize = 12.0f;
    style.WindowPadding = {16.0f, 14.0f};
    style.FramePadding = {8.0f, 6.0f};
    style.ItemSpacing = {8.0f, 8.0f};
    style.WindowBorderSize = 1.0f;
    style.WindowTitleAlign = {0.0f, 0.5f};
    style.ScaleAllSizes(scale);
    style.FontScaleDpi = scale;
}

ImU32 packColor(uint32_t rgb, float alpha) {
    return IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255,
                    static_cast<int>(std::lround(alpha * 255.0f)));
}

float scaled(float size) { return size * ImGui::GetStyle().FontScaleDpi; }

float textWidth(const char* text, UiFont font, float size) {
    return fontOf(font)->CalcTextSizeA(scaled(size), FLT_MAX, 0.0f, text).x;
}

float drawText(ImDrawList& draw, ImVec2 middle, const char* text, const TextStyle& style) {
    const float width = textWidth(text, style.font, style.size);
    const float size = scaled(style.size);
    draw.AddText(fontOf(style.font), size,
                 {std::round(middle.x - width * style.align), std::round(middle.y - size * 0.5f)},
                 style.color, text);
    return width;
}

void showText(const char* text, UiFont font, float size, uint32_t color) {
    ImGui::PushFont(fontOf(font), size);
    ImGui::PushStyleColor(ImGuiCol_Text, packColor(color));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void showWrapped(const char* text, uint32_t color) {
    ImGui::PushStyleColor(ImGuiCol_Text, packColor(color));
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

bool toggleSwitch(const char* id, bool* on) {
    const ImVec2 size = {scaled(32.0f), scaled(18.0f)};
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(id, size, ImGuiButtonFlags_EnableNav);
    if (pressed) *on = !*on;
    const float radius = size.y * 0.5f;
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.AddRectFilled(at, {at.x + size.x, at.y + size.y},
                       packColor(*on ? theme::kAccent : theme::kLine), radius);
    draw.AddCircleFilled({*on ? at.x + size.x - radius : at.x + radius, at.y + radius},
                         radius - scaled(2.5f), packColor(*on ? theme::kWhite : theme::kDim));
    return pressed;
}

bool thinSlider(const char* id, ImGuiDataType type, void* value, const void* low, const void* high,
                const char* format) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;
    ImGuiContext& context = *ImGui::GetCurrentContext();
    const ImGuiID item = window->GetID(id);
    const ImVec2 at = window->DC.CursorPos;
    const ImVec2 size = {ImGui::GetContentRegionAvail().x, scaled(20.0f)};
    const ImRect box(at, {at.x + size.x, at.y + size.y});
    ImGui::ItemSize(size);
    if (!ImGui::ItemAdd(box, item)) return false;

    const bool hovered = ImGui::ItemHoverable(box, item, 0);
    const bool clicked = hovered && ImGui::IsMouseClicked(0, ImGuiInputFlags_None, item);
    if (clicked) ImGui::SetKeyOwner(ImGuiKey_MouseLeft, item);
    if (clicked || context.NavActivateId == item) {
        ImGui::SetActiveID(item, window);
        ImGui::SetFocusID(item, window);
        ImGui::FocusWindow(window);
        context.ActiveIdUsingNavDirMask |= (1 << ImGuiDir_Left) | (1 << ImGuiDir_Right);
    }
    ImRect grab;
    const bool changed = ImGui::SliderBehavior(box, item, type, value, low, high, format,
                                               ImGuiSliderFlags_None, &grab);
    if (changed) ImGui::MarkItemEdited(item);

    const float y = box.GetCenter().y;
    const float knob = scaled(6.0f);
    const float x = std::clamp(grab.GetCenter().x, box.Min.x + knob, box.Max.x - knob);
    const double first = numberOf(type, low);
    const double last = numberOf(type, high);
    // ranges that go below zero fill from zero
    const float zero = first < 0.0 && last > 0.0
                           ? box.Min.x + size.x * static_cast<float>(-first / (last - first))
                           : box.Min.x;
    const float half = scaled(2.0f);
    ImDrawList& draw = *window->DrawList;
    ImGui::RenderNavCursor(box, item);
    draw.AddRectFilled({box.Min.x, y - half}, {box.Max.x, y + half}, packColor(theme::kLine), half);
    draw.AddRectFilled({std::min(x, zero), y - half}, {std::max(x, zero), y + half},
                       packColor(theme::kAccent), half);
    if (hovered || context.ActiveId == item) {
        draw.AddCircleFilled({x, y}, knob + scaled(3.0f), packColor(theme::kAccent, 0.3f));
    }
    draw.AddCircleFilled({x, y}, knob, packColor(theme::kWhite));
    return changed;
}

bool valueBox(const char* id, ImGuiDataType type, void* value, const void* low, const void* high,
              const char* format) {
    constexpr float kTextSize = 12.5f;
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;
    const ImGuiID item = window->GetID(id);
    const ImVec2 size = {scaled(84.0f), scaled(20.0f)};
    const ImVec2 at = {window->DC.CursorPos.x + ImGui::GetContentRegionAvail().x - size.x,
                       window->DC.CursorPos.y};
    const ImRect box(at, {at.x + size.x, at.y + size.y});
    ImGui::ItemSize(box);
    if (!ImGui::ItemAdd(box, item, nullptr, ImGuiItemFlags_Inputable)) return false;
    const bool hovered = ImGui::ItemHoverable(box, item, 0);
    const bool starts = hovered && ImGui::IsMouseClicked(0, ImGuiInputFlags_None, item);
    if (starts || ImGui::GetCurrentContext()->NavActivateId == item ||
        ImGui::TempInputIsActive(item)) {
        ImGui::PushFont(fontOf(UiFont::Mono), kTextSize);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {scaled(6.0f), scaled(3.0f)});
        const bool changed = ImGui::TempInputScalar(box, item, id, type, value, format, low, high);
        ImGui::PopStyleVar();
        ImGui::PopFont();
        return changed;
    }
    ImDrawList& draw = *window->DrawList;
    if (hovered) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
        draw.AddRectFilled({box.Min.x, box.Min.y}, {box.Max.x + scaled(5.0f), box.Max.y},
                           packColor(theme::kRaised), scaled(4.0f));
    }
    TextStyle style;
    style.font = UiFont::Mono;
    style.size = kTextSize;
    style.color = packColor(hovered ? theme::kText : theme::kDim);
    style.align = 1.0f;
    drawText(draw, {box.Max.x, box.GetCenter().y}, shownNumber(type, value, format).c_str(), style);
    return false;
}

float buttonWidth(const char* label, const ButtonStyle& style) {
    if (!style.showsLabel) return scaled(kControlHeight);
    return textWidth(label, UiFont::Bold, kLabelSize) + scaled(style.icon ? 46.0f : 28.0f);
}

bool styledButton(const char* label, const ButtonStyle& style) {
    const ImVec2 size = {buttonWidth(label, style), scaled(kControlHeight)};
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton(label, size, ImGuiButtonFlags_EnableNav);
    const bool hovered = ImGui::IsItemHovered();
    uint32_t back = hovered ? theme::kLine : theme::kRaised;
    if (style.isPrimary) back = theme::kAccent;
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.AddRectFilled(at, {at.x + size.x, at.y + size.y},
                       packColor(back, style.isPrimary && hovered ? 0.85f : 1.0f), scaled(6.0f));
    const float y = at.y + size.y * 0.5f;
    TextStyle text;
    text.color = packColor(style.isPrimary ? theme::kWhite : theme::kText);
    text.size = kIconSize;
    text.font = UiFont::Icons;
    text.align = 0.5f;
    if (style.icon) {
        const float x = style.showsLabel ? scaled(20.0f) : size.x * 0.5f;
        drawText(draw, {at.x + x, y}, style.icon, text);
    }
    if (!style.showsLabel) {
        ImGui::SetItemTooltip("%s", label);
        return pressed;
    }
    text.size = kLabelSize;
    text.font = UiFont::Bold;
    text.align = 0.0f;
    drawText(draw, {at.x + scaled(style.icon ? 33.0f : 14.0f), y}, label, text);
    return pressed;
}

float segmentsWidth(const std::vector<const char*>& names) {
    float width = scaled(kSegmentInset * 2.0f);
    for (const char* name : names) {
        width += textWidth(name, UiFont::Bold, kLabelSize) + scaled(kSegmentPadding * 2.0f);
    }
    return width;
}

size_t segmentedControl(const char* id, const std::vector<const char*>& names, size_t chosen) {
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float height = scaled(kControlHeight);
    const float inset = scaled(kSegmentInset);
    const float width = segmentsWidth(names);
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.AddRectFilled(start, {start.x + width, start.y + height}, packColor(theme::kBack),
                       scaled(6.0f));
    ImGui::PushID(id);
    float x = start.x + inset;
    for (size_t i = 0; i < names.size(); ++i) {
        const float segment =
            textWidth(names[i], UiFont::Bold, kLabelSize) + scaled(kSegmentPadding * 2.0f);
        ImGui::SetCursorScreenPos({x, start.y + inset});
        const ImVec2 size = {segment, height - inset * 2.0f};
        if (ImGui::InvisibleButton(names[i], size, ImGuiButtonFlags_EnableNav)) chosen = i;
        const bool on = i == chosen;
        if (on) {
            draw.AddRectFilled({x, start.y + inset}, {x + segment, start.y + height - inset},
                               packColor(theme::kRaised), scaled(4.0f));
        }
        TextStyle text;
        text.font = on ? UiFont::Bold : UiFont::Body;
        text.color = packColor(on || ImGui::IsItemHovered() ? theme::kText : theme::kDim);
        text.align = 0.5f;
        drawText(draw, {x + segment * 0.5f, start.y + height * 0.5f}, names[i], text);
        x += segment;
    }
    ImGui::PopID();
    ImGui::SetCursorScreenPos(start);
    ImGui::Dummy({width, height});
    return chosen;
}

std::string friendlyName(const std::string& name) {
    std::string out;
    for (const char c : name) {
        const auto letter = static_cast<unsigned char>(c);
        if (out.empty()) {
            out += static_cast<char>(std::toupper(letter));
        } else if (c == '_') {
            out += ' ';
        } else if (std::isupper(letter) != 0 &&
                   std::islower(static_cast<unsigned char>(out.back())) != 0) {
            out += ' ';
            out += static_cast<char>(std::tolower(letter));
        } else {
            out += c;
        }
    }
    return out;
}
