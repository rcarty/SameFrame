#pragma once

#include "app.h"

// both go between Ui::beginFrame() and Ui::endFrame()
void drawPanel(App& app, const Panes& panes);
void drawTimingProgress(App& app, const Pane& pane);
