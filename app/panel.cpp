#include "panel.h"

#include <imgui.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "backend.h"
#include "camera_preset.h"
#include "chart.h"
#include "scene_files.h"
#include "shader_check.h"

namespace sf = sameframe;

namespace {

#if defined(__EMSCRIPTEN__)
constexpr bool kIsDesktop = false;
#else
constexpr bool kIsDesktop = true;
#endif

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

void drawTimeRow(const char* name, const Panes& panes, double (*time)(const Pane&, const char*)) {
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(name);
    for (const auto& pane : panes) {
        ImGui::TableNextColumn();
        ImGui::Text("%.3f", time(*pane, name));
    }
}

double passTime(const Pane& pane, const char* name) {
    for (const PassTime& pass : pane.gpuTimer().passes()) {
        if (pass.name == name) return pass.milliseconds;
    }
    return 0.0;
}

void drawTimes(const Panes& panes) {
    if (!ImGui::BeginTable("times", static_cast<int>(panes.size()) + 1)) return;
    ImGui::TableSetupColumn("ms per frame");
    for (const auto& pane : panes) ImGui::TableSetupColumn(backendName(pane->backend()));
    ImGui::TableHeadersRow();
    drawTimeRow("CPU", panes, [](const Pane& pane, const char*) { return pane.cpuMilliseconds(); });
    drawTimeRow("GPU", panes,
                [](const Pane& pane, const char*) { return pane.gpuTimer().total(); });
    const std::vector<PassTime>& passes = panes[0]->gpuTimer().passes();
    if (passes.size() > 1) {
        for (const PassTime& pass : passes) drawTimeRow(pass.name.c_str(), panes, passTime);
    }
    ImGui::EndTable();
}

void drawLiveGraph(const Panes& panes) {
    if (!ImGui::CollapsingHeader("GPU graph")) return;
    std::vector<ChartLine> lines;
    for (const auto& pane : panes) {
        ChartLine line;
        line.name = backendName(pane->backend());
        line.color = backendColor(pane->backend(), true);
        for (const auto& frame : pane->gpuTimer().frames()) line.values.push_back(totalTime(frame));
        lines.push_back(std::move(line));
    }
    drawChart("live", lines, 0);
}

void drawTimingWindow(App& app) {
    const TimingReport& report = app.timing.report();
    ImGui::SetNextWindowPos({340, 10}, ImGuiCond_FirstUseEver);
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
        if (kIsDesktop && ImGui::Button("Save numbers and graph")) saveTimes(app);
    }
    ImGui::End();
}

void drawDifferenceOptions(App& app) {
    ImGui::Checkbox("Show differences", &app.showsDifference);
    if (!app.showsDifference) return;
    constexpr uint8_t kLow = 0;
    constexpr uint8_t kHigh = 32;
    ImGui::SliderScalar("tolerance", ImGuiDataType_U8, &app.difference.tolerance, &kLow, &kHigh);
    ImGui::TextDisabled("grey: same, blue: within tolerance, red to white: over it");
}

void drawSceneMenu(App& app) {
    if (!ImGui::BeginCombo("scene", sceneName(app.demo.scene).c_str())) return;
    if (ImGui::IsWindowAppearing()) app.scenes = findScenes();
    for (const SceneFile& scene : app.scenes) {
        ImGui::PushID(scene.path.c_str());
        if (ImGui::Selectable(scene.name.c_str(), isSameScene(scene.path, app.demo.scene))) {
            app.demo.scene = scene.path;
            app.nextDemo = "gltf";
        }
        ImGui::PopID();
    }
    ImGui::TextDisabled("drop a .glb or .gltf on the window,\nor put it in the scenes folder");
    ImGui::EndCombo();
}

void drawVerdicts(App& app, const Panes& panes) {
    constexpr ImVec4 kGood = {0.35f, 0.8f, 0.45f, 1.0f};
    constexpr ImVec4 kBad = {1.0f, 0.45f, 0.35f, 1.0f};
    ImGui::SeparatorText(app.demo.label().c_str());
    if (kIsDesktop) ImGui::TextDisabled("drop a .slang file here to run your own");
    if (std::none_of(panes.begin(), panes.end(),
                     [](const auto& pane) { return pane->isCurrent(); })) {
        ImGui::TextColored(kBad, "This shader doesn't work yet");
        return;
    }
    const std::string first = backendName(panes[0]->backend());
    bool differs = false;
    for (size_t i = 0; i < panes.size(); ++i) {
        const std::string name = backendName(panes[i]->backend());
        if (!panes[i]->isCurrent()) {
            ImGui::TextColored(kBad, "%s can't run it", name.c_str());
            differs = true;
            continue;
        }
        const sf::CompareResult* result = app.difference.result(i);
        if (i == 0 || !panes[0]->isCurrent() || !result) continue;
        const uint64_t pixels = uint64_t{panes[i]->rect().width} * panes[i]->rect().height;
        const Verdict verdict = verdictOf(*result, pixels);
        if (verdict == Verdict::Different) {
            ImGui::TextColored(kBad, "%s differs from %s, in %u pixels", name.c_str(),
                               first.c_str(), static_cast<unsigned>(result->pixelsOver));
            differs = true;
        } else {
            ImGui::TextColored(kGood, "%s %s %s", name.c_str(),
                               verdict == Verdict::Identical ? "is identical to" : "matches",
                               first.c_str());
        }
    }
    if (kIsDesktop && differs && ImGui::Button("Save test case")) app.wantsTestCase = true;
}

void drawMessages(const Panes& panes) {
    std::string last;
    for (const auto& pane : panes) {
        const std::string messages = pane->messages();
        // a broken shader usually says the same thing for every backend
        if (messages.empty() || messages == last) continue;
        last = messages;
        ImGui::SeparatorText(backendName(pane->backend()));
        ImGui::TextUnformatted(messages.c_str());
    }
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

void drawPanel(App& app, const Panes& panes) {
    ImGui::SetNextWindowPos({10, 10}, ImGuiCond_FirstUseEver);
    ImGui::Begin("SameFrame", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
    if (ImGui::BeginCombo("demo", demoTitle(app.demo.name))) {
        for (const DemoInfo& demo : demoInfos()) {
            if (ImGui::Selectable(demo.title, app.demo.name == demo.name)) app.nextDemo = demo.name;
        }
        ImGui::EndCombo();
    }
    if (kIsDesktop && app.demo.name == "gltf") drawSceneMenu(app);
    if (ImGui::Button("Restart")) app.frame.number = 0;
    if (kIsDesktop) {
        ImGui::SameLine();
        if (ImGui::Button("Save camera")) saveCamera(app);
    }
    if (app.demo.name == "shader") drawVerdicts(app, panes);
    drawTimes(panes);
    if (panes.size() > 1) ImGui::TextDisabled("rough, as the panes slow each other down");
    if (ImGui::Button("Time one at a time")) app.wantsTiming = true;
    for (const auto& pane : panes) {
        const std::string status = pane->demo() ? pane->demo()->status() : std::string();
        if (!status.empty()) {
            ImGui::Text("%s: %s", backendName(pane->backend()), status.c_str());
        }
    }
    drawLiveGraph(panes);
    if (panes.size() > 1) drawDifferenceOptions(app);
    app.params.drawUi();
    if (!app.saved.empty()) ImGui::TextWrapped("%s", app.saved.c_str());
    drawMessages(panes);
    ImGui::End();
    if (app.showsTimes) drawTimingWindow(app);
}

void drawTimingProgress(App& app, const Pane& pane) {
    const ImVec2 scale = ImGui::GetIO().DisplayFramebufferScale;
    const Rect& rect = pane.rect();
    const ImVec2 middle = {
        (static_cast<float>(rect.x) + static_cast<float>(rect.width) * 0.5f) / scale.x,
        (static_cast<float>(rect.y) + static_cast<float>(rect.height) * 0.5f) / scale.y};
    ImGui::SetNextWindowPos(middle, ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::Begin("Timing", nullptr,
                 ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoDecoration);
    ImGui::Text("Timing %s on its own", backendName(pane.backend()));
    ImGui::ProgressBar(app.timing.progress(), {ImGui::GetFontSize() * 14.0f, 0.0f});
    if (ImGui::Button("Cancel")) app.timing.shutdown();
    ImGui::End();
}
