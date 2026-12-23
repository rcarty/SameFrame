#include "layout.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr float kThinnest = 0.04f;

size_t columnCount(size_t panes) {
    constexpr size_t kMostInOneRow = 3;
    if (panes <= kMostInOneRow) return std::max<size_t>(panes, 1);
    return static_cast<size_t>(std::ceil(std::sqrt(static_cast<double>(panes))));
}

PaneLayout wholePicture(const LayoutSetup& setup) {
    PaneLayout pane;
    pane.picture = setup.area;
    pane.shown = setup.area;
    pane.clipWidth = setup.width;
    pane.clipHeight = setup.height;
    return pane;
}

PaneLayout slice(const LayoutSetup& setup, size_t index) {
    const auto edge = [&](size_t cut) {
        const float width = static_cast<float>(setup.area.width);
        return static_cast<uint32_t>(std::lround(setup.cuts[cut] * width));
    };
    PaneLayout pane = wholePicture(setup);
    const uint32_t left = index > 0 ? edge(index - 1) : 0;
    const uint32_t right = index < setup.cuts.size() ? edge(index) : setup.area.width;
    pane.shown.x += left;
    pane.shown.width = right - left;
    if (index < setup.cuts.size()) pane.clipWidth = pane.shown.x + pane.shown.width;
    return pane;
}

PaneLayout cell(const LayoutSetup& setup, size_t index) {
    const auto columns = static_cast<uint32_t>(columnCount(setup.panes));
    const uint32_t rows = (static_cast<uint32_t>(setup.panes) + columns - 1) / columns;
    const uint32_t column = static_cast<uint32_t>(index) % columns;
    const uint32_t row = static_cast<uint32_t>(index) / columns;
    PaneLayout pane = wholePicture(setup);
    // all the same size, so they can be compared
    pane.picture.width = setup.area.width / columns;
    pane.picture.height = setup.area.height / rows;
    pane.picture.x += column * pane.picture.width;
    pane.picture.y += row * pane.picture.height;
    pane.shown = pane.picture;
    // the last one fills any gap
    if (index + 1 == setup.panes) return pane;
    if (column + 1 < columns) pane.clipWidth = pane.picture.x + pane.picture.width;
    if (row + 1 < rows) pane.clipHeight = pane.picture.y + pane.picture.height;
    return pane;
}

}

std::vector<float> evenCuts(size_t panes) {
    std::vector<float> cuts;
    for (size_t i = 1; i < panes; ++i) {
        cuts.push_back(static_cast<float>(i) / static_cast<float>(panes));
    }
    return cuts;
}

void moveCut(std::vector<float>& cuts, size_t index, float to) {
    const float low = index > 0 ? cuts[index - 1] : 0.0f;
    const float high = index + 1 < cuts.size() ? cuts[index + 1] : 1.0f;
    cuts[index] = std::max(low + kThinnest, std::min(to, high - kThinnest));
}

std::vector<PaneLayout> layoutPanes(const LayoutSetup& setup) {
    std::vector<PaneLayout> out;
    for (size_t i = 0; i < setup.panes; ++i) {
        if (setup.view == PictureView::Split && setup.cuts.size() + 1 == setup.panes) {
            out.push_back(slice(setup, i));
        } else if (setup.view == PictureView::Single) {
            out.push_back(wholePicture(setup));
            out.back().visible = i == setup.single;
        } else {
            out.push_back(cell(setup, i));
        }
    }
    return out;
}
