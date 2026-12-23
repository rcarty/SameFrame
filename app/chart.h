#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct ChartLine {
    std::string name;
    uint32_t color = 0;  // 0xrrggbb
    std::vector<double> values;
};

// a line chart in milliseconds for the current ImGui window, with values on hover
// a width of 0 is wide enough to stand alone
void drawChart(const char* id, const std::vector<ChartLine>& lines, uint64_t firstFrame,
               float width = 0.0f, bool showsKey = true);
