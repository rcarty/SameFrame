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

bool createChildWindow(SDL_Window* parent, const Rect& rect, sf::NativeWindow* out) {
    if (!nativeWindow(parent, out)) return false;
    auto* instance = static_cast<HINSTANCE>(out->display);
    WNDCLASSW info = {};
    info.lpfnWndProc = childProc;
    info.hInstance = instance;
    info.lpszClassName = kChildClass;
    // fails harmlessly after the first pane
    RegisterClassW(&info);
    out->window = CreateWindowExW(
        WS_EX_NOPARENTNOTIFY, kChildClass, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
        static_cast<int>(rect.x), static_cast<int>(rect.y), static_cast<int>(rect.width),
        static_cast<int>(rect.height), static_cast<HWND>(out->window), nullptr, instance, nullptr);
    return out->window != nullptr;
}

void moveChildWindow(const sf::NativeWindow& child, const Rect& rect) {
    SetWindowPos(static_cast<HWND>(child.window), nullptr, static_cast<int>(rect.x),
                 static_cast<int>(rect.y), static_cast<int>(rect.width),
                 static_cast<int>(rect.height), SWP_NOZORDER | SWP_NOACTIVATE);
}

void destroyChildWindow(const sf::NativeWindow& child) {
    DestroyWindow(static_cast<HWND>(child.window));
}

#elif defined(__linux__)

bool createChildWindow(SDL_Window* parent, const Rect& rect, sf::NativeWindow* out) {
    if (!nativeWindow(parent, out) || out->kind != sf::NativeWindow::Kind::Xlib) return false;
    auto* display = static_cast<Display*>(out->display);
    out->xlibWindow =
        XCreateSimpleWindow(display, out->xlibWindow, static_cast<int>(rect.x),
                            static_cast<int>(rect.y), rect.width, rect.height, 0, 0, 0);
    XMapWindow(display, out->xlibWindow);
    XSync(display, False);
    return true;
}

void moveChildWindow(const sf::NativeWindow& child, const Rect& rect) {
    auto* display = static_cast<Display*>(child.display);
    XMoveResizeWindow(display, child.xlibWindow, static_cast<int>(rect.x), static_cast<int>(rect.y),
                      rect.width, rect.height);
    XSync(display, False);
}

void destroyChildWindow(const sf::NativeWindow& child) {
    XDestroyWindow(static_cast<Display*>(child.display), child.xlibWindow);
}

#else

bool createChildWindow(SDL_Window* /*parent*/, const Rect& /*rect*/, sf::NativeWindow* /*out*/) {
    return false;
}

void moveChildWindow(const sf::NativeWindow& /*child*/, const Rect& /*rect*/) {}

void destroyChildWindow(const sf::NativeWindow& /*child*/) {}

#endif
