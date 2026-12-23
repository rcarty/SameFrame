#include <glad/egl.h>
#include <glad/gl.h>

#include <cstdlib>
#include <mutex>

#include "opengl/opengl_context.h"

namespace sameframe {

namespace {

constexpr EGLint kMaxConfigs = 64;

template <typename Fn>
Fn findFunction(const char* name) {
    return reinterpret_cast<Fn>(eglGetProcAddress(name));
}

EGLDisplay openDisplay() {
    const auto getDisplay =
        findFunction<PFNEGLGETPLATFORMDISPLAYEXTPROC>("eglGetPlatformDisplayEXT");
    const auto queryDevices = findFunction<PFNEGLQUERYDEVICESEXTPROC>("eglQueryDevicesEXT");
    if (!getDisplay) return EGL_NO_DISPLAY;
    const auto tryPlatform = [&](EGLenum platform, void* native) -> EGLDisplay {
        EGLDisplay display = getDisplay(platform, native, nullptr);
        const bool ok = display != EGL_NO_DISPLAY && eglInitialize(display, nullptr, nullptr);
        return ok ? display : EGL_NO_DISPLAY;
    };
    EGLDisplay display = EGL_NO_DISPLAY;
    if (std::getenv("DISPLAY")) display = tryPlatform(EGL_PLATFORM_X11_KHR, nullptr);
    // no desktop, so only images and tests work
    EGLDeviceEXT device = nullptr;
    EGLint count = 0;
    if (display == EGL_NO_DISPLAY && queryDevices && queryDevices(1, &device, &count) &&
        count > 0) {
        display = tryPlatform(EGL_PLATFORM_DEVICE_EXT, device);
    }
    if (display == EGL_NO_DISPLAY) display = tryPlatform(EGL_PLATFORM_SURFACELESS_MESA, nullptr);
    return display;
}

// glad only finds the newer functions once there's a display
EGLDisplay loadEgl() {
    static std::mutex mutex;
    static bool loaded = false;
    const std::lock_guard<std::mutex> lock(mutex);
    if (!loaded && gladLoaderLoadEGL(EGL_NO_DISPLAY) == 0) return EGL_NO_DISPLAY;
    EGLDisplay display = openDisplay();
    if (!loaded && display != EGL_NO_DISPLAY) loaded = gladLoaderLoadEGL(display) != 0;
    return loaded ? display : EGL_NO_DISPLAY;
}

}

struct OpenglContext::Impl {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLContext context = EGL_NO_CONTEXT;

    bool makeCurrent(EGLSurface surface) const {
        return eglMakeCurrent(display, surface, surface, context) == EGL_TRUE;
    }
};

OpenglContext::OpenglContext() : impl_(new Impl()) {}

// other contexts may share the display, so it stays open
OpenglContext::~OpenglContext() {
    if (impl_->context != EGL_NO_CONTEXT) {
        eglMakeCurrent(impl_->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroyContext(impl_->display, impl_->context);
        eglReleaseThread();
    }
    delete impl_;
}

bool OpenglContext::create(bool debug, std::string* error) {
    *error = "there's no OpenGL driver with EGL";
    impl_->display = loadEgl();
    if (impl_->display == EGL_NO_DISPLAY || !eglBindAPI(EGL_OPENGL_API)) return false;
    // 4.5 is enough if it has the right extensions
    for (const EGLint minor : {6, 5}) {
        const EGLint attributes[] = {EGL_CONTEXT_MAJOR_VERSION,
                                     4,
                                     EGL_CONTEXT_MINOR_VERSION,
                                     minor,
                                     EGL_CONTEXT_OPENGL_PROFILE_MASK,
                                     EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
                                     EGL_CONTEXT_OPENGL_DEBUG,
                                     debug ? EGL_TRUE : EGL_FALSE,
                                     EGL_NONE};
        impl_->context =
            eglCreateContext(impl_->display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attributes);
        if (impl_->context != EGL_NO_CONTEXT) break;
    }
    *error = "the driver has no OpenGL 4.6";
    if (impl_->context == EGL_NO_CONTEXT || !impl_->makeCurrent(EGL_NO_SURFACE)) return false;
    static std::once_flag once;
    std::call_once(once, [] { gladLoadGL(eglGetProcAddress); });
    return true;
}

bool OpenglContext::openWindow(const NativeWindow& native, OpenglWindow* out) {
    if (native.kind != NativeWindow::Kind::Xlib) return false;
    const EGLint wanted[] = {EGL_SURFACE_TYPE,
                             EGL_WINDOW_BIT,
                             EGL_RENDERABLE_TYPE,
                             EGL_OPENGL_BIT,
                             EGL_RED_SIZE,
                             8,
                             EGL_GREEN_SIZE,
                             8,
                             EGL_BLUE_SIZE,
                             8,
                             EGL_NONE};
    EGLConfig configs[kMaxConfigs];
    EGLint count = 0;
    if (!eglChooseConfig(impl_->display, wanted, configs, kMaxConfigs, &count)) return false;
    // only a config with the window's own pixel format works
    for (EGLint i = 0; i < count && !out->surface; ++i) {
        EGLint red = 0;
        EGLint alpha = 0;
        eglGetConfigAttrib(impl_->display, configs[i], EGL_RED_SIZE, &red);
        eglGetConfigAttrib(impl_->display, configs[i], EGL_ALPHA_SIZE, &alpha);
        if (red != 8 || alpha != 0) continue;
        out->surface =
            eglCreateWindowSurface(impl_->display, configs[i],
                                   static_cast<EGLNativeWindowType>(native.xlibWindow), nullptr);
    }
    return out->surface != nullptr;
}

void OpenglContext::closeWindow(const OpenglWindow& window) {
    eglDestroySurface(impl_->display, window.surface);
}

bool OpenglContext::beginWindow(const OpenglWindow& window, bool vsync) {
    if (!impl_->makeCurrent(window.surface)) return false;
    eglSwapInterval(impl_->display, vsync ? 1 : 0);
    return true;
}

bool OpenglContext::endWindow(const OpenglWindow& window) {
    const bool swapped = eglSwapBuffers(impl_->display, window.surface) == EGL_TRUE;
    return impl_->makeCurrent(EGL_NO_SURFACE) && swapped;
}

}
