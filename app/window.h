#pragma once

#include <SDL3/SDL.h>

#include <cstdint>

#include "sameframe/rhi.h"

// in the main window's pixels
struct Rect {
    uint32_t x = 0;
    uint32_t y = 0;
    uint32_t width = 0;
    uint32_t height = 0;

    bool operator==(const Rect& o) const {
        return x == o.x && y == o.y && width == o.width && height == o.height;
    }
    bool operator!=(const Rect& o) const { return !(*this == o); }
};

// a browser only shows a frame once the page gets control back, and does nothing elsewhere
void waitForBrowser();

bool nativeWindow(SDL_Window* window, sameframe::NativeWindow* out);

// a window inside another that cuts it off, so what's on show can change without a new swapchain
struct ChildWindow {
    sameframe::NativeWindow clip;
    sameframe::NativeWindow content;
};

// child windows let the mouse through to the main window, and only work on Win32, X11 and macOS
// they start in the top left corner, behind any made before
bool createChildWindow(SDL_Window* parent, uint32_t width, uint32_t height, ChildWindow* out);
void resizeChildWindow(const ChildWindow& child, uint32_t width, uint32_t height);
void clipChildWindow(const ChildWindow& child, uint32_t width, uint32_t height);
void showChildWindow(const ChildWindow& child, bool visible);
void destroyChildWindow(const ChildWindow& child);
