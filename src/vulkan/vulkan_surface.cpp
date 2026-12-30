#include <algorithm>

#include "vulkan/vulkan_internal.h"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
// windows.h has to come first
#include <vulkan/vulkan_win32.h>
#elif defined(__APPLE__)
#include <vulkan/vulkan_metal.h>
#elif defined(__linux__)
#include <X11/Xlib.h>
#include <vulkan/vulkan_wayland.h>
#include <vulkan/vulkan_xlib.h>
#undef Always
#undef None
#undef Success
#endif

namespace sameframe {

namespace {

template <typename Fn>
Fn load(VkInstance instance, const char* name) {
    return reinterpret_cast<Fn>(vkGetInstanceProcAddr(instance, name));
}

VkResult createNativeSurface(VkInstance instance, const NativeWindow& window, VkSurfaceKHR* out) {
#if defined(_WIN32)
    if (window.kind == NativeWindow::Kind::Win32) {
        const auto create = load<PFN_vkCreateWin32SurfaceKHR>(instance, "vkCreateWin32SurfaceKHR");
        if (!create) return VK_ERROR_EXTENSION_NOT_PRESENT;
        VkWin32SurfaceCreateInfoKHR info = {};
        info.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
        info.hinstance = static_cast<HINSTANCE>(window.display);
        info.hwnd = static_cast<HWND>(window.window);
        return create(instance, &info, nullptr, out);
    }
#elif defined(__APPLE__)
    if (window.kind == NativeWindow::Kind::MetalLayer) {
        const auto create = load<PFN_vkCreateMetalSurfaceEXT>(instance, "vkCreateMetalSurfaceEXT");
        if (!create) return VK_ERROR_EXTENSION_NOT_PRESENT;
        VkMetalSurfaceCreateInfoEXT info = {};
        info.sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT;
        info.pLayer = static_cast<const CAMetalLayer*>(window.window);
        return create(instance, &info, nullptr, out);
    }
#elif defined(__linux__)
    if (window.kind == NativeWindow::Kind::Wayland) {
        const auto create =
            load<PFN_vkCreateWaylandSurfaceKHR>(instance, "vkCreateWaylandSurfaceKHR");
        if (!create) return VK_ERROR_EXTENSION_NOT_PRESENT;
        VkWaylandSurfaceCreateInfoKHR info = {};
        info.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
        info.display = static_cast<wl_display*>(window.display);
        info.surface = static_cast<wl_surface*>(window.window);
        return create(instance, &info, nullptr, out);
    }
    if (window.kind == NativeWindow::Kind::Xlib) {
        const auto create = load<PFN_vkCreateXlibSurfaceKHR>(instance, "vkCreateXlibSurfaceKHR");
        if (!create) return VK_ERROR_EXTENSION_NOT_PRESENT;
        VkXlibSurfaceCreateInfoKHR info = {};
        info.sType = VK_STRUCTURE_TYPE_XLIB_SURFACE_CREATE_INFO_KHR;
        info.dpy = static_cast<Display*>(window.display);
        info.window = static_cast<Window>(window.xlibWindow);
        return create(instance, &info, nullptr, out);
    }
#endif
    return VK_ERROR_EXTENSION_NOT_PRESENT;
}

}

Result VulkanDevice::createSurface(const SurfaceDesc& desc, SurfaceHandle* out) {
    *out = {};
    if (!hasSwapchain_) return Result::Unsupported;
    VulkanSurface surface;
    surface.width = desc.width;
    surface.height = desc.height;
    surface.vsync = desc.vsync;
    Result result =
        check(createNativeSurface(instance_, desc.window, &surface.surface), "surface creation");
    if (result != Result::Ok) return result;

    VkBool32 supported = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(physical_, queueFamily, surface.surface, &supported);
    if (!supported) {
        log(LogLevel::Error, "%s can't show images in this window", caps_.adapterName);
        result = Result::Unsupported;
    }
    VkSemaphoreCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    for (VkSemaphore& semaphore : surface.acquireSemaphores) {
        if (result != Result::Ok) break;
        result =
            check(vk.vkCreateSemaphore(device, &info, nullptr, &semaphore), "vkCreateSemaphore");
    }
    if (result == Result::Ok) result = createSwapchain(surface);
    if (result == Result::Ok || result == Result::NotReady) {
        *out = surfaces.add(surface);
        if (*out) return Result::Ok;
        result = Result::OutOfMemory;
    }
    destroySurface(surface);
    return result;
}

Result VulkanDevice::createSwapchain(VulkanSurface& surface) {
    VkSurfaceCapabilitiesKHR limits = {};
    Result result =
        check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_, surface.surface, &limits),
              "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    if (result != Result::Ok) return result;
    VkExtent2D extent = limits.currentExtent;
    if (extent.width == UINT32_MAX) {
        extent.width =
            std::clamp(surface.width, limits.minImageExtent.width, limits.maxImageExtent.width);
        extent.height =
            std::clamp(surface.height, limits.minImageExtent.height, limits.maxImageExtent.height);
    }
    // a minimised window has no size
    if (extent.width == 0 || extent.height == 0) {
        surface.outdated = true;
        return Result::NotReady;
    }

    uint32_t count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface.surface, &count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface.surface, &count, formats.data());
    surface.format = Format::Unknown;
    VkColorSpaceKHR colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    for (const Format wanted : {Format::RGBA8Unorm, Format::BGRA8Unorm}) {
        for (const VkSurfaceFormatKHR& item : formats) {
            if (item.format != toVulkan(wanted) || item.colorSpace != colorSpace) continue;
            surface.format = wanted;
        }
    }
    if (surface.format == Format::Unknown) {
        log(LogLevel::Error, "the window has no 8-bit format we can use");
        return Result::Unsupported;
    }

    vkGetPhysicalDeviceSurfacePresentModesKHR(physical_, surface.surface, &count, nullptr);
    std::vector<VkPresentModeKHR> modes(count);
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical_, surface.surface, &count, modes.data());
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
    if (!surface.vsync) {
        for (const VkPresentModeKHR wanted :
             {VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR,
              VK_PRESENT_MODE_FIFO_LATEST_READY_KHR}) {
            if (wanted == VK_PRESENT_MODE_FIFO_LATEST_READY_KHR && !hasLatestReady_) continue;
            if (std::find(modes.begin(), modes.end(), wanted) != modes.end()) mode = wanted;
        }
    }

    VkSwapchainCreateInfoKHR info = {};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = surface.surface;
    info.minImageCount = std::max(limits.minImageCount, 3u);
    if (limits.maxImageCount > 0) {
        info.minImageCount = std::min(info.minImageCount, limits.maxImageCount);
    }
    info.imageFormat = toVulkan(surface.format);
    info.imageColorSpace = colorSpace;
    info.imageExtent = extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = limits.currentTransform;
    info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    info.presentMode = mode;
    info.clipped = VK_TRUE;
    result = check(vk.vkCreateSwapchainKHR(device, &info, nullptr, &surface.swapchain),
                   "vkCreateSwapchainKHR");
    if (result != Result::Ok) return result;

    vk.vkGetSwapchainImagesKHR(device, surface.swapchain, &count, nullptr);
    std::vector<VkImage> images(count);
    vk.vkGetSwapchainImagesKHR(device, surface.swapchain, &count, images.data());
    for (VkImage image : images) {
        VulkanTexture texture;
        texture.image = image;
        texture.format = surface.format;
        texture.size = {extent.width, extent.height, 1};
        surface.textures.push_back(textures.add(texture));
        TextureViewDesc viewDesc;
        viewDesc.texture = surface.textures.back();
        TextureViewHandle view;
        result = createTextureView(viewDesc, &view);
        if (result != Result::Ok) return result;
        surface.views.push_back(view);

        VkSemaphoreCreateInfo semaphoreInfo = {};
        semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        VkSemaphore semaphore = VK_NULL_HANDLE;
        result = check(vk.vkCreateSemaphore(device, &semaphoreInfo, nullptr, &semaphore),
                       "vkCreateSemaphore");
        if (result != Result::Ok) return result;
        surface.presentSemaphores.push_back(semaphore);
    }
    surface.width = extent.width;
    surface.height = extent.height;
    surface.outdated = false;
    return Result::Ok;
}

void VulkanDevice::destroySwapchain(VulkanSurface& surface) {
    vk.vkDeviceWaitIdle(device);
    for (const TextureViewHandle view : surface.views) {
        VulkanTextureView item;
        if (views.remove(view, &item)) vk.vkDestroyImageView(device, item.view, nullptr);
    }
    for (const TextureHandle texture : surface.textures) {
        VulkanTexture item;
        textures.remove(texture, &item);
    }
    for (VkSemaphore semaphore : surface.presentSemaphores) {
        vk.vkDestroySemaphore(device, semaphore, nullptr);
    }
    if (surface.swapchain) vk.vkDestroySwapchainKHR(device, surface.swapchain, nullptr);
    surface.swapchain = VK_NULL_HANDLE;
    surface.views.clear();
    surface.textures.clear();
    surface.presentSemaphores.clear();
}

void VulkanDevice::destroySurface(VulkanSurface& surface) {
    destroySwapchain(surface);
    for (VkSemaphore semaphore : surface.acquireSemaphores) {
        vk.vkDestroySemaphore(device, semaphore, nullptr);
    }
    if (surface.surface) vkDestroySurfaceKHR(instance_, surface.surface, nullptr);
}

Result VulkanDevice::resizeSurface(SurfaceHandle handle, uint32_t width, uint32_t height) {
    VulkanSurface* surface = surfaces.get(handle);
    if (!surface || surface->acquired) {
        log(LogLevel::Error, "resizeSurface() needs a live surface with no image acquired");
        return Result::InvalidArgument;
    }
    destroySwapchain(*surface);
    surface->width = width;
    surface->height = height;
    return createSwapchain(*surface);
}

Format VulkanDevice::surfaceFormat(SurfaceHandle handle) const {
    const VulkanSurface* surface = surfaces.get(handle);
    return surface ? surface->format : Format::Unknown;
}

void VulkanDevice::destroy(SurfaceHandle handle) {
    VulkanSurface surface;
    if (surfaces.remove(handle, &surface)) destroySurface(surface);
}

Result VulkanDevice::acquire(SurfaceHandle handle, SurfaceImage* out) {
    *out = {};
    VulkanSurface* surface = surfaces.get(handle);
    if (!surface || surface->acquired || !inFrame_) {
        log(LogLevel::Error, "acquire() needs a live surface, once per frame");
        return Result::InvalidArgument;
    }
    if (surface->outdated) return Result::SurfaceOutdated;
    const VkResult result = vk.vkAcquireNextImageKHR(device, surface->swapchain, UINT64_MAX,
                                                     surface->acquireSemaphores[frameSlot_],
                                                     VK_NULL_HANDLE, &surface->imageIndex);
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        surface->outdated = true;
        return Result::SurfaceOutdated;
    }
    if (result != VK_SUBOPTIMAL_KHR && result != VK_SUCCESS) {
        return check(result, "vkAcquireNextImageKHR");
    }
    surface->acquired = true;
    surface->needsWait = true;
    out->texture = surface->textures[surface->imageIndex];
    out->view = surface->views[surface->imageIndex];
    out->format = surface->format;
    out->width = surface->width;
    out->height = surface->height;
    return Result::Ok;
}

Result VulkanDevice::present(SurfaceHandle handle) {
    VulkanSurface* surface = surfaces.get(handle);
    if (!surface || !surface->acquired || surface->needsWait) {
        log(LogLevel::Error, "present() needs an acquired image that a submit has drawn to");
        return Result::InvalidArgument;
    }
    // presenting can't wait on a timeline, so turn it into a plain semaphore first
    VkSemaphore ready = surface->presentSemaphores[surface->imageIndex];
    VkSemaphoreSubmitInfo signals[2] = {};
    for (VkSemaphoreSubmitInfo& signal : signals) {
        signal.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    }
    signals[0].semaphore = ready;
    signals[1].semaphore = timeline_;
    signals[1].value = lastSubmit_ + 1;
    VkSubmitInfo2 submitInfo = {};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    submitInfo.signalSemaphoreInfoCount = 2;
    submitInfo.pSignalSemaphoreInfos = signals;
    const Result submitted = queueSubmit(submitInfo);
    if (submitted != Result::Ok) return submitted;

    VkPresentInfoKHR info = {};
    info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &ready;
    info.swapchainCount = 1;
    info.pSwapchains = &surface->swapchain;
    info.pImageIndices = &surface->imageIndex;
    const VkResult result = vk.vkQueuePresentKHR(queue_, &info);
    surface->acquired = false;
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) {
        surface->outdated = true;
        return Result::Ok;
    }
    return check(result, "vkQueuePresentKHR");
}

}
