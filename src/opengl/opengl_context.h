#pragma once

#include <string>

#include "sameframe/rhi.h"

namespace sameframe {

// a window's EGLSurface, or its HWND and HDC
struct OpenglWindow {
    void* surface = nullptr;
    void* window = nullptr;
};

// uses EGL on Linux and WGL on Windows, and stays on the thread that made it
class OpenglContext {
public:
    OpenglContext();
    ~OpenglContext();
    OpenglContext(const OpenglContext&) = delete;
    OpenglContext& operator=(const OpenglContext&) = delete;

    bool create(bool debug, std::string* error);

    bool openWindow(const NativeWindow& native, OpenglWindow* out);
    void closeWindow(const OpenglWindow& window);
    // draws to the window until endWindow()
    bool beginWindow(const OpenglWindow& window, bool vsync);
    bool endWindow(const OpenglWindow& window);

private:
    struct Impl;
    Impl* impl_;
};

}
