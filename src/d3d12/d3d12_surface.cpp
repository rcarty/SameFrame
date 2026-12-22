#include "d3d12/d3d12_internal.h"

namespace sameframe {

Result D3D12Device::createSurface(const SurfaceDesc& desc, SurfaceHandle* out) {
    *out = {};
    if (desc.window.kind != NativeWindow::Kind::Win32 || !desc.window.window) {
        log(LogLevel::Error, "D3D12 can only draw to a Win32 window");
        return Result::InvalidArgument;
    }
    D3D12Surface surface;
    surface.vsync = desc.vsync;
    surface.format = Format::BGRA8Unorm;

    DXGI_SWAP_CHAIN_DESC1 info = {};
    info.Width = desc.width;
    info.Height = desc.height;
    info.Format = toDxgi(surface.format);
    info.SampleDesc.Count = 1;
    info.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    info.BufferCount = kSwapchainImages;
    info.Scaling = DXGI_SCALING_STRETCH;
    info.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    info.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    info.Flags = hasTearing_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    HWND window = static_cast<HWND>(desc.window.window);
    ComPtr<IDXGISwapChain1> created;
    Result result = check(
        factory_->CreateSwapChainForHwnd(queue_.Get(), window, &info, nullptr, nullptr, &created),
        "CreateSwapChainForHwnd");
    if (result != Result::Ok) return result;
    factory_->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
    result = check(created->QueryInterface(IID_PPV_ARGS(&surface.swapchain)), "IDXGISwapChain3");
    if (result == Result::Ok) result = wrapImages(surface);
    if (result == Result::Ok) {
        *out = surfaces.add(surface);
        if (*out) return Result::Ok;
        result = Result::OutOfMemory;
    }
    destroySurface(surface);
    return result;
}

Result D3D12Device::wrapImages(D3D12Surface& surface) {
    DXGI_SWAP_CHAIN_DESC1 info = {};
    Result result = check(surface.swapchain->GetDesc1(&info), "GetDesc1");
    if (result != Result::Ok) return result;
    surface.width = info.Width;
    surface.height = info.Height;
    for (uint32_t i = 0; i < kSwapchainImages; ++i) {
        D3D12Texture texture;
        result = check(surface.swapchain->GetBuffer(i, IID_PPV_ARGS(&texture.resource)),
                       "swapchain GetBuffer");
        if (result != Result::Ok) return result;
        texture.format = surface.format;
        texture.size = {surface.width, surface.height, 1};
        texture.usage = TextureUsage::RenderTarget;
        surface.textures[i] = textures.add(texture);
        if (!surface.textures[i]) {
            texture.resource->Release();
            return Result::OutOfMemory;
        }
        TextureViewDesc desc;
        desc.texture = surface.textures[i];
        result = createTextureView(desc, &surface.views[i]);
        if (result != Result::Ok) return result;
    }
    surface.outdated = false;
    return Result::Ok;
}

void D3D12Device::releaseImages(D3D12Surface& surface) {
    waitIdle();
    for (uint32_t i = 0; i < kSwapchainImages; ++i) {
        D3D12TextureView view;
        if (views.remove(surface.views[i], &view)) rtvHeap.release(view.rtv, 1);
        D3D12Texture texture;
        if (textures.remove(surface.textures[i], &texture)) texture.resource->Release();
        surface.views[i] = {};
        surface.textures[i] = {};
    }
}

void D3D12Device::destroySurface(D3D12Surface& surface) {
    releaseImages(surface);
    if (surface.swapchain) surface.swapchain->Release();
    surface.swapchain = nullptr;
}

Result D3D12Device::resizeSurface(SurfaceHandle handle, uint32_t width, uint32_t height) {
    D3D12Surface* surface = surfaces.get(handle);
    if (!surface || surface->acquired) {
        log(LogLevel::Error, "resizeSurface() needs a live surface with no image acquired");
        return Result::InvalidArgument;
    }
    // a minimised window has no size
    if (width == 0 || height == 0) {
        surface->outdated = true;
        return Result::NotReady;
    }
    releaseImages(*surface);
    surface->outdated = true;
    const UINT flags = hasTearing_ ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    const Result result =
        check(surface->swapchain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, flags),
              "ResizeBuffers");
    return result == Result::Ok ? wrapImages(*surface) : result;
}

Format D3D12Device::surfaceFormat(SurfaceHandle handle) const {
    const D3D12Surface* surface = surfaces.get(handle);
    return surface ? surface->format : Format::Unknown;
}

void D3D12Device::destroy(SurfaceHandle handle) {
    D3D12Surface surface;
    if (surfaces.remove(handle, &surface)) destroySurface(surface);
}

Result D3D12Device::acquire(SurfaceHandle handle, SurfaceImage* out) {
    *out = {};
    D3D12Surface* surface = surfaces.get(handle);
    if (!surface || surface->acquired || !inFrame_) {
        log(LogLevel::Error, "acquire() needs a live surface, once per frame");
        return Result::InvalidArgument;
    }
    if (surface->outdated) return Result::SurfaceOutdated;
    surface->imageIndex = surface->swapchain->GetCurrentBackBufferIndex();
    surface->acquired = true;
    surface->drawn = false;
    out->texture = surface->textures[surface->imageIndex];
    out->view = surface->views[surface->imageIndex];
    out->format = surface->format;
    out->width = surface->width;
    out->height = surface->height;
    return Result::Ok;
}

Result D3D12Device::present(SurfaceHandle handle) {
    D3D12Surface* surface = surfaces.get(handle);
    if (!surface || !surface->acquired || !surface->drawn) {
        log(LogLevel::Error, "present() needs an acquired image that a submit has drawn to");
        return Result::InvalidArgument;
    }
    const UINT flags = !surface->vsync && hasTearing_ ? DXGI_PRESENT_ALLOW_TEARING : 0;
    const Result result =
        check(surface->swapchain->Present(surface->vsync ? 1 : 0, flags), "Present");
    surface->acquired = false;
    return result == Result::Ok ? signal() : result;
}

}
