#include "window.h"

namespace sf = sameframe;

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
