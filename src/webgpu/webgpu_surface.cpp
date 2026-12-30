#include <algorithm>

#include "webgpu/webgpu_internal.h"

namespace sameframe {

namespace {

WGPUSurface createNativeSurface(WGPUInstance instance, const NativeWindow& window) {
    WGPUSurfaceDescriptor info = WGPU_SURFACE_DESCRIPTOR_INIT;
#ifdef __EMSCRIPTEN__
    if (window.kind != NativeWindow::Kind::Canvas) return nullptr;
    WGPUEmscriptenSurfaceSourceCanvasHTMLSelector canvas =
        WGPU_EMSCRIPTEN_SURFACE_SOURCE_CANVAS_HTML_SELECTOR_INIT;
    canvas.selector = toWebgpu(window.canvasSelector);
    info.nextInChain = &canvas.chain;
    return wgpuInstanceCreateSurface(instance, &info);
#else
    WGPUSurfaceSourceWindowsHWND win32 = WGPU_SURFACE_SOURCE_WINDOWS_HWND_INIT;
    WGPUSurfaceSourceXlibWindow xlib = WGPU_SURFACE_SOURCE_XLIB_WINDOW_INIT;
    WGPUSurfaceSourceWaylandSurface wayland = WGPU_SURFACE_SOURCE_WAYLAND_SURFACE_INIT;
    WGPUSurfaceSourceMetalLayer metal = WGPU_SURFACE_SOURCE_METAL_LAYER_INIT;
    switch (window.kind) {
        case NativeWindow::Kind::Win32:
            win32.hinstance = window.display;
            win32.hwnd = window.window;
            info.nextInChain = &win32.chain;
            break;
        case NativeWindow::Kind::Xlib:
            xlib.display = window.display;
            xlib.window = window.xlibWindow;
            info.nextInChain = &xlib.chain;
            break;
        case NativeWindow::Kind::Wayland:
            wayland.display = window.display;
            wayland.surface = window.window;
            info.nextInChain = &wayland.chain;
            break;
        case NativeWindow::Kind::MetalLayer:
            metal.layer = window.window;
            info.nextInChain = &metal.chain;
            break;
        case NativeWindow::Kind::Canvas:
            return nullptr;
    }
    return wgpuInstanceCreateSurface(instance, &info);
#endif
}

template <typename T>
bool contains(const T* items, size_t count, T wanted) {
    return std::find(items, items + count, wanted) != items + count;
}

}

Result WebgpuDevice::createSurface(const SurfaceDesc& desc, SurfaceHandle* out) {
    *out = {};
    WebgpuSurface surface;
    surface.width = desc.width;
    surface.height = desc.height;
    surface.surface = createNativeSurface(instance_, desc.window);
    if (!surface.surface) {
        log(LogLevel::Error, "WebGPU can't draw to this kind of window");
        return Result::Unsupported;
    }

    WGPUSurfaceCapabilities limits = WGPU_SURFACE_CAPABILITIES_INIT;
    if (wgpuSurfaceGetCapabilities(surface.surface, adapter_, &limits) == WGPUStatus_Success) {
        // the best one comes first
        for (size_t i = 0; i < limits.formatCount && surface.format == Format::Unknown; ++i) {
            if (limits.formats[i] == WGPUTextureFormat_BGRA8Unorm) {
                surface.format = Format::BGRA8Unorm;
            } else if (limits.formats[i] == WGPUTextureFormat_RGBA8Unorm) {
                surface.format = Format::RGBA8Unorm;
            }
        }
        if (!desc.vsync) {
            for (const WGPUPresentMode wanted :
                 {WGPUPresentMode_Immediate, WGPUPresentMode_Mailbox}) {
                if (contains(limits.presentModes, limits.presentModeCount, wanted)) {
                    surface.presentMode = wanted;
                }
            }
        }
        wgpuSurfaceCapabilitiesFreeMembers(limits);
    }
    Result result = Result::Ok;
    if (surface.format == Format::Unknown) {
        log(LogLevel::Error, "%s can't show 8-bit images in this window", caps_.adapterName);
        result = Result::Unsupported;
    } else {
        configure(surface);
        *out = surfaces.add(surface);
        if (*out) return Result::Ok;
        result = Result::OutOfMemory;
    }
    wgpuSurfaceRelease(surface.surface);
    return result;
}

void WebgpuDevice::configure(WebgpuSurface& surface) {
    // a minimised window has no size
    surface.outdated = surface.width == 0 || surface.height == 0;
    if (surface.outdated) return;
    WGPUSurfaceConfiguration info = WGPU_SURFACE_CONFIGURATION_INIT;
    info.device = device;
    info.format = toWebgpu(surface.format);
    info.usage = WGPUTextureUsage_RenderAttachment;
    info.width = surface.width;
    info.height = surface.height;
    info.presentMode = surface.presentMode;
    wgpuSurfaceConfigure(surface.surface, &info);
}

Result WebgpuDevice::resizeSurface(SurfaceHandle handle, uint32_t width, uint32_t height) {
    WebgpuSurface* surface = surfaces.get(handle);
    if (!surface || surface->texture) {
        log(LogLevel::Error, "resizeSurface() needs a live surface with no image acquired");
        return Result::InvalidArgument;
    }
    surface->width = width;
    surface->height = height;
    configure(*surface);
    return surface->outdated ? Result::NotReady : Result::Ok;
}

Format WebgpuDevice::surfaceFormat(SurfaceHandle handle) const {
    const WebgpuSurface* surface = surfaces.get(handle);
    return surface ? surface->format : Format::Unknown;
}

void WebgpuDevice::releaseImage(WebgpuSurface& surface) {
    destroy(surface.view);
    WebgpuTexture item;
    if (textures.remove(surface.texture, &item)) wgpuTextureRelease(item.texture);
    surface.view = {};
    surface.texture = {};
}

void WebgpuDevice::destroy(SurfaceHandle handle) {
    WebgpuSurface surface;
    if (!surfaces.remove(handle, &surface)) return;
    releaseImage(surface);
    wgpuSurfaceUnconfigure(surface.surface);
    wgpuSurfaceRelease(surface.surface);
}

Result WebgpuDevice::acquire(SurfaceHandle handle, SurfaceImage* out) {
    *out = {};
    WebgpuSurface* surface = surfaces.get(handle);
    if (!surface || surface->texture || !inFrame_) {
        log(LogLevel::Error, "acquire() needs a live surface, once per frame");
        return Result::InvalidArgument;
    }
    if (surface->outdated) return Result::SurfaceOutdated;

    WGPUSurfaceTexture current = WGPU_SURFACE_TEXTURE_INIT;
    wgpuSurfaceGetCurrentTexture(surface->surface, &current);
    switch (current.status) {
        case WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal:
            break;
        case WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal:
            // draw this one, then rebuild
            surface->outdated = true;
            break;
        case WGPUSurfaceGetCurrentTextureStatus_Timeout:
            return Result::NotReady;
        case WGPUSurfaceGetCurrentTextureStatus_Outdated:
        case WGPUSurfaceGetCurrentTextureStatus_Lost:
            surface->outdated = true;
            return Result::SurfaceOutdated;
        default:
            log(LogLevel::Error, "can't get an image from the window");
            return lost_ ? Result::DeviceLost : Result::InvalidArgument;
    }

    WebgpuTexture texture;
    texture.texture = current.texture;
    texture.format = surface->format;
    surface->texture = textures.add(texture);
    if (!surface->texture) {
        wgpuTextureRelease(current.texture);
        return Result::OutOfMemory;
    }
    TextureViewDesc viewDesc;
    viewDesc.texture = surface->texture;
    const Result result = createTextureView(viewDesc, &surface->view);
    if (result != Result::Ok) {
        releaseImage(*surface);
        return result;
    }
    out->texture = surface->texture;
    out->view = surface->view;
    out->format = surface->format;
    out->width = surface->width;
    out->height = surface->height;
    return Result::Ok;
}

Result WebgpuDevice::present(SurfaceHandle handle) {
    WebgpuSurface* surface = surfaces.get(handle);
    if (!surface || !surface->texture) {
        log(LogLevel::Error, "present() needs an acquired image");
        return Result::InvalidArgument;
    }
    // a browser presents by itself
#ifndef __EMSCRIPTEN__
    const bool presented = wgpuSurfacePresent(surface->surface) == WGPUStatus_Success;
#else
    const bool presented = true;
#endif
    releaseImage(*surface);
    if (presented) return Result::Ok;
    return lost_ ? Result::DeviceLost : Result::InvalidArgument;
}

}
