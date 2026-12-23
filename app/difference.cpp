#include "difference.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <utility>

namespace sf = sameframe;

namespace {

constexpr uint32_t kMaxPixels = 512u << 10;
constexpr int kFirstId = 1 << 20;  // clear of the font textures

// the hottest colours are the reddest
int heatOf(const uint8_t* pixel) { return pixel[0] * 4 + pixel[2]; }

// keeps the hottest pixel of each square, so one bad pixel can't disappear
sf::Image shrink(const sf::Image& image) {
    uint32_t scale = 1;
    while (uint64_t{image.width / scale} * (image.height / scale) > kMaxPixels) ++scale;
    if (scale == 1) return image;
    sf::Image out;
    out.width = (image.width + scale - 1) / scale;
    out.height = (image.height + scale - 1) / scale;
    out.rgba.resize(size_t{out.width} * out.height * 4);
    for (uint32_t y = 0; y < image.height; ++y) {
        for (uint32_t x = 0; x < image.width; ++x) {
            const uint8_t* from = &image.rgba[(size_t{y} * image.width + x) * 4];
            uint8_t* to = &out.rgba[(size_t{y / scale} * out.width + x / scale) * 4];
            if (to[3] == 0 || heatOf(from) > heatOf(to)) std::copy_n(from, 4, to);
        }
    }
    return out;
}

}

DifferenceView::DifferenceView() = default;
DifferenceView::~DifferenceView() = default;

void DifferenceView::release(Item& item) {
    if (!item.texture) return;
    item.texture->SetStatus(ImTextureStatus_WantDestroy);
    item.texture->UnusedFrames = 1;
    old_.push_back(std::move(item.texture));
}

void DifferenceView::clear() {
    for (Item& item : items_) release(item);
    items_.clear();
    const auto gone = std::remove_if(old_.begin(), old_.end(), [](auto& texture) {
        if (texture->Status != ImTextureStatus_Destroyed) return false;
        ImGui::UnregisterUserTexture(texture.get());
        return true;
    });
    old_.erase(gone, old_.end());
}

const sf::CompareResult* DifferenceView::result(size_t pane) const {
    return pane < items_.size() && items_[pane].compared ? &items_[pane].result : nullptr;
}

void DifferenceView::update(size_t pane, const sf::Image& first, const sf::Image& other,
                            bool heatMap) {
    if (items_.size() <= pane) items_.resize(pane + 1);
    Item& item = items_[pane];
    sf::CompareOptions options;
    options.tolerance = tolerance;
    options.compareAlpha = false;
    sf::Image heat;
    item.result = sf::compareImages(first, other, options, heatMap ? &heat : nullptr);
    item.compared = true;
    if (!heatMap) release(item);
    if (!heatMap || !item.result.sameSize) return;
    heat = shrink(heat);
    const auto width = static_cast<int>(heat.width);
    const auto height = static_cast<int>(heat.height);
    if (item.texture && (item.texture->Width != width || item.texture->Height != height)) {
        release(item);
    }
    if (!item.texture) {
        static int nextId = kFirstId;
        item.texture = std::make_unique<ImTextureData>();
        item.texture->UniqueID = nextId++;
        item.texture->Create(ImTextureFormat_RGBA32, width, height);
        item.texture->SetStatus(ImTextureStatus_WantCreate);
        ImGui::RegisterUserTexture(item.texture.get());
    } else if (item.texture->Status == ImTextureStatus_OK) {
        item.texture->SetStatus(ImTextureStatus_WantUpdates);
    }
    std::memcpy(item.texture->GetPixels(), heat.rgba.data(), heat.rgba.size());
}

void DifferenceView::draw(size_t pane, const Rect& rect, const std::string& label) {
    if (pane >= items_.size() || !items_[pane].texture) return;
    const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
    const ImVec2 low = {static_cast<float>(rect.x) / scale.x, static_cast<float>(rect.y) / scale.y};
    const ImVec2 high = {static_cast<float>(rect.x + rect.width) / scale.x,
                         static_cast<float>(rect.y + rect.height) / scale.y};
    ImDrawList& draw = *ImGui::GetBackgroundDrawList();
    draw.PushClipRect(low, high);
    draw.AddImage(items_[pane].texture->GetTexRef(), low, high);
    const std::string text =
        describeDifference(items_[pane].result, uint64_t{rect.width} * rect.height, label);
    const ImVec2 pad = ImGui::GetStyle().WindowPadding;
    const float width = high.x - low.x - pad.x * 4.0f;
    const ImVec2 size = ImGui::CalcTextSize(text.c_str(), nullptr, false, width);
    const ImVec2 at = {low.x + pad.x * 2.0f, high.y - pad.y * 2.0f - size.y};
    draw.AddRectFilled({at.x - pad.x, at.y - pad.y}, {at.x + size.x + pad.x, at.y + size.y + pad.y},
                       ImGui::GetColorU32(ImGuiCol_WindowBg), ImGui::GetStyle().FrameRounding);
    draw.AddText(nullptr, 0.0f, at, ImGui::GetColorU32(ImGuiCol_Text), text.c_str(), nullptr,
                 width);
    draw.PopClipRect();
}

std::string describeDifference(const sf::CompareResult& result, uint64_t pixels,
                               const std::string& names) {
    if (!result.sameSize) return names + ": different sizes";
    if (result.pixelsDifferent == 0) return names + ": identical";
    return names + ": " + std::to_string(result.pixelsDifferent) + " of " + std::to_string(pixels) +
           " pixels differ, " + std::to_string(result.pixelsOver) +
           " of them over the tolerance, by up to " + std::to_string(result.maxDifference) +
           " of 255";
}
