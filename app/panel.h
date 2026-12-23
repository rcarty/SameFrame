#pragma once

#include "app.h"

// such as times-mpm-20261223-001500, so nothing gets replaced
std::string saveName(const char* what, const std::string& demo);
std::string saveMessage(bool ok, const std::string& name);

// the rest go between Ui::beginFrame() and Ui::endFrame()
// what the panels leave for pictures, in pixels
Rect pictureArea(const App& app);
void drawPanel(App& app, const Panes& panes);
// over the pictures, with the lines to drag in the split view
void drawPaneNames(App& app, const Panes& panes);
void drawTimingProgress(App& app, const Pane& pane);
