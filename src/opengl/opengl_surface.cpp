#include "opengl/opengl_internal.h"

namespace sameframe {

// windows are opened and closed on the caller's thread, as Windows ties them to it
Result OpenglDevice::createSurface(const SurfaceDesc& desc, SurfaceHandle* out) {
    *out = {};
    OpenglSurface surface;
    surface.vsync = desc.vsync;
    surface.width = desc.width;
    surface.height = desc.height;
    if (!context_->openWindow(desc.window, &surface.window)) {
        log(LogLevel::Error, "OpenGL can't draw to this kind of window");
        return Result::Unsupported;
    }
    Result result = createImage(surface);
    if (result == Result::Ok) {
        *out = surfaces.add(surface);
        if (*out) return Result::Ok;
        result = Result::OutOfMemory;
    }
    destroyImage(surface);
    context_->closeWindow(surface.window);
    return result;
}

// a window's own image can't be a texture and is upside down, so draw to this and copy it
Result OpenglDevice::createImage(OpenglSurface& surface) {
    // a minimised window has no size
    if (surface.width == 0 || surface.height == 0) return Result::Ok;
    TextureDesc desc;
    desc.name = "window";
    desc.format = Format::RGBA8Unorm;
    desc.size = {surface.width, surface.height, 1};
    desc.usage = TextureUsage::RenderTarget;
    Result result = createTexture(desc, &surface.texture);
    if (result != Result::Ok) return result;
    TextureViewDesc view;
    view.texture = surface.texture;
    result = createTextureView(view, &surface.view);
    return result;
}

void OpenglDevice::destroyImage(OpenglSurface& surface) {
    destroy(surface.view);
    destroy(surface.texture);
    surface.view = {};
    surface.texture = {};
}

Result OpenglDevice::resizeSurface(SurfaceHandle handle, uint32_t width, uint32_t height) {
    OpenglSurface* surface = surfaces.get(handle);
    if (!surface) {
        log(LogLevel::Error, "resizeSurface() needs a live surface");
        return Result::InvalidArgument;
    }
    destroyImage(*surface);
    surface->width = width;
    surface->height = height;
    const Result result = createImage(*surface);
    if (result != Result::Ok) return result;
    return surface->texture ? Result::Ok : Result::NotReady;
}

Format OpenglDevice::surfaceFormat(SurfaceHandle handle) const {
    return surfaces.get(handle) ? Format::RGBA8Unorm : Format::Unknown;
}

void OpenglDevice::destroy(SurfaceHandle handle) {
    OpenglSurface surface;
    if (!surfaces.remove(handle, &surface)) return;
    destroyImage(surface);
    context_->closeWindow(surface.window);
}

Result OpenglDevice::acquire(SurfaceHandle handle, SurfaceImage* out) {
    *out = {};
    const OpenglSurface* surface = surfaces.get(handle);
    if (!surface || !inFrame_) {
        log(LogLevel::Error, "acquire() needs a live surface, inside a frame");
        return Result::InvalidArgument;
    }
    if (!surface->texture) return Result::SurfaceOutdated;
    out->texture = surface->texture;
    out->view = surface->view;
    out->format = Format::RGBA8Unorm;
    out->width = surface->width;
    out->height = surface->height;
    return Result::Ok;
}

Result OpenglDevice::present(SurfaceHandle handle) {
    const OpenglSurface* surface = surfaces.get(handle);
    const OpenglTextureView* view = surface ? views.get(surface->view) : nullptr;
    if (!view) {
        log(LogLevel::Error, "present() needs an acquired image");
        return Result::InvalidArgument;
    }
    bool presented = false;
    onThread([&] {
        if (!context_->beginWindow(surface->window, surface->vsync)) return;
        const auto width = static_cast<GLint>(surface->width);
        const auto height = static_cast<GLint>(surface->height);
        // Mesa only copies to a bound window, and a context made without one draws to none
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        glDrawBuffer(GL_BACK);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_FRAMEBUFFER_SRGB);
        glNamedFramebufferTexture(copyFramebuffer_, GL_COLOR_ATTACHMENT0, view->texture, 0);
        glBlitNamedFramebuffer(copyFramebuffer_, 0, 0, 0, width, height, 0, height, width, 0,
                               GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glEnable(GL_FRAMEBUFFER_SRGB);
        glEnable(GL_SCISSOR_TEST);
        presented = context_->endWindow(surface->window);
    });
    if (presented) return Result::Ok;
    log(LogLevel::Error, "can't show an image in the window");
    return Result::DeviceLost;
}

}
