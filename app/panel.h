#pragma once

#include "app.h"

// such as times-mpm-20261223-001500, so nothing gets replaced
std::string saveName(const char* what, const std::string& demo);
std::string saveMessage(bool ok, const std::string& name);

// both go between Ui::beginFrame() and Ui::endFrame()
void drawPanel(App& app, const Panes& panes);
void drawTimingProgress(App& app, const Pane& pane);
