#include "panel.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "backend.h"
#include "camera_preset.h"
#include "chart.h"
#include "layout.h"
#include "scene_files.h"
#include "shader_check.h"
#include "widgets.h"

namespace sf = sameframe;

namespace {

#if defined(__EMSCRIPTEN__)
constexpr bool kIsDesktop = false;
#else
constexpr bool kIsDesktop = true;
#endif

constexpr float kRailWidth = 60.0f;
constexpr float kSideWidth = 284.0f;
constexpr float kBarHeight = 52.0f;
constexpr float kMessageSeconds = 10.0f;
constexpr ImGuiWindowFlags kDocked = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                     ImGuiWindowFlags_NoSavedSettings |
                                     ImGuiWindowFlags_NoBringToFrontOnFocus;

float sideWidth(const App& app) {
    if (app.hidesPanels) return 0.0f;
    return scaled(app.showsSection ? kRailWidth + kSideWidth : kRailWidth);
}

float barHeight(const App& app) { return app.hidesPanels ? 0.0f : scaled(kBarHeight); }

// a docked window with no border of its own
void beginDocked(const char* name, ImVec2 at, ImVec2 size, uint32_t back, ImVec2 padding) {
    ImGui::SetNextWindowPos(at);
    ImGui::SetNextWindowSize(size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, padding);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, {1.0f, 1.0f});
    ImGui::PushStyleColor(ImGuiCol_WindowBg, packColor(back));
    ImGui::Begin(name, nullptr, kDocked);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(4);
}

void saveCamera(App& app) {
    const std::string name = saveName("camera", app.demo.label()) + ".txt";
    app.saved = saveMessage(sf::savePreset(name, {app.frame.camera, app.orbit.distance}), name);
}

void saveTimes(App& app) {
    const TimingReport& report = app.timing.report();
    const std::string name = saveName("times", report.demo);
    const bool ok = saveCsv(name + ".csv", report) && saveGraph(name + ".svg", report);
    app.saved = saveMessage(ok, name + ".csv") + (ok ? " and .svg" : "");
}

double cpuTime(const Pane& pane, const char* /*name*/) { return pane.cpuMilliseconds(); }

double gpuTime(const Pane& pane, const char* /*name*/) { return pane.gpuTimer().total(); }

double passTime(const Pane& pane, const char* name) {
    for (const PassTime& pass : pane.gpuTimer().passes()) {
        if (pass.name == name) return pass.milliseconds;
    }
    return 0.0;
}

void drawTimeRow(const char* label, const char* pass, const Panes& panes,
                 double (*time)(const Pane&, const char*)) {
    const float column = ImGui::GetContentRegionAvail().x / static_cast<float>(panes.size());
    ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, scaled(1.0f));
    showText(label, UiFont::Body, 13.0f, theme::kDim);
    ImGui::PopStyleVar();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float height = scaled(16.0f);
    TextStyle style;
    style.font = UiFont::Mono;
    style.size = 12.5f;
    style.color = packColor(theme::kText);
    for (size_t i = 0; i < panes.size(); ++i) {
        std::array<char, 32> text = {};
        SDL_snprintf(text.data(), text.size(), "%.3f", time(*panes[i], pass));
        drawText(*ImGui::GetWindowDrawList(),
                 {at.x + column * static_cast<float>(i), at.y + height * 0.5f}, text.data(), style);
    }
    ImGui::Dummy({0.0f, height});
}

void drawTimeNames(const Panes& panes) {
    const float column = ImGui::GetContentRegionAvail().x / static_cast<float>(panes.size());
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float height = scaled(20.0f);
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    TextStyle style;
    style.font = UiFont::Bold;
    style.size = 12.0f;
    style.color = packColor(theme::kText);
    for (size_t i = 0; i < panes.size(); ++i) {
        const sf::Backend backend = panes[i]->backend();
        const float x = at.x + column * static_cast<float>(i);
        const float y = at.y + height * 0.5f;
        drawText(draw, {x, y}, backendName(backend), style);
        const float line = at.y + height;
        draw.AddRectFilled({x, line - scaled(2.0f)}, {x + column - scaled(8.0f), line},
                           packColor(backendColor(backend, true)));
    }
    ImGui::Dummy({0.0f, height});
}

void drawLiveGraph(const Panes& panes) {
    std::vector<ChartLine> lines;
    for (const auto& pane : panes) {
        ChartLine line;
        line.name = backendName(pane->backend());
        line.color = backendColor(pane->backend(), true);
        for (const auto& frame : pane->gpuTimer().frames()) line.values.push_back(totalTime(frame));
        lines.push_back(std::move(line));
    }
    drawChart("live", lines, 0, ImGui::GetContentRegionAvail().x, false);
}

void drawTimes(App& app, const Panes& panes) {
    showText("Milliseconds a frame", UiFont::Bold, 14.0f);
    drawTimeNames(panes);
    drawTimeRow("CPU", "", panes, cpuTime);
    drawTimeRow("GPU", "", panes, gpuTime);
    const std::vector<PassTime>& passes = panes[0]->gpuTimer().passes();
    if (passes.size() > 1) {
        ImGui::Separator();
        for (const PassTime& pass : passes) {
            drawTimeRow(friendlyName(pass.name).c_str(), pass.name.c_str(), panes, passTime);
        }
    }
    ImGui::Separator();
    showText("GPU, latest frames", UiFont::Bold, 14.0f);
    drawLiveGraph(panes);
    if (panes.size() > 1) {
        showWrapped("These are rough, as the APIs slow each other down.");
    }
    if (app.timing.isComplete() && !app.showsTimes) {
        if (styledButton("Show last timing", {})) app.showsTimes = true;
    }
    for (const auto& pane : panes) {
        const std::string status = pane->demo() ? pane->demo()->status() : std::string();
        if (status.empty()) continue;
        ImGui::Separator();
        showText(backendName(pane->backend()), UiFont::Bold, 13.0f);
        showWrapped(friendlyName(status).c_str());
    }
}

void drawTimingWindow(App& app) {
    const TimingReport& report = app.timing.report();
    ImGui::SetNextWindowPos({sideWidth(app) + scaled(24.0f), scaled(60.0f)},
                            ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Timed one at a time", &app.showsTimes, ImGuiWindowFlags_AlwaysAutoResize)) {
        const std::vector<std::string> names = timeNames(report);
        const std::string shown = names.size() > 1 ? "GPU" : "CPU";
        ImGui::Text("%s at %u x %u, %s ms per frame", report.demo.c_str(), report.width,
                    report.height, shown.c_str());
        std::vector<ChartLine> lines;
        lines.reserve(report.backends.size());
        for (const BackendTimes& times : report.backends) {
            lines.push_back({backendName(times.backend), backendColor(times.backend, true),
                             frameTimes(times, shown)});
        }
        drawChart("timed", lines, report.firstFrame);
        if (ImGui::BeginTable("medians", static_cast<int>(report.backends.size()) + 1)) {
            ImGui::TableSetupColumn("median ms");
            for (const ChartLine& line : lines) ImGui::TableSetupColumn(line.name.c_str());
            ImGui::TableHeadersRow();
            for (const std::string& name : names) {
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(name.c_str());
                for (const BackendTimes& times : report.backends) {
                    ImGui::TableNextColumn();
                    ImGui::Text("%.3f", median(frameTimes(times, name)));
                }
            }
            ImGui::EndTable();
        }
        if (kIsDesktop && styledButton("Save numbers and graph", {icons::kSave})) saveTimes(app);
    }
    ImGui::End();
}

bool listItem(const char* label, bool chosen) {
    const float height = scaled(32.0f);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const ImVec2 size = {ImGui::GetContentRegionAvail().x, height};
    const bool pressed = ImGui::InvisibleButton(label, size, ImGuiButtonFlags_EnableNav);
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    const ImVec2 low = at;
    const ImVec2 high = {at.x + size.x, at.y + height};
    if (chosen || ImGui::IsItemHovered()) {
        draw.AddRectFilled(low, high, packColor(theme::kRaised, chosen ? 1.0f : 0.5f),
                           scaled(6.0f));
    }
    TextStyle style;
    style.font = chosen ? UiFont::Bold : UiFont::Body;
    style.color = packColor(theme::kText);
    draw.PushClipRect(low, high, true);
    drawText(draw, {at.x + scaled(10.0f), at.y + height * 0.5f}, label, style);
    draw.PopClipRect();
    return pressed;
}

void drawDemos(App& app) {
    ImGui::PushStyleVarY(ImGuiStyleVar_ItemSpacing, scaled(4.0f));
    for (const DemoInfo& demo : demoInfos()) {
        if (listItem(demo.title, app.demo.name == demo.name)) app.nextDemo = demo.name;
    }
    if (!kIsDesktop || app.demo.name != "gltf") {
        ImGui::PopStyleVar();
        return;
    }
    ImGui::Dummy({0.0f, scaled(4.0f)});
    ImGui::Separator();
    showText("Scene", UiFont::Bold, 14.0f);
    if (app.scenes.empty()) app.scenes = findScenes();
    for (const SceneFile& scene : app.scenes) {
        ImGui::PushID(scene.path.c_str());
        if (listItem(scene.name.c_str(), isSameScene(scene.path, app.demo.scene))) {
            app.demo.scene = scene.path;
            app.nextDemo = "gltf";
        }
        ImGui::PopID();
    }
    ImGui::Dummy({0.0f, scaled(4.0f)});
    showWrapped("Drop a .glb or .gltf file on the window, or put it in the scenes folder.");
    ImGui::PopStyleVar();
}

void drawSliders(App& app) {
    if (app.params.isEmpty()) {
        showWrapped("This demo has no sliders.");
        return;
    }
    app.params.drawUi();
    ImGui::Separator();
    if (styledButton("Reset sliders", {icons::kUndo})) app.params.setDefaults();
}

void resetCamera(App& app, const Panes& panes) {
    app.orbit = {};
    app.frame.camera = {};
    for (const auto& pane : panes) {
        if (!pane->demo()) continue;
        pane->demo()->startCamera(app.orbit, app.frame.camera);
        break;
    }
}

void drawCamera(App& app, const Panes& panes) {
    if (kIsDesktop && styledButton("Save camera", {icons::kSave})) saveCamera(app);
    if (styledButton("Reset camera", {icons::kLocate})) resetCamera(app, panes);
    ImGui::Dummy({0.0f, scaled(4.0f)});
    showWrapped(
        "Drag the picture to orbit, drag with the right button to pan, and scroll to zoom.");
    showWrapped("Press H to hide the panels.");
}

void drawVerdicts(App& app, const Panes& panes) {
    if (std::none_of(panes.begin(), panes.end(),
                     [](const auto& pane) { return pane->isCurrent(); })) {
        showWrapped("This shader doesn't work yet", theme::kBad);
        return;
    }
    const std::string first = backendName(panes[0]->backend());
    bool differs = false;
    for (size_t i = 0; i < panes.size(); ++i) {
        const std::string name = backendName(panes[i]->backend());
        if (!panes[i]->isCurrent()) {
            showWrapped((name + " can't run it").c_str(), theme::kBad);
            differs = true;
            continue;
        }
        const sf::CompareResult* result = app.difference.result(i);
        if (i == 0 || !panes[0]->isCurrent() || !result) continue;
        const Rect& picture = panes[i]->layout().picture;
        const Verdict verdict = verdictOf(*result, uint64_t{picture.width} * picture.height);
        if (verdict == Verdict::Different) {
            std::string says = name + " differs from ";
            says += first;
            says += ", in " + std::to_string(result->pixelsOver) + " pixels";
            showWrapped(says.c_str(), theme::kBad);
            differs = true;
        } else {
            const bool identical = verdict == Verdict::Identical;
            showWrapped(
                (name + (identical ? " is identical to " : " matches ")).append(first).c_str(),
                theme::kGood);
        }
    }
    if (panes.size() > 1 && app.view == PictureView::Single) {
        showWrapped("Switch to another view to compare them.");
    }
    if (kIsDesktop && differs && styledButton("Save test case", {icons::kSave})) {
        app.wantsTestCase = true;
    }
}

void drawShader(App& app, const Panes& panes) {
    if (app.demo.name == "shader") {
        showText(app.demo.label().c_str(), UiFont::Bold, 14.0f);
        drawVerdicts(app, panes);
    } else if (styledButton("Try the example", {icons::kShader})) {
        app.demo.shader.clear();
        app.nextDemo = "shader";
    }
    if (!kIsDesktop) return;
    ImGui::Dummy({0.0f, scaled(4.0f)});
    showWrapped(
        "Drop a .slang file on the window to run it on every API and see if the pictures match.");
}

bool hasMessages(const Panes& panes) {
    return std::any_of(panes.begin(), panes.end(),
                       [](const auto& pane) { return !pane->messages().empty(); });
}

void drawMessages(const Panes& panes) {
    std::string last;
    for (const auto& pane : panes) {
        const std::string messages = pane->messages();
        // a broken shader usually says the same thing for every backend
        if (messages.empty() || messages == last) continue;
        last = messages;
        showText(backendName(pane->backend()), UiFont::Bold, 13.0f, theme::kBad);
        showWrapped(messages.c_str(), theme::kText);
        ImGui::Separator();
    }
}

struct RailItem {
    Section section;
    const char* icon;
    const char* name;
};

constexpr std::array<RailItem, 5> kRail = {{{Section::Demos, icons::kDemos, "Demos"},
                                            {Section::Sliders, icons::kSliders, "Sliders"},
                                            {Section::Times, icons::kTimes, "Times"},
                                            {Section::Camera, icons::kCamera, "Camera"},
                                            {Section::Shader, icons::kShader, "Shader"}}};

void drawRailItem(App& app, const RailItem& item, bool warns) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const ImVec2 size = {scaled(52.0f), scaled(54.0f)};
    const bool on = app.showsSection && app.section == item.section;
    if (ImGui::InvisibleButton(item.name, size, ImGuiButtonFlags_EnableNav)) {
        app.showsSection = !on;
        app.section = item.section;
        app.scenes = {};  // looks for new ones
    }
    const bool hovered = ImGui::IsItemHovered();
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    if (on || hovered) {
        draw.AddRectFilled(at, {at.x + size.x, at.y + size.y},
                           packColor(theme::kRaised, on ? 1.0f : 0.5f), scaled(8.0f));
    }
    const float x = at.x + size.x * 0.5f;
    TextStyle style;
    style.align = 0.5f;
    style.font = UiFont::Icons;
    style.size = 20.0f;
    style.color = packColor(on ? theme::kAccent : theme::kDim);
    drawText(draw, {x, at.y + scaled(20.0f)}, item.icon, style);
    style.font = UiFont::Body;
    style.size = 11.5f;
    style.color = packColor(on || hovered ? theme::kText : theme::kDim);
    drawText(draw, {x, at.y + scaled(42.0f)}, item.name, style);
    if (warns) {
        draw.AddCircleFilled({x + scaled(14.0f), at.y + scaled(11.0f)}, scaled(4.0f),
                             packColor(theme::kBad));
    }
}

void drawRail(App& app, const Panes& panes) {
    const float height = ImGui::GetIO().DisplaySize.y;
    beginDocked("rail", {0.0f, 0.0f}, {scaled(kRailWidth), height}, theme::kBack,
                {scaled(4.0f), scaled(10.0f)});
    const bool warns = hasMessages(panes);
    for (const RailItem& item : kRail) {
        drawRailItem(app, item, warns && item.section == Section::Shader);
    }
    const float edge = scaled(kRailWidth);
    ImGui::GetWindowDrawList()->AddLine({edge - 0.5f, 0.0f}, {edge - 0.5f, height},
                                        packColor(theme::kLine));
    ImGui::End();
}

void drawSection(App& app, const Panes& panes) {
    const float height = ImGui::GetIO().DisplaySize.y;
    const float left = scaled(kRailWidth);
    const float right = left + scaled(kSideWidth);
    beginDocked("section", {left, 0.0f}, {right - left, height}, theme::kPanel,
                {scaled(20.0f), scaled(18.0f)});
    ImGui::GetWindowDrawList()->AddLine({right - 0.5f, 0.0f}, {right - 0.5f, height},
                                        packColor(theme::kLine));
    showText(demoTitle(app.demo.name), UiFont::Bold, 17.0f);
    ImGui::Dummy({0.0f, scaled(2.0f)});
    ImGui::Separator();
    // scrolls under the title
    if (ImGui::BeginChild("scroll")) {
        drawMessages(panes);
        switch (app.section) {
            case Section::Demos:
                drawDemos(app);
                break;
            case Section::Sliders:
                drawSliders(app);
                break;
            case Section::Times:
                drawTimes(app, panes);
                break;
            case Section::Camera:
                drawCamera(app, panes);
                break;
            case Section::Shader:
                drawShader(app, panes);
                break;
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

std::vector<const char*> backendNames(const Panes& panes) {
    std::vector<const char*> names;
    names.reserve(panes.size());
    for (const auto& pane : panes) names.push_back(backendName(pane->backend()));
    return names;
}

void drawTolerance(App& app, float width) {
    constexpr uint8_t kHigh = 32;
    const float slider = scaled(110.0f);
    constexpr const char* kKey = "Grey is the same, blue is within it, red to white is over it";
    const ImVec2 at = ImGui::GetCursorScreenPos();
    const float y = at.y + scaled(16.0f);
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    TextStyle style;
    style.color = packColor(theme::kText);
    const std::string label = "Tolerance " + std::to_string(app.difference.tolerance);
    const float text = textWidth("Tolerance 32", UiFont::Body, style.size) + scaled(10.0f);
    if (text + slider > width) return;
    drawText(draw, {at.x, y}, label.c_str(), style);
    ImGui::SetCursorScreenPos({at.x + text, at.y + scaled(6.0f)});
    if (ImGui::BeginChild("tolerance", {slider, scaled(20.0f)})) {
        int value = app.difference.tolerance;
        const int low = 0;
        const int high = kHigh;
        if (thinSlider("slider", ImGuiDataType_S32, &value, &low, &high, "%d")) {
            app.difference.tolerance = static_cast<uint8_t>(value);
        }
    }
    ImGui::EndChild();
    style.color = packColor(theme::kDim);
    style.size = 13.0f;
    const float left = text + slider + scaled(16.0f);
    if (left + textWidth(kKey, UiFont::Body, style.size) < width) {
        drawText(draw, {at.x + left, y}, kKey, style);
    }
}

void drawNote(const char* note, float width, bool alwaysShown) {
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (!alwaysShown && textWidth(note, UiFont::Body, 13.0f) > width) return;
    TextStyle style;
    style.size = 13.0f;
    style.color = packColor(alwaysShown ? theme::kText : theme::kDim);
    ImDrawList& draw = *ImGui::GetWindowDrawList();
    draw.PushClipRect(at, {at.x + width, at.y + scaled(32.0f)}, true);
    drawText(draw, {at.x, at.y + scaled(16.0f)}, note, style);
    draw.PopClipRect();
    if (alwaysShown && width > 0.0f) {
        ImGui::Dummy({width, scaled(32.0f)});
        ImGui::SetItemTooltip("%s", note);
    }
}

// a message goes away by itself
bool showsMessage(App& app) {
    if (app.saved.empty()) return false;
    const auto now = static_cast<float>(ImGui::GetTime());
    if (app.savedSeen != app.saved) {
        app.savedSeen = app.saved;
        app.savedUntil = now + kMessageSeconds;
    }
    if (now < app.savedUntil) return true;
    app.saved.clear();
    app.savedSeen.clear();
    return false;
}

void drawBar(App& app, const Panes& panes) {
    const ImVec2 window = ImGui::GetIO().DisplaySize;
    const float left = sideWidth(app);
    const float top = window.y - barHeight(app);
    beginDocked("bar", {left, top}, {std::max(window.x - left, 1.0f), barHeight(app)},
                theme::kPanel, {0.0f, 0.0f});
    ImGui::GetWindowDrawList()->AddLine({left, top + 0.5f}, {window.x, top + 0.5f},
                                        packColor(theme::kLine));
    const float y = top + scaled(10.0f);
    const float gap = scaled(8.0f);
    ButtonStyle time = {icons::kTimer, true};
    ButtonStyle restart = {icons::kRestart};
    float x = left + scaled(14.0f);
    const std::vector<const char*> views = {"Split", "Grid", "Single", "Differences"};
    const float viewsWidth = panes.size() > 1 ? segmentsWidth(views) : 0.0f;
    const bool picks = panes.size() > 1 && app.view == PictureView::Single;
    const std::vector<const char*> names = backendNames(panes);
    const float pickerWidth = picks ? segmentsWidth(names) + scaled(24.0f) : 0.0f;
    const auto buttons = [&] {
        return buttonWidth("Restart", restart) + buttonWidth("Time one at a time", time) + gap;
    };
    if (x + viewsWidth + pickerWidth + gap + buttons() + scaled(14.0f) > window.x) {
        time.showsLabel = false;
        restart.showsLabel = false;
    }
    const float buttonsLeft = window.x - scaled(14.0f) - buttons();
    if (panes.size() > 1) {
        ImGui::SetCursorScreenPos({x, y});
        app.view = static_cast<PictureView>(
            segmentedControl("view", views, static_cast<size_t>(app.view)));
        x += viewsWidth + scaled(16.0f);
    }
    const float room = std::max(buttonsLeft - x - scaled(16.0f), 0.0f);
    ImGui::SetCursorScreenPos({x, y});
    if (showsMessage(app)) {
        drawNote(app.saved.c_str(), room, true);
    } else if (panes.size() > 1) {
        if (app.view == PictureView::Difference) drawTolerance(app, room);
        if (app.view == PictureView::Single) {
            if (segmentsWidth(names) <= room) {
                app.single = segmentedControl("backend", names, app.single);
            } else if (styledButton(names[app.single], {})) {
                app.single = (app.single + 1) % names.size();
            }
        }
        if (app.view == PictureView::Split) {
            drawNote("Drag a line to compare. Any mismatch shows up at the join.", room, false);
        }
    }
    ImGui::SetCursorScreenPos({buttonsLeft, y});
    if (styledButton("Restart", restart)) app.frame.number = 0;
    ImGui::SetCursorScreenPos({buttonsLeft + buttonWidth("Restart", restart) + gap, y});
    if (styledButton("Time one at a time", time)) app.wantsTiming = true;
    ImGui::End();
}

struct Corners {
    ImVec2 low;
    ImVec2 high;
};

// in ImGui's units
Corners cornersOf(const Rect& rect) {
    const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
    return {{static_cast<float>(rect.x) / scale.x, static_cast<float>(rect.y) / scale.y},
            {static_cast<float>(rect.x + rect.width) / scale.x,
             static_cast<float>(rect.y + rect.height) / scale.y}};
}

// its name and time, readable over any picture
void drawPaneName(const Pane& pane) {
    const auto [low, high] = cornersOf(pane.layout().shown);
    ImDrawList& draw = *ImGui::GetBackgroundDrawList();
    std::array<char, 32> time = {};
    SDL_snprintf(time.data(), time.size(), "%.3f ms", pane.gpuTimer().total());
    const char* name = backendName(pane.backend());
    const float nameWidth = textWidth(name, UiFont::Bold, 13.0f);
    const float timeWidth = textWidth(time.data(), UiFont::Mono, 12.0f);
    const bool showsTime =
        !pane.gpuTimer().passes().empty() && nameWidth + timeWidth + scaled(80.0f) < high.x - low.x;
    const ImVec2 at = {low.x + scaled(14.0f), low.y + scaled(14.0f)};
    const float width = scaled(38.0f) + nameWidth + (showsTime ? timeWidth + scaled(14.0f) : 0.0f);
    const float height = scaled(28.0f);
    const float y = at.y + height * 0.5f;
    draw.PushClipRect(low, high);
    draw.AddRectFilled(at, {at.x + width, at.y + height}, packColor(theme::kBack, 0.82f),
                       scaled(6.0f));
    draw.AddCircleFilled({at.x + scaled(14.0f), y}, scaled(4.5f),
                         packColor(backendColor(pane.backend(), true)));
    TextStyle style;
    style.font = UiFont::Bold;
    style.size = 13.0f;
    style.color = packColor(theme::kText);
    drawText(draw, {at.x + scaled(26.0f), y}, name, style);
    if (showsTime) {
        style.font = UiFont::Mono;
        style.size = 12.0f;
        drawText(draw, {at.x + scaled(40.0f) + nameWidth, y}, time.data(), style);
    }
    draw.PopClipRect();
}

// the line between this slice and the next
void drawCut(App& app, const Pane& pane, size_t index) {
    const auto [low, high] = cornersOf(pane.layout().shown);
    const auto [pictureLow, pictureHigh] = cornersOf(pane.layout().picture);
    const float x = high.x;
    const float reach = scaled(10.0f);
    ImGui::PushID(static_cast<int>(index));
    ImGui::SetNextWindowPos({x - reach, low.y});
    ImGui::SetNextWindowSize({reach * 2.0f, std::max(high.y - low.y, 1.0f)});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, {1.0f, 1.0f});
    const std::string name = "cut" + std::to_string(index);
    ImGui::Begin(name.c_str(), nullptr, kDocked | ImGuiWindowFlags_NoBackground);
    ImGui::InvisibleButton("line", ImGui::GetWindowSize());
    const bool active = ImGui::IsItemActive();
    const bool hot = active || ImGui::IsItemHovered();
    if (hot) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 0.0f)) {
        moveCut(app.cuts, index,
                (ImGui::GetMousePos().x - pictureLow.x) / (pictureHigh.x - pictureLow.x));
    }
    if (hot && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        app.cuts = evenCuts(app.cuts.size() + 1);
    }
    ImGui::End();
    ImGui::PopStyleVar(3);
    ImGui::PopID();

    ImDrawList& draw = *ImGui::GetBackgroundDrawList();
    const float y = (low.y + high.y) * 0.5f;
    const ImVec2 half = {scaled(12.0f), scaled(17.0f)};
    const float thin = scaled(1.0f);
    draw.AddRectFilled({x - thin, low.y}, {x + thin, high.y},
                       packColor(theme::kWhite, hot ? 1.0f : 0.75f));
    draw.AddRectFilled({x - half.x, y - half.y}, {x + half.x, y + half.y},
                       packColor(hot ? theme::kAccent : theme::kWhite), half.x);
    const ImU32 arrow = packColor(hot ? theme::kWhite : theme::kLine);
    const float tip = scaled(8.0f);
    const float base = scaled(3.0f);
    const float tall = scaled(4.5f);
    draw.AddTriangleFilled({x - tip, y}, {x - base, y - tall}, {x - base, y + tall}, arrow);
    draw.AddTriangleFilled({x + tip, y}, {x + base, y + tall}, {x + base, y - tall}, arrow);
}

}

std::string saveName(const char* what, const std::string& demo) {
    SDL_Time now = 0;
    SDL_DateTime date = {};
    SDL_GetCurrentTime(&now);
    SDL_TimeToDateTime(now, &date, true);
    char stamp[64];
    SDL_snprintf(stamp, sizeof(stamp), "%04d%02d%02d-%02d%02d%02d", date.year, date.month, date.day,
                 date.hour, date.minute, date.second);
    return std::string(what) + "-" + demo + "-" + stamp;
}

std::string saveMessage(bool ok, const std::string& name) {
    std::error_code error;
    const std::filesystem::path path = std::filesystem::absolute(name, error);
    return (ok ? "Saved " : "Can't write ") + path.string();
}

Rect pictureArea(const App& app) {
    const ImGuiIO& io = ImGui::GetIO();
    const ImVec2 scale = io.DisplayFramebufferScale;
    const auto pixels = [](float size) {
        return static_cast<uint32_t>(std::lround(std::max(size, 0.0f)));
    };
    Rect area;
    area.x = pixels(sideWidth(app) * scale.x);
    area.width =
        pixels(io.DisplaySize.x * scale.x) - std::min(area.x, pixels(io.DisplaySize.x * scale.x));
    area.height = pixels((io.DisplaySize.y - barHeight(app)) * scale.y);
    return area;
}

void drawPanel(App& app, const Panes& panes) {
    if (!app.hidesPanels) {
        // also just before it starts, as most panes keep that picture
        ImGui::BeginDisabled(app.timing.isActive() || app.startsTiming);
        drawRail(app, panes);
        if (app.showsSection) drawSection(app, panes);
        drawBar(app, panes);
        ImGui::EndDisabled();
    }
    if (app.showsTimes) drawTimingWindow(app);
}

void drawPaneNames(App& app, const Panes& panes) {
    if (app.shownView() == PictureView::Split) {
        for (size_t i = 0; i + 1 < panes.size(); ++i) drawCut(app, *panes[i], i);
    }
    for (const auto& pane : panes) {
        if (pane->layout().visible) drawPaneName(*pane);
    }
}

void drawTimingProgress(App& app, const Pane& pane) {
    const auto [low, high] = cornersOf(pane.layout().shown);
    ImGui::SetNextWindowPos({(low.x + high.x) * 0.5f, (low.y + high.y) * 0.5f}, ImGuiCond_Always,
                            {0.5f, 0.5f});
    ImGui::Begin("Timing", nullptr,
                 ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDecoration);
    ImGui::Text("Timing %s on its own", backendName(pane.backend()));
    ImGui::ProgressBar(app.timing.progress(), {ImGui::GetFontSize() * 14.0f, 0.0f});
    if (styledButton("Cancel", {})) app.timing.shutdown();
    ImGui::End();
}
