#pragma once

#include <SDL3/SDL.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "camera_controllers.h"
#include "demo.h"
#include "difference.h"
#include "pane.h"
#include "scene_files.h"
#include "shader_params.h"
#include "timing.h"
#include "ui.h"

using Panes = std::vector<std::unique_ptr<Pane>>;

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

    // the panel sets these, and they happen before the next frame
    std::string nextDemo;
    bool wantsTiming = false;
    bool wantsTestCase = false;

    bool showsDifference = false;
    bool showsTimes = false;
    bool running = true;

    // a shader of your own is always compared, even without the heat maps
    bool compares() const { return showsDifference || demo.name == "shader"; }
};
