#pragma once

#include <imgui.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// 0xrrggbb
namespace theme {
constexpr uint32_t kBack = 0x0e1013;
constexpr uint32_t kPanel = 0x16181c;
constexpr uint32_t kRaised = 0x272b31;
constexpr uint32_t kLine = 0x343941;
constexpr uint32_t kText = 0xe8eaed;
constexpr uint32_t kDim = 0x949ba6;
constexpr uint32_t kAccent = 0x4c8dff;
constexpr uint32_t kGood = 0x59cc73;
constexpr uint32_t kBad = 0xff7359;
constexpr uint32_t kWhite = 0xffffff;
constexpr uint32_t kBlack = 0x000000;
}

// from assets/fonts/lucide-icons.ttf
namespace icons {
constexpr const char* kDemos = "\xee\x8b\x90";
constexpr const char* kSliders = "\xee\x8a\x9a";
constexpr const char* kTimes = "\xee\x86\xbf";
constexpr const char* kCamera = "\xee\x81\xa8";
constexpr const char* kShader = "\xee\x83\x87";
constexpr const char* kRestart = "\xee\x85\x8c";
constexpr const char* kTimer = "\xee\x87\xa0";
constexpr const char* kUndo = "\xee\x8a\xa1";
constexpr const char* kSave = "\xee\x85\x91";
constexpr const char* kLocate = "\xee\x87\x9b";
}

enum class UiFont : uint8_t { Body, Bold, Mono, Icons };

struct TextStyle {
    UiFont font = UiFont::Body;
    float size = 14.0f;
    ImU32 color = ~0u;
    float align = 0.0f;  // 0 starts at the position, 0.5 is centred on it and 1 ends there
};

// sets up the fonts and colours of the current ImGui context
void setupStyle(float scale);

ImU32 packColor(uint32_t rgb, float alpha = 1.0f);
// sizes are for a 100% display, and this scales them for the one it's on
float scaled(float size);

float textWidth(const char* text, UiFont font, float size);
// `middle` is halfway up the text, and this gives back its width
float drawText(ImDrawList& draw, ImVec2 middle, const char* text, const TextStyle& style);
// a line in the current window, in one of the fonts
void showText(const char* text, UiFont font, float size, uint32_t color = theme::kText);
void showWrapped(const char* text, uint32_t color = theme::kDim);

bool toggleSwitch(const char* id, bool* on);
// a thin track as wide as the window, for any 32-bit type
bool thinSlider(const char* id, ImGuiDataType type, void* value, const void* low, const void* high,
                const char* format);
// a number at the right of the line, which can be clicked to type another
bool valueBox(const char* id, ImGuiDataType type, void* value, const void* low, const void* high,
              const char* format);

struct ButtonStyle {
    const char* icon = nullptr;
    bool isPrimary = false;
    bool showsLabel = true;  // or else it's a tooltip
};
float buttonWidth(const char* label, const ButtonStyle& style);
bool styledButton(const char* label, const ButtonStyle& style);

float segmentsWidth(const std::vector<const char*>& names);
// gives back the chosen one
size_t segmentedControl(const char* id, const std::vector<const char*>& names, size_t chosen);

// "sunTurn" becomes "Sun turn"
std::string friendlyName(const std::string& name);
