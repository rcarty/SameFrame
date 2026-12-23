#include "panel.h"

#include <imgui.h>

#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#include "backend.h"
#include "camera_preset.h"
#include "chart.h"

namespace sf = sameframe;

namespace {

#if defined(__EMSCRIPTEN__)
constexpr bool kCanSave = false;
#else
constexpr bool kCanSave = true;
#endif

// such as times-mpm-20261223-001500, so nothing gets replaced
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

void saveCamera(App& app) {
    const std::string name = saveName("camera", app.demo.name) + ".txt";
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
        if (kCanSave && ImGui::Button("Save numbers and graph")) saveTimes(app);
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

void drawPanel(App& app, const Panes& panes) {
    ImGui::SetNextWindowPos({10, 10}, ImGuiCond_FirstUseEver);
    ImGui::Begin("SameFrame", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
    if (ImGui::BeginCombo("demo", app.demo.name.c_str())) {
        for (const char* name : demoNames()) {
            if (ImGui::Selectable(name, app.demo.name == name)) app.nextDemo = name;
        }
        ImGui::EndCombo();
    }
    if (ImGui::Button("Restart")) app.frame.number = 0;
    if (kCanSave) {
        ImGui::SameLine();
        if (ImGui::Button("Save camera")) saveCamera(app);
    }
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
