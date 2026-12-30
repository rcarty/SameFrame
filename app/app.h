#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "camera_controllers.h"
#include "demo.h"
#include "difference.h"
#include "layout.h"
#include "pane.h"
#include "scene_files.h"
#include "shader_params.h"
#include "timing.h"
#include "ui.h"
#include "window.h"

using Panes = std::vector<std::unique_ptr<Pane>>;

// a page of the panel
enum class Section : uint8_t { Demos, Sliders, Times, Camera, Shader };

struct App {
    SDL_Window* window = nullptr;
    sameframe::OrbitController orbit;
    DemoOptions demo;
    DemoFrame frame;
    ShaderParams params;
    Ui ui;
    DifferenceView difference;
    TimingRun timing;
    uint32_t timedFrames = 0;
    uint32_t width = 0;  // without a window
    uint32_t height = 0;
    uint64_t capture = 0;
    std::vector<SceneFile> scenes;  // in the scene menu
    std::string saved;              // what the last save button did
    std::string savedSeen;
    float savedUntil = 0.0f;

    // the panel sets these, and they happen before the next frame
    std::string nextDemo;
    bool wantsTiming = false;
    bool wantsTestCase = false;

    PictureView view = PictureView::Split;
    std::vector<float> cuts;  // where the split view changes from one pane to the next
    size_t single = 0;        // the pane that the single view shows
    Section section = Section::Sliders;
    bool showsSection = true;
    bool hidesPanels = false;
    bool startsTiming = false;  // once the panes have moved
    bool showsTimes = false;
    bool running = true;
    VsyncWait vsync;

    // a shader of your own is always compared, even without the heat maps
    bool compares() const {
        return view == PictureView::Difference ||
               (demo.name == "shader" && view != PictureView::Single);
    }
    // timing needs room for its progress on every pane
    PictureView shownView() const {
        return timing.isActive() || startsTiming ? PictureView::Grid : view;
    }
};
