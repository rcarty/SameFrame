#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "window.h"

enum class PictureView : uint8_t { Split, Grid, Single, Difference };

// where a pane's picture goes, and the part of its window that isn't cut off
// earlier panes are in front, so each one only has to reach its right and bottom edges
struct PaneLayout {
    Rect picture;
    Rect shown;  // the part of the picture nothing else covers
    uint32_t clipWidth = 0;
    uint32_t clipHeight = 0;
    bool visible = true;
};

struct LayoutSetup {
    PictureView view = PictureView::Split;
    size_t panes = 1;
    size_t single = 0;        // the one PictureView::Single shows
    std::vector<float> cuts;  // from 0 to 1 across the area, one fewer than there are panes
    Rect area;                // for pictures
    uint32_t width = 0;       // of the window
    uint32_t height = 0;
};

std::vector<float> evenCuts(size_t panes);
// keeps each slice wide enough to grab
void moveCut(std::vector<float>& cuts, size_t index, float to);

std::vector<PaneLayout> layoutPanes(const LayoutSetup& setup);
