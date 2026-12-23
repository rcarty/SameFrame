#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
// after windows.h
#include <glad/gl.h>
#include <glad/wgl.h>

#include <mutex>

#include "opengl/opengl_context.h"

namespace sameframe {

namespace {

constexpr const wchar_t* kWindowClass = L"SameFrameOpenGL";

HWND createHiddenWindow() {
    WNDCLASSW info = {};
    info.lpfnWndProc = DefWindowProcW;
    info.hInstance = GetModuleHandleW(nullptr);
    info.lpszClassName = kWindowClass;
    // fails harmlessly after the first device
    RegisterClassW(&info);
    return CreateWindowExW(0, kWindowClass, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr,
                           info.hInstance, nullptr);
}

// every window has to use the same one as the context
bool setFormat(HDC dc) {
    PIXELFORMATDESCRIPTOR format = {};
    format.nSize = sizeof(format);
    format.nVersion = 1;
    format.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    format.iPixelType = PFD_TYPE_RGBA;
    format.cColorBits = 24;
    const int index = ChoosePixelFormat(dc, &format);
    return index != 0 && SetPixelFormat(dc, index, &format);
}

GLADapiproc findFunction(const char* name) {
    // wglGetProcAddress() leaves out what Windows itself has
    const PROC found = wglGetProcAddress(name);
    if (found) return reinterpret_cast<GLADapiproc>(found);
    return reinterpret_cast<GLADapiproc>(GetProcAddress(GetModuleHandleW(L"opengl32.dll"), name));
}

}

struct OpenglContext::Impl {
    HWND window = nullptr;
    HDC dc = nullptr;
    HGLRC context = nullptr;
};

OpenglContext::OpenglContext() : impl_(new Impl()) {}

OpenglContext::~OpenglContext() {
    wglMakeCurrent(nullptr, nullptr);
    if (impl_->context) wglDeleteContext(impl_->context);
    if (impl_->dc) ReleaseDC(impl_->window, impl_->dc);
    if (impl_->window) DestroyWindow(impl_->window);
    delete impl_;
}

bool OpenglContext::create(bool debug, std::string* error) {
    *error = "Windows can't start OpenGL";
    impl_->window = createHiddenWindow();
    if (!impl_->window) return false;
    impl_->dc = GetDC(impl_->window);
    if (!setFormat(impl_->dc)) return false;
    // only a context can say how to make a newer one
    HGLRC old = wglCreateContext(impl_->dc);
    if (!old) return false;
    wglMakeCurrent(impl_->dc, old);
    static std::once_flag once;
    std::call_once(once, [this] { gladLoadWGL(impl_->dc, findFunction); });
    if (wglCreateContextAttribsARB) {
        // 4.5 is enough if it has the right extensions
        for (const int minor : {6, 5}) {
            const int attributes[] = {WGL_CONTEXT_MAJOR_VERSION_ARB,
                                      4,
                                      WGL_CONTEXT_MINOR_VERSION_ARB,
                                      minor,
                                      WGL_CONTEXT_PROFILE_MASK_ARB,
                                      WGL_CONTEXT_CORE_PROFILE_BIT_ARB,
                                      WGL_CONTEXT_FLAGS_ARB,
                                      debug ? WGL_CONTEXT_DEBUG_BIT_ARB : 0,
                                      0};
            impl_->context = wglCreateContextAttribsARB(impl_->dc, nullptr, attributes);
            if (impl_->context) break;
        }
    }
    wglMakeCurrent(nullptr, nullptr);
    wglDeleteContext(old);
    *error = "the driver has no OpenGL 4.6";
    if (!impl_->context || !wglMakeCurrent(impl_->dc, impl_->context)) return false;
    static std::once_flag loaded;
    std::call_once(loaded, [] { gladLoadGL(findFunction); });
    return true;
}

bool OpenglContext::openWindow(const NativeWindow& native, OpenglWindow* out) {
    if (native.kind != NativeWindow::Kind::Win32) return false;
    HWND window = static_cast<HWND>(native.window);
    HDC dc = GetDC(window);
    out->window = window;
    out->surface = dc;
    if (dc && setFormat(dc)) return true;
    if (dc) ReleaseDC(window, dc);
    return false;
}

void OpenglContext::closeWindow(const OpenglWindow& window) {
    ReleaseDC(static_cast<HWND>(window.window), static_cast<HDC>(window.surface));
}

bool OpenglContext::beginWindow(const OpenglWindow& window, bool vsync) {
    if (!wglMakeCurrent(static_cast<HDC>(window.surface), impl_->context)) return false;
    if (wglSwapIntervalEXT) wglSwapIntervalEXT(vsync ? 1 : 0);
    return true;
}

bool OpenglContext::endWindow(const OpenglWindow& window) {
    const bool swapped = SwapBuffers(static_cast<HDC>(window.surface)) != FALSE;
    return wglMakeCurrent(impl_->dc, impl_->context) && swapped;
}

}
