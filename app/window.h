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

// child windows let the mouse through to the main window, and only work on Win32 and X11
bool createChildWindow(SDL_Window* parent, const Rect& rect, sameframe::NativeWindow* out);
void moveChildWindow(const sameframe::NativeWindow& child, const Rect& rect);
void destroyChildWindow(const sameframe::NativeWindow& child);
