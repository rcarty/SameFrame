#pragma once

#include <SDL3/SDL.h>

#include <chrono>
#include <cstdint>

#include "sameframe/rhi.h"

struct IDXGIOutput;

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

// one wait for every pane, as they drift apart when each has its own queue for the screen
class VsyncWait {
public:
#if defined(_WIN32)
    static constexpr bool kSupported = true;
    ~VsyncWait();
#else
    static constexpr bool kSupported = false;
    ~VsyncWait() = default;
#endif

    VsyncWait() = default;
    VsyncWait(const VsyncWait&) = delete;
    VsyncWait& operator=(const VsyncWait&) = delete;

    // waits for the screen that the window is on, unless the last frame was already too slow
    void wait(SDL_Window* window);

#if defined(_WIN32)
private:
    void* monitor_ = nullptr;
    IDXGIOutput* output_ = nullptr;
    std::chrono::steady_clock::duration period_ = {};
    std::chrono::steady_clock::time_point last_;
#endif
};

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
