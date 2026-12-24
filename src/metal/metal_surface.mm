#include "metal/metal_internal.h"

namespace sameframe {

namespace {

constexpr Format kSurfaceFormat = Format::BGRA8Unorm;

}

Result MetalDevice::createSurface(const SurfaceDesc& desc, SurfaceHandle* out) {
    *out = {};
    if (desc.window.kind != NativeWindow::Kind::MetalLayer || !desc.window.window) {
        log(LogLevel::Error, "Metal needs a CAMetalLayer to draw to");
        return Result::Unsupported;
    }
    MetalSurface surface;
    surface.layer = (__bridge CAMetalLayer*)desc.window.window;
    surface.layer.device = device;
    surface.layer.pixelFormat = toMetal(kSurfaceFormat);
    surface.layer.displaySyncEnabled = desc.vsync;
    [queue_ addResidencySet:surface.layer.residencySet];
    *out = surfaces.add(surface);
    if (!*out) return Result::OutOfMemory;
    return resizeSurface(*out, desc.width, desc.height);
}

Result MetalDevice::resizeSurface(SurfaceHandle handle, uint32_t width, uint32_t height) {
    MetalSurface* surface = surfaces.get(handle);
    if (!surface || surface->drawable) {
        log(LogLevel::Error, "resizeSurface() needs a live surface with no image acquired");
        return Result::InvalidArgument;
    }
    surface->width = width;
    surface->height = height;
    // a minimised window has no size
    if (width > 0 && height > 0) surface->layer.drawableSize = CGSizeMake(width, height);
    return Result::Ok;
}

Format MetalDevice::surfaceFormat(SurfaceHandle handle) const {
    return surfaces.get(handle) ? kSurfaceFormat : Format::Unknown;
}

void MetalDevice::releaseDrawable(MetalSurface& surface) {
    if (!surface.drawable) return;
    destroy(surface.view);
    MetalTexture texture;
    textures.remove(surface.texture, &texture);
    const std::lock_guard<std::mutex> lock(garbageMutex_);
    frames_[frameSlot_].garbage.objects.push_back(surface.drawable);
    surface.drawable = nil;
}

void MetalDevice::destroy(SurfaceHandle handle) {
    MetalSurface surface;
    if (!surfaces.remove(handle, &surface)) return;
    waitFor(lastSubmit_);
    releaseDrawable(surface);
    [queue_ removeResidencySet:surface.layer.residencySet];
}

Result MetalDevice::acquire(SurfaceHandle handle, SurfaceImage* out) {
    *out = {};
    MetalSurface* surface = surfaces.get(handle);
    if (!surface || surface->drawable || !inFrame_) {
        log(LogLevel::Error, "acquire() needs a live surface, once per frame");
        return Result::InvalidArgument;
    }
    if (surface->width == 0 || surface->height == 0) return Result::SurfaceOutdated;
    @autoreleasepool {
        surface->drawable = [surface->layer nextDrawable];
    }
    // it gives up after a second, such as when the window is hidden
    if (!surface->drawable) return Result::SurfaceOutdated;
    MetalTexture texture;
    texture.texture = surface->drawable.texture;
    texture.format = kSurfaceFormat;
    texture.size = {static_cast<uint32_t>(texture.texture.width),
                    static_cast<uint32_t>(texture.texture.height), 1};
    MetalTextureView view;
    view.view = texture.texture;
    view.width = texture.size.width;
    view.height = texture.size.height;
    surface->texture = textures.add(texture);
    surface->view = views.add(view);
    if (!surface->texture || !surface->view) {
        releaseDrawable(*surface);
        return Result::OutOfMemory;
    }
    surface->needsWait = true;
    out->texture = surface->texture;
    out->view = surface->view;
    out->format = kSurfaceFormat;
    out->width = view.width;
    out->height = view.height;
    return Result::Ok;
}

Result MetalDevice::present(SurfaceHandle handle) {
    MetalSurface* surface = surfaces.get(handle);
    if (!surface || !surface->drawable || surface->needsWait) {
        log(LogLevel::Error, "present() needs an acquired image that a submit has drawn to");
        return Result::InvalidArgument;
    }
    @autoreleasepool {
        [queue_ signalDrawable:surface->drawable];
        [surface->drawable present];
        releaseDrawable(*surface);
    }
    return Result::Ok;
}

}
