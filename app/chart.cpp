#include "chart.h"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>

#include "timing.h"

namespace {

ImU32 packed(uint32_t color) {
    return IM_COL32((color >> 16) & 255, (color >> 8) & 255, color & 255, 255);
}

void drawKey(const ChartLine& line) {
    const float size = ImGui::GetTextLineHeight();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float y = at.y + size * 0.5f;
    ImGui::GetWindowDrawList()->AddLine({at.x, y}, {at.x + size, y}, packed(line.color), 3.0f);
    ImGui::Dummy({size, size});
    ImGui::SameLine();
    ImGui::TextUnformatted(line.name.c_str());
}

void drawTooltip(const std::vector<ChartLine>& lines, size_t index, uint64_t firstFrame) {
    if (!ImGui::BeginTooltip()) return;
    ImGui::Text("frame %s", std::to_string(firstFrame + index).c_str());
    for (const ChartLine& line : lines) {
        if (index >= line.values.size()) continue;
        drawKey(line);
        ImGui::SameLine();
        ImGui::Text("%.3f ms", line.values[index]);
    }
    ImGui::EndTooltip();
}

}

void drawChart(const char* id, const std::vector<ChartLine>& lines, uint64_t firstFrame,
               float width, bool showsKey) {
    double highest = 0.0;
    size_t count = 2;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (showsKey && i > 0) ImGui::SameLine();
        if (showsKey) drawKey(lines[i]);
        for (const double value : lines[i].values) highest = std::max(highest, value);
        count = std::max(count, lines[i].values.size());
    }
    const double top = axisTop(highest);
    const float font = ImGui::GetFontSize();
    const ImVec2 size = {width > 0.0f ? width : font * 28.0f, font * 9.0f};
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton(id, size);
    const float left = corner.x + font * 3.0f;
    const float right = corner.x + size.x - 2.0f;
    const float high = corner.y + font * 0.5f;
    const float low = corner.y + size.y - font * 0.5f;
    ImDrawList& draw = *ImGui::GetWindowDrawList();

    constexpr int kSteps = 2;
    for (int i = 0; i <= kSteps; ++i) {
        const float part = static_cast<float>(i) / kSteps;
        const float y = low + (high - low) * part;
        char label[32];
        std::snprintf(label, sizeof(label), "%.3g", top * static_cast<double>(part));
        draw.AddLine({left, y}, {right, y}, ImGui::GetColorU32(ImGuiCol_Border));
        draw.AddText({corner.x, y - font * 0.5f}, ImGui::GetColorU32(ImGuiCol_TextDisabled), label);
    }
    const float step = (right - left) / static_cast<float>(count - 1);
    for (const ChartLine& line : lines) {
        std::vector<ImVec2> points;
        points.reserve(line.values.size());
        for (const double value : line.values) {
            const auto height = static_cast<float>(value / top);
            points.push_back(
                {left + step * static_cast<float>(points.size()), low + (high - low) * height});
        }
        draw.AddPolyline(points.data(), static_cast<int>(points.size()), packed(line.color), 1.5f);
    }
    if (!ImGui::IsItemHovered()) return;
    const float at =
        std::clamp((ImGui::GetMousePos().x - left) / step, 0.0f, static_cast<float>(count - 1));
    const auto index = static_cast<size_t>(std::lround(at));
    const float x = left + step * static_cast<float>(index);
    draw.AddLine({x, high}, {x, low}, ImGui::GetColorU32(ImGuiCol_TextDisabled));
    drawTooltip(lines, index, firstFrame);
}
