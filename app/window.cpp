#include "window.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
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
