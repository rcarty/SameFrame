#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "image/compare.h"
#include "image/image.h"
#include "window.h"

struct ImTextureData;

// shows how each pane's picture differs from the first one's, as heat maps drawn by ImGui
class DifferenceView {
public:
    DifferenceView();
    ~DifferenceView();
    DifferenceView(const DifferenceView&) = delete;
    DifferenceView& operator=(const DifferenceView&) = delete;

    // these three go between Ui::beginFrame() and Ui::endFrame()
    // `pane` counts from 0, which is the one the others are compared with
    // only draw() needs the heat map
    void update(size_t pane, const sameframe::Image& first, const sameframe::Image& other,
                bool heatMap);
    void draw(size_t pane, const Rect& rect, const std::string& label);
    void clear();
    // null until there's been a comparison
    const sameframe::CompareResult* result(size_t pane) const;

    uint8_t tolerance = 2;

private:
    struct Item {
        std::unique_ptr<ImTextureData> texture;
        sameframe::CompareResult result;
        bool compared = false;
    };

    void release(Item& item);

    std::vector<Item> items_;
    // the renderers have to let go of these first
    std::vector<std::unique_ptr<ImTextureData>> old_;
};

std::string describeDifference(const sameframe::CompareResult& result, uint64_t pixels,
                               const std::string& names);
