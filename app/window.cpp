#include "window.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <dxgi.h>
#include <windows.h>
#elif defined(__EMSCRIPTEN__)
#include <emscripten.h>
#elif defined(__linux__)
#include <X11/Xlib.h>
#endif

namespace sf = sameframe;

#if defined(__EMSCRIPTEN__)

EM_ASYNC_JS(void, nextAnimationFrame, (), { await new Promise(requestAnimationFrame); });

void waitForBrowser() { nextAnimationFrame(); }

bool nativeWindow(SDL_Window* window, sf::NativeWindow* out) {
    out->kind = sf::NativeWindow::Kind::Canvas;
    out->canvasSelector = SDL_GetStringProperty(
        SDL_GetWindowProperties(window), SDL_PROP_WINDOW_EMSCRIPTEN_CANVAS_ID_STRING, nullptr);
    return out->canvasSelector != nullptr;
}

#else

void waitForBrowser() {}

#endif

#if !defined(_WIN32)

VsyncWait::~VsyncWait() = default;

void VsyncWait::wait(SDL_Window* /*window*/) {}

#endif

// the Mac versions are in window_mac.mm
#if !defined(__EMSCRIPTEN__) && !defined(__APPLE__)

bool nativeWindow(SDL_Window* window, sf::NativeWindow* out) {
    const SDL_PropertiesID properties = SDL_GetWindowProperties(window);
    const auto pointer = [&](const char* name) {
        return SDL_GetPointerProperty(properties, name, nullptr);
    };
    out->display = pointer(SDL_PROP_WINDOW_WIN32_INSTANCE_POINTER);
    out->window = pointer(SDL_PROP_WINDOW_WIN32_HWND_POINTER);
    if (out->window) {
        out->kind = sf::NativeWindow::Kind::Win32;
        return true;
    }
    out->display = pointer(SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER);
    out->window = pointer(SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER);
    if (out->window) {
        out->kind = sf::NativeWindow::Kind::Wayland;
        return true;
    }
    out->display = pointer(SDL_PROP_WINDOW_X11_DISPLAY_POINTER);
    out->xlibWindow = static_cast<uint64_t>(
        SDL_GetNumberProperty(properties, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0));
    out->kind = sf::NativeWindow::Kind::Xlib;
    return out->xlibWindow != 0;
}

#endif

#if defined(_WIN32)

namespace {

IDXGIOutput* findOutput(HMONITOR monitor) {
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return nullptr;
    IDXGIOutput* found = nullptr;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; !found && factory->EnumAdapters1(i, &adapter) == S_OK; ++i) {
        IDXGIOutput* output = nullptr;
        for (UINT j = 0; !found && adapter->EnumOutputs(j, &output) == S_OK; ++j) {
            DXGI_OUTPUT_DESC desc = {};
            if (SUCCEEDED(output->GetDesc(&desc)) && desc.Monitor == monitor) {
                found = output;
            } else {
                output->Release();
            }
        }
        adapter->Release();
    }
    factory->Release();
    return found;
}

// the time between two pictures on this screen
std::chrono::steady_clock::duration refreshPeriod(IDXGIOutput* output) {
    DXGI_OUTPUT_DESC desc = {};
    DEVMODEW mode = {};
    mode.dmSize = sizeof(mode);
    DWORD rate = 0;
    if (output && SUCCEEDED(output->GetDesc(&desc)) &&
        EnumDisplaySettingsW(desc.DeviceName, ENUM_CURRENT_SETTINGS, &mode)) {
        rate = mode.dmDisplayFrequency;
    }
    if (rate <= 1) rate = 60;  // 0 and 1 mean the default
    return std::chrono::duration_cast<std::chrono::steady_clock::duration>(
        std::chrono::duration<double>(1.0 / rate));
}

constexpr const wchar_t* kChildClass = L"SameFramePane";

LRESULT CALLBACK childProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_ERASEBKGND) return 1;
    return DefWindowProcW(window, message, wparam, lparam);
}

}

namespace {

HWND makeChild(HWND parent, HINSTANCE instance, uint32_t width, uint32_t height) {
    return CreateWindowExW(WS_EX_NOPARENTNOTIFY, kChildClass, L"",
                           WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0,
                           static_cast<int>(width), static_cast<int>(height), parent, nullptr,
                           instance, nullptr);
}

void resize(const sf::NativeWindow& window, uint32_t width, uint32_t height) {
    SetWindowPos(static_cast<HWND>(window.window), nullptr, 0, 0, static_cast<int>(width),
                 static_cast<int>(height), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

}

VsyncWait::~VsyncWait() {
    if (output_) output_->Release();
}

void VsyncWait::wait(SDL_Window* window) {
    constexpr uint32_t kFallback = 16;  // milliseconds
    sf::NativeWindow native;
    if (!nativeWindow(window, &native)) return;
    HMONITOR monitor =
        MonitorFromWindow(static_cast<HWND>(native.window), MONITOR_DEFAULTTONEAREST);
    if (monitor != monitor_ || !output_) {
        if (output_) output_->Release();
        output_ = findOutput(monitor);
        monitor_ = monitor;
        period_ = refreshPeriod(output_);
    }
    const auto now = std::chrono::steady_clock::now();
    if (now - last_ >= period_) {
        last_ = now;
        return;
    }
    if (output_ && SUCCEEDED(output_->WaitForVBlank())) {
        last_ = std::chrono::steady_clock::now();
        return;
    }
    // the screen was unplugged or changed
    if (output_) output_->Release();
    output_ = nullptr;
    SDL_Delay(kFallback);
    last_ = std::chrono::steady_clock::now();
}

bool createChildWindow(SDL_Window* parent, uint32_t width, uint32_t height, ChildWindow* out) {
    if (!nativeWindow(parent, &out->clip)) return false;
    out->content = out->clip;
    auto* instance = static_cast<HINSTANCE>(out->clip.display);
    WNDCLASSW info = {};
    info.lpfnWndProc = childProc;
    info.hInstance = instance;
    info.lpszClassName = kChildClass;
    // fails harmlessly after the first pane
    RegisterClassW(&info);
    HWND clip = makeChild(static_cast<HWND>(out->clip.window), instance, width, height);
    out->clip.window = clip;
    if (!clip) return false;
    SetWindowPos(clip, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    out->content.window = makeChild(clip, instance, width, height);
    if (!out->content.window) DestroyWindow(clip);
    return out->content.window != nullptr;
}

void resizeChildWindow(const ChildWindow& child, uint32_t width, uint32_t height) {
    resize(child.content, width, height);
}

void clipChildWindow(const ChildWindow& child, uint32_t width, uint32_t height) {
    resize(child.clip, width, height);
}

void showChildWindow(const ChildWindow& child, bool visible) {
    ShowWindow(static_cast<HWND>(child.clip.window), visible ? SW_SHOWNA : SW_HIDE);
}

void destroyChildWindow(const ChildWindow& child) {
    DestroyWindow(static_cast<HWND>(child.clip.window));
}

#elif defined(__linux__)

namespace {

Display* displayOf(const sf::NativeWindow& window) { return static_cast<Display*>(window.display); }

void resize(const sf::NativeWindow& window, uint32_t width, uint32_t height) {
    XResizeWindow(displayOf(window), window.xlibWindow, width, height);
    XSync(displayOf(window), False);
}

}

bool createChildWindow(SDL_Window* parent, uint32_t width, uint32_t height, ChildWindow* out) {
    if (!nativeWindow(parent, &out->clip)) return false;
    if (out->clip.kind != sf::NativeWindow::Kind::Xlib) return false;
    out->content = out->clip;
    Display* display = displayOf(out->clip);
    out->clip.xlibWindow =
        XCreateSimpleWindow(display, out->clip.xlibWindow, 0, 0, width, height, 0, 0, 0);
    out->content.xlibWindow =
        XCreateSimpleWindow(display, out->clip.xlibWindow, 0, 0, width, height, 0, 0, 0);
    // keeps the old picture until there's a new one, instead of flashing black
    XSetWindowBackgroundPixmap(display, out->clip.xlibWindow, None);
    XSetWindowBackgroundPixmap(display, out->content.xlibWindow, None);
    XLowerWindow(display, out->clip.xlibWindow);
    XMapWindow(display, out->content.xlibWindow);
    XMapWindow(display, out->clip.xlibWindow);
    XSync(display, False);
    return true;
}

void resizeChildWindow(const ChildWindow& child, uint32_t width, uint32_t height) {
    resize(child.content, width, height);
}

void clipChildWindow(const ChildWindow& child, uint32_t width, uint32_t height) {
    resize(child.clip, width, height);
}

void showChildWindow(const ChildWindow& child, bool visible) {
    if (visible) {
        XMapWindow(displayOf(child.clip), child.clip.xlibWindow);
    } else {
        XUnmapWindow(displayOf(child.clip), child.clip.xlibWindow);
    }
    XSync(displayOf(child.clip), False);
}

void destroyChildWindow(const ChildWindow& child) {
    XDestroyWindow(displayOf(child.clip), child.clip.xlibWindow);
}

#elif !defined(__APPLE__)

bool createChildWindow(SDL_Window* /*parent*/, uint32_t /*width*/, uint32_t /*height*/,
                       ChildWindow* /*out*/) {
    return false;
}

void resizeChildWindow(const ChildWindow& /*child*/, uint32_t /*width*/, uint32_t /*height*/) {}

void clipChildWindow(const ChildWindow& /*child*/, uint32_t /*width*/, uint32_t /*height*/) {}

void showChildWindow(const ChildWindow& /*child*/, bool /*visible*/) {}

void destroyChildWindow(const ChildWindow& /*child*/) {}

#endif
