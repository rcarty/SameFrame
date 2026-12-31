#if defined(__APPLE__)
#include <dlfcn.h>

#include <cstdlib>
#endif

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <new>
#include <string>

#include "format.h"
#include "vulkan/vulkan_backend.h"
#include "vulkan/vulkan_internal.h"

namespace sameframe {

namespace {

constexpr uint32_t kApiVersion = VK_API_VERSION_1_3;
constexpr const char* kValidationLayer = "VK_LAYER_KHRONOS_validation";

bool hasExtension(const std::vector<VkExtensionProperties>& available, const char* name) {
    return std::any_of(available.begin(), available.end(), [&](const VkExtensionProperties& item) {
        return std::strcmp(item.extensionName, name) == 0;
    });
}

int adapterScore(VkPhysicalDeviceType type) {
    switch (type) {
        case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
            return 4;
        case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
            return 3;
        case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
            return 2;
        default:
            return 1;
    }
}

#if defined(__APPLE__)
bool loadVulkanFrom(const char* file, const char* driver) {
    void* loader = dlopen(file, RTLD_NOW | RTLD_LOCAL);
    void* entry = loader ? dlsym(loader, "vkGetInstanceProcAddr") : nullptr;
    Dl_info info = {};
    if (!entry || !dladdr(entry, &info)) return false;
    // the loader doesn't look near itself for drivers
    std::string path = info.dli_fname;
    path.erase(path.rfind('/') + 1);
    setenv("VK_DRIVER_FILES", (path + driver).c_str(), 0);
    volkInitializeCustom(reinterpret_cast<PFN_vkGetInstanceProcAddr>(entry));
    return true;
}
#endif

bool loadVulkan() {
#if defined(__APPLE__)
    // macOS has no Vulkan of its own, so a download brings one
    if (loadVulkanFrom("@executable_path/lib/libvulkan.dylib", "libkosmickrisp_icd.json")) {
        return true;
    }
#endif
    if (volkInitialize() == VK_SUCCESS) return true;
#if defined(SAMEFRAME_VULKAN_SDK)
    setenv("VK_ADD_LAYER_PATH", SAMEFRAME_VULKAN_SDK "/share/vulkan/explicit_layer.d", 0);
    return loadVulkanFrom(SAMEFRAME_VULKAN_SDK "/lib/libvulkan.dylib",
                          "../share/vulkan/icd.d/libkosmickrisp_icd.json");
#else
    return false;
#endif
}

struct FeatureChain {
    VkPhysicalDeviceFeatures2 core = {};
    VkPhysicalDeviceVulkan11Features v11 = {};
    VkPhysicalDeviceVulkan12Features v12 = {};
    VkPhysicalDeviceVulkan13Features v13 = {};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR accel = {};
    VkPhysicalDeviceRayQueryFeaturesKHR rayQuery = {};
    VkPhysicalDeviceMeshShaderFeaturesEXT mesh = {};

    void link(bool rays, bool meshes) {
        core.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        v11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
        v12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        v13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        core.pNext = &v11;
        v11.pNext = &v12;
        v12.pNext = &v13;
        if (meshes) {
            mesh.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
            mesh.pNext = core.pNext;
            core.pNext = &mesh;
        }
        if (!rays) return;
        accel.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
        rayQuery.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
        v13.pNext = &accel;
        accel.pNext = &rayQuery;
    }
};

constexpr const char* kRayExtensions[] = {VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
                                          VK_KHR_RAY_QUERY_EXTENSION_NAME,
                                          VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME};

bool hasRequiredFeatures(VkPhysicalDevice physical) {
    FeatureChain have;
    have.link(false, false);
    vkGetPhysicalDeviceFeatures2(physical, &have.core);
    return have.v11.shaderDrawParameters && have.v12.timelineSemaphore && have.v12.hostQueryReset &&
           have.v13.dynamicRendering && have.v13.synchronization2 &&
           have.core.features.multiDrawIndirect && have.core.features.drawIndirectFirstInstance &&
           have.core.features.samplerAnisotropy;
}

bool hasBindless(const FeatureChain& have, const VkPhysicalDeviceLimits& limits,
                 const VkPhysicalDeviceVulkan12Properties& v12) {
    const VkPhysicalDeviceVulkan12Features& f = have.v12;
    const uint32_t most = *std::max_element(std::begin(kBindlessCounts), std::end(kBindlessCounts));
    uint32_t total = 0;
    for (const uint32_t count : kBindlessCounts) total += count;
    return f.runtimeDescriptorArray && f.descriptorBindingPartiallyBound &&
           f.descriptorBindingUpdateUnusedWhilePending &&
           f.descriptorBindingSampledImageUpdateAfterBind &&
           f.descriptorBindingStorageImageUpdateAfterBind &&
           f.descriptorBindingStorageBufferUpdateAfterBind &&
           f.shaderSampledImageArrayNonUniformIndexing &&
           f.shaderStorageImageArrayNonUniformIndexing &&
           f.shaderStorageBufferArrayNonUniformIndexing &&
           limits.maxBoundDescriptorSets > kMaxBindGroups &&
           v12.maxPerStageUpdateAfterBindResources >= total &&
           v12.maxPerStageDescriptorUpdateAfterBindSamplers >= most &&
           v12.maxPerStageDescriptorUpdateAfterBindSampledImages >= most &&
           v12.maxPerStageDescriptorUpdateAfterBindStorageImages >= most &&
           v12.maxPerStageDescriptorUpdateAfterBindStorageBuffers >= most;
}

// one queue family that does graphics and compute
bool findQueueFamily(VkPhysicalDevice physical, uint32_t* family) {
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, families.data());
    constexpr VkQueueFlags kNeeded = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
    for (uint32_t i = 0; i < count; ++i) {
        if ((families[i].queueFlags & kNeeded) == kNeeded) {
            *family = i;
            return true;
        }
    }
    return false;
}

std::vector<VkExtensionProperties> deviceExtensions(VkPhysicalDevice physical) {
    uint32_t count = 0;
    vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> extensions(count);
    vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, extensions.data());
    return extensions;
}

bool hasRayQuery(VkPhysicalDevice physical) {
    const std::vector<VkExtensionProperties> available = deviceExtensions(physical);
    for (const char* name : kRayExtensions) {
        if (!hasExtension(available, name)) return false;
    }
    FeatureChain have;
    have.link(true, false);
    vkGetPhysicalDeviceFeatures2(physical, &have.core);
    return have.v12.bufferDeviceAddress && have.accel.accelerationStructure &&
           have.rayQuery.rayQuery;
}

bool hasMeshShader(VkPhysicalDevice physical) {
    if (!hasExtension(deviceExtensions(physical), VK_EXT_MESH_SHADER_EXTENSION_NAME)) {
        return false;
    }
    FeatureChain have;
    have.link(false, true);
    vkGetPhysicalDeviceFeatures2(physical, &have.core);
    return have.mesh.taskShader && have.mesh.meshShader;
}

}

VulkanDevice::VulkanDevice()
    : buffers(16384),
      textures(16384),
      views(16384),
      samplers(1024),
      layouts(4096),
      groups(16384),
      pipelines(4096),
      timestampHeaps(256),
      surfaces(16),
      accelStructs(16384) {}

void VulkanDevice::log(LogLevel level, const char* format, ...) {
    if (!log_) return;
    va_list args;
    va_start(args, format);
    const std::string message = formatMessage(format, args);
    va_end(args);
    log_(level, message.c_str(), logUser_);
}

Result VulkanDevice::check(VkResult result, const char* what) {
    if (result != VK_SUCCESS) {
        log(LogLevel::Error, "%s failed with VkResult %d", what, static_cast<int>(result));
    }
    return toResult(result);
}

void VulkanDevice::setName(VkObjectType type, uint64_t object, const char* name) {
    if (!hasDebugUtils || !name || !*name) return;
    VkDebugUtilsObjectNameInfoEXT info = {};
    info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT;
    info.objectType = type;
    info.objectHandle = object;
    info.pObjectName = name;
    vkSetDebugUtilsObjectNameEXT(device, &info);
}

VKAPI_ATTR VkBool32 VKAPI_CALL VulkanDevice::onDebugMessage(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity, VkDebugUtilsMessageTypeFlagsEXT /*types*/,
    const VkDebugUtilsMessengerCallbackDataEXT* data, void* user) {
    const auto* self = static_cast<const VulkanDevice*>(user);
    const LogLevel level = severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT
                               ? LogLevel::Error
                               : LogLevel::Warning;
    if (self->log_) self->log_(level, data->pMessage, self->logUser_);
    return VK_FALSE;
}

Result VulkanDevice::init(const DeviceDesc& desc) {
    log_ = desc.log;
    logUser_ = desc.logUser;
    if (!loadVulkan()) {
        log(LogLevel::Error, "no Vulkan driver found");
        return Result::Unsupported;
    }
    Result result = createInstance(desc);
    if (result == Result::Ok) result = pickAdapter(desc);
    if (result == Result::Ok) result = createLogicalDevice(desc);
    if (result == Result::Ok) result = createBindlessSet();
    if (result != Result::Ok) return result;

    VkSemaphoreTypeCreateInfo typeInfo = {};
    typeInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
    typeInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo semaphoreInfo = {};
    semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    semaphoreInfo.pNext = &typeInfo;
    result = check(vk.vkCreateSemaphore(device, &semaphoreInfo, nullptr, &timeline_),
                   "vkCreateSemaphore");
    if (result != Result::Ok) return result;

    constexpr uint64_t kPage = 65536;
    transientPerFrame_ = (desc.transientBytesPerFrame + kPage - 1) / kPage * kPage;
    BufferDesc transient;
    transient.name = "transient";
    transient.size = transientPerFrame_ * kFramesInFlight;
    transient.usage = BufferUsage::CopySrc | BufferUsage::Uniform | BufferUsage::Vertex |
                      BufferUsage::Index | BufferUsage::Storage | BufferUsage::Indirect |
                      BufferUsage::AccelInput;
    result = allocateBuffer(transient, true, &transientBuffer_);
    if (result != Result::Ok) return result;
    transientMapped_ = static_cast<char*>(buffers.get(transientBuffer_)->mapped);
    return Result::Ok;
}

Result VulkanDevice::createInstance(const DeviceDesc& desc) {
    if (volkGetInstanceVersion() < kApiVersion) {
        log(LogLevel::Error, "Vulkan 1.3 is needed");
        return Result::Unsupported;
    }

    uint32_t count = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> available(count);
    vkEnumerateInstanceExtensionProperties(nullptr, &count, available.data());
    vkEnumerateInstanceLayerProperties(&count, nullptr);
    std::vector<VkLayerProperties> layerList(count);
    vkEnumerateInstanceLayerProperties(&count, layerList.data());

    static constexpr const char* kSurfaceExtensions[] = {
        "VK_KHR_surface", "VK_KHR_win32_surface", "VK_KHR_xlib_surface", "VK_KHR_wayland_surface",
        "VK_EXT_metal_surface"};
    std::vector<const char*> extensions;
    for (const char* name : kSurfaceExtensions) {
        if (hasExtension(available, name)) extensions.push_back(name);
    }
    hasDebugUtils = hasExtension(available, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
    if (hasDebugUtils) extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);

    std::vector<const char*> enabledLayers;
    if (desc.nativeValidation) {
        const auto layer = std::find_if(layerList.begin(), layerList.end(), [](const auto& item) {
            return std::strcmp(item.layerName, kValidationLayer) == 0;
        });
        if (layer != layerList.end()) {
            enabledLayers.push_back(kValidationLayer);
            layerKnowsMaintenance8_ = layer->specVersion >= VK_MAKE_API_VERSION(0, 1, 4, 305);
            layerKnowsLatestReady_ = layer->specVersion >= VK_MAKE_API_VERSION(0, 1, 4, 321);
        } else {
            log(LogLevel::Warning, "Vulkan validation layer not found, install the Vulkan SDK");
        }
    }

    VkApplicationInfo app = {};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "sameframe";
    app.apiVersion = kApiVersion;
    VkInstanceCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    info.pApplicationInfo = &app;
    info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    info.enabledLayerCount = static_cast<uint32_t>(enabledLayers.size());
    info.ppEnabledLayerNames = enabledLayers.data();

    VkDebugUtilsMessengerCreateInfoEXT messenger = {};
    messenger.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
    messenger.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    messenger.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                            VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
    messenger.pfnUserCallback = onDebugMessage;
    messenger.pUserData = this;
    const bool listen = hasDebugUtils && !enabledLayers.empty();
    if (listen) info.pNext = &messenger;

    const Result result = check(vkCreateInstance(&info, nullptr, &instance_), "vkCreateInstance");
    if (result != Result::Ok) return result;
    volkLoadInstanceOnly(instance_);
    if (!listen) return Result::Ok;
    return check(vkCreateDebugUtilsMessengerEXT(instance_, &messenger, nullptr, &messenger_),
                 "vkCreateDebugUtilsMessengerEXT");
}

Result VulkanDevice::pickAdapter(const DeviceDesc& desc) {
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(instance_, &count, nullptr);
    std::vector<VkPhysicalDevice> adapters(count);
    vkEnumeratePhysicalDevices(instance_, &count, adapters.data());

    const char* wanted = desc.adapterName ? desc.adapterName : "";
    int bestScore = 0;
    for (VkPhysicalDevice adapter : adapters) {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(adapter, &properties);
        uint32_t family = 0;
        if (!std::strstr(properties.deviceName, wanted)) continue;
        if (properties.apiVersion < kApiVersion || !hasRequiredFeatures(adapter)) continue;
        if (!findQueueFamily(adapter, &family)) continue;
        const int score = adapterScore(properties.deviceType);
        if (score <= bestScore) continue;
        bestScore = score;
        physical_ = adapter;
        queueFamily = family;
    }
    if (physical_) return Result::Ok;
    log(LogLevel::Error, "no GPU matches \"%s\" and supports what we need from Vulkan 1.3", wanted);
    return Result::Unsupported;
}

Result VulkanDevice::createLogicalDevice(const DeviceDesc& desc) {
    fillCaps();
    const uint32_t missing =
        static_cast<uint32_t>(desc.required) & ~static_cast<uint32_t>(caps_.features);
    if (missing != 0) {
        log(LogLevel::Error, "%s lacks required features 0x%x", caps_.adapterName, missing);
        return Result::Unsupported;
    }

    const bool rays = hasAny(caps_.features, Feature::RayQuery);
    const bool meshes = hasAny(caps_.features, Feature::MeshShader);
    FeatureChain have;
    have.link(false, false);
    vkGetPhysicalDeviceFeatures2(physical_, &have.core);
    FeatureChain use;
    use.link(rays, meshes);
    use.core.features.multiDrawIndirect = VK_TRUE;
    use.core.features.drawIndirectFirstInstance = VK_TRUE;
    use.core.features.samplerAnisotropy = VK_TRUE;
    use.core.features.fragmentStoresAndAtomics = have.core.features.fragmentStoresAndAtomics;
    use.core.features.shaderInt64 = have.core.features.shaderInt64;
    // Slang asks for this when a fragment shader reads the ID from a mesh shader
    if (meshes) use.core.features.geometryShader = have.core.features.geometryShader;
    use.v11.shaderDrawParameters = VK_TRUE;
    use.v12.timelineSemaphore = VK_TRUE;
    use.v12.hostQueryReset = VK_TRUE;
    use.v12.drawIndirectCount = have.v12.drawIndirectCount;
    use.v12.shaderBufferInt64Atomics = have.v12.shaderBufferInt64Atomics;
    if (hasAny(caps_.features, Feature::Bindless)) {
        use.v12.runtimeDescriptorArray = VK_TRUE;
        use.v12.descriptorBindingPartiallyBound = VK_TRUE;
        use.v12.descriptorBindingUpdateUnusedWhilePending = VK_TRUE;
        use.v12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
        use.v12.descriptorBindingStorageImageUpdateAfterBind = VK_TRUE;
        use.v12.descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE;
        use.v12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
        use.v12.shaderStorageImageArrayNonUniformIndexing = VK_TRUE;
        use.v12.shaderStorageBufferArrayNonUniformIndexing = VK_TRUE;
    }
    use.v13.dynamicRendering = VK_TRUE;
    use.v13.synchronization2 = VK_TRUE;
    if (rays) {
        use.v12.bufferDeviceAddress = VK_TRUE;
        use.accel.accelerationStructure = VK_TRUE;
        use.rayQuery.rayQuery = VK_TRUE;
    }
    if (meshes) {
        use.mesh.taskShader = VK_TRUE;
        use.mesh.meshShader = VK_TRUE;
    }

    std::vector<const char*> extensions;
    const std::vector<VkExtensionProperties> available = deviceExtensions(physical_);
    hasSwapchain_ = hasExtension(available, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    if (hasSwapchain_) extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    constexpr const char* kPortability = "VK_KHR_portability_subset";
    if (hasExtension(available, kPortability)) extensions.push_back(kPortability);
    // without this, signed % is undefined for negative numbers
    VkPhysicalDeviceMaintenance8FeaturesKHR maintenance8 = {};
    maintenance8.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_8_FEATURES_KHR;
    maintenance8.maintenance8 = VK_TRUE;
    if (layerKnowsMaintenance8_ && hasExtension(available, VK_KHR_MAINTENANCE_8_EXTENSION_NAME)) {
        extensions.push_back(VK_KHR_MAINTENANCE_8_EXTENSION_NAME);
        maintenance8.pNext = use.core.pNext;
        use.core.pNext = &maintenance8;
    }
    // shows the newest frame at each refresh, in step with the other APIs
    VkPhysicalDevicePresentModeFifoLatestReadyFeaturesKHR latestReady = {};
    latestReady.sType =
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_MODE_FIFO_LATEST_READY_FEATURES_KHR;
    if (hasSwapchain_ && layerKnowsLatestReady_ &&
        hasExtension(available, VK_KHR_PRESENT_MODE_FIFO_LATEST_READY_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2 supported = {};
        supported.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        supported.pNext = &latestReady;
        vkGetPhysicalDeviceFeatures2(physical_, &supported);
        hasLatestReady_ = latestReady.presentModeFifoLatestReady != VK_FALSE;
    }
    if (hasLatestReady_) {
        extensions.push_back(VK_KHR_PRESENT_MODE_FIFO_LATEST_READY_EXTENSION_NAME);
        latestReady.pNext = use.core.pNext;
        use.core.pNext = &latestReady;
    }
    if (rays) {
        extensions.insert(extensions.end(), std::begin(kRayExtensions), std::end(kRayExtensions));
    }
    if (meshes) extensions.push_back(VK_EXT_MESH_SHADER_EXTENSION_NAME);

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo = {};
    queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueInfo.queueFamilyIndex = queueFamily;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;
    VkDeviceCreateInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    info.pNext = &use.core;
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queueInfo;
    info.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    info.ppEnabledExtensionNames = extensions.data();
    Result result = check(vkCreateDevice(physical_, &info, nullptr, &device), "vkCreateDevice");
    if (result != Result::Ok) return result;
    volkLoadDeviceTable(&vk, device);
    vk.vkGetDeviceQueue(device, queueFamily, 0, &queue_);

    VmaVulkanFunctions functions = {};
    functions.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    functions.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
    VmaAllocatorCreateInfo allocatorInfo = {};
    allocatorInfo.physicalDevice = physical_;
    allocatorInfo.device = device;
    allocatorInfo.instance = instance_;
    allocatorInfo.vulkanApiVersion = kApiVersion;
    allocatorInfo.pVulkanFunctions = &functions;
    if (rays) allocatorInfo.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
    return check(vmaCreateAllocator(&allocatorInfo, &allocator_), "vmaCreateAllocator");
}

void VulkanDevice::fillCaps() {
    VkPhysicalDeviceVulkan11Properties v11 = {};
    v11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES;
    VkPhysicalDeviceVulkan13Properties v13 = {};
    v13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES;
    VkPhysicalDeviceVulkan12Properties v12 = {};
    v12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES;
    v11.pNext = &v12;
    v12.pNext = &v13;
    VkPhysicalDeviceProperties2 properties = {};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    properties.pNext = &v11;
    vkGetPhysicalDeviceProperties2(physical_, &properties);
    FeatureChain have;
    have.link(false, false);
    vkGetPhysicalDeviceFeatures2(physical_, &have.core);

    const VkPhysicalDeviceLimits& limits = properties.properties.limits;
    caps_.backend = Backend::Vulkan;
    std::snprintf(caps_.adapterName, sizeof(caps_.adapterName), "%s",
                  properties.properties.deviceName);
    std::snprintf(caps_.driver, sizeof(caps_.driver), "%.100s %.150s", v12.driverName,
                  v12.driverInfo);
    caps_.maxBufferSize = v13.maxBufferSize;
    caps_.maxStorageBindingSize = limits.maxStorageBufferRange;
    caps_.maxStorageBuffersPerStage = limits.maxPerStageDescriptorStorageBuffers;
    caps_.maxTextureSize2D = limits.maxImageDimension2D;
    caps_.maxWorkgroupsPerDimension =
        std::min({limits.maxComputeWorkGroupCount[0], limits.maxComputeWorkGroupCount[1],
                  limits.maxComputeWorkGroupCount[2]});
    caps_.minWaveSize = v13.minSubgroupSize;
    caps_.maxWaveSize = v13.maxSubgroupSize;
    timestampPeriod_ = limits.timestampPeriod;
    splitsTimestamps = v12.driverID == VK_DRIVER_ID_MESA_KOSMICKRISP;

    caps_.features = Feature::BlockingWait;
    constexpr VkSubgroupFeatureFlags kWaveOps =
        VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_VOTE_BIT |
        VK_SUBGROUP_FEATURE_ARITHMETIC_BIT | VK_SUBGROUP_FEATURE_BALLOT_BIT;
    if ((v11.subgroupSupportedOperations & kWaveOps) == kWaveOps) {
        caps_.features = caps_.features | Feature::WaveOps;
    }
    if (limits.timestampComputeAndGraphics) caps_.features = caps_.features | Feature::Timestamps;
    if (have.v12.drawIndirectCount) caps_.features = caps_.features | Feature::DrawIndirectCount;
    if (hasBindless(have, limits, v12)) caps_.features = caps_.features | Feature::Bindless;
    if (have.core.features.shaderInt64 && have.v12.shaderBufferInt64Atomics) {
        caps_.features = caps_.features | Feature::Atomic64MinMax;
    }
    if (hasRayQuery(physical_)) caps_.features = caps_.features | Feature::RayQuery;
    if (hasMeshShader(physical_)) caps_.features = caps_.features | Feature::MeshShader;
}

void VulkanDevice::shutdown() {
    if (device) {
        vk.vkDeviceWaitIdle(device);
        if (timeline_) poll();
        surfaces.forEach([this](VulkanSurface& surface) { destroySurface(surface); });

        Garbage rest;
        buffers.forEach([&](VulkanBuffer& item) { rest.buffers.push_back(item); });
        textures.forEach([&](VulkanTexture& item) {
            if (item.allocation) rest.textures.push_back(item);
        });
        views.forEach([&](VulkanTextureView& item) { rest.views.push_back(item.view); });
        samplers.forEach([&](VulkanSampler& item) { rest.samplers.push_back(item.sampler); });
        layouts.forEach([&](VulkanBindGroupLayout& item) { rest.layouts.push_back(item.layout); });
        pipelines.forEach([&](VulkanPipeline& item) { rest.pipelines.push_back(item); });
        timestampHeaps.forEach(
            [&](VulkanTimestampHeap& item) { rest.queryPools.push_back(item.pool); });
        accelStructs.forEach([&](VulkanAccelStruct& item) { rest.accelStructs.push_back(item); });
        const size_t ours = transientBuffer_ ? 1 : 0;
        const size_t leaks = rest.buffers.size() - ours + rest.textures.size() + rest.views.size() +
                             rest.samplers.size() + rest.layouts.size() + rest.pipelines.size() +
                             rest.queryPools.size() + rest.accelStructs.size();
        if (leaks > 0) log(LogLevel::Warning, "%zu resources were never destroyed", leaks);

        for (Frame& frame : frames_) {
            collect(frame.garbage);
            for (auto& list : frame.lists) list->shutdown();
            frame.lists.clear();
        }
        collect(rest);
        for (VkDescriptorPool pool : descriptorPools_) {
            vk.vkDestroyDescriptorPool(device, pool, nullptr);
        }
        vk.vkDestroyDescriptorPool(device, bindlessPool_, nullptr);
        vk.vkDestroyDescriptorSetLayout(device, bindlessLayout_, nullptr);
        vk.vkDestroyDescriptorSetLayout(device, emptyLayout_, nullptr);
        if (timeline_) vk.vkDestroySemaphore(device, timeline_, nullptr);
        if (allocator_) vmaDestroyAllocator(allocator_);
        vk.vkDestroyDevice(device, nullptr);
    }
    if (messenger_) vkDestroyDebugUtilsMessengerEXT(instance_, messenger_, nullptr);
    if (instance_) vkDestroyInstance(instance_, nullptr);
}

void VulkanDevice::collect(Garbage& garbage) {
    for (const VulkanAccelStruct& item : garbage.accelStructs) {
        vk.vkDestroyAccelerationStructureKHR(device, item.native, nullptr);
        vmaDestroyBuffer(allocator_, item.buffer, item.allocation);
    }
    for (const VulkanBuffer& item : garbage.buffers) {
        vmaDestroyBuffer(allocator_, item.buffer, item.allocation);
    }
    for (VkImageView view : garbage.views) vk.vkDestroyImageView(device, view, nullptr);
    for (const VulkanTexture& item : garbage.textures) {
        vmaDestroyImage(allocator_, item.image, item.allocation);
    }
    for (VkSampler sampler : garbage.samplers) vk.vkDestroySampler(device, sampler, nullptr);
    for (const VulkanPipeline& item : garbage.pipelines) {
        vk.vkDestroyPipeline(device, item.pipeline, nullptr);
        vk.vkDestroyPipelineLayout(device, item.layout, nullptr);
    }
    for (VkDescriptorSetLayout layout : garbage.layouts) {
        vk.vkDestroyDescriptorSetLayout(device, layout, nullptr);
    }
    for (VkQueryPool pool : garbage.queryPools) vk.vkDestroyQueryPool(device, pool, nullptr);
    if (!garbage.groups.empty()) {
        const std::lock_guard<std::mutex> lock(descriptorMutex_);
        for (const VulkanBindGroup& item : garbage.groups) {
            vk.vkFreeDescriptorSets(device, item.pool, 1, &item.set);
        }
    }
    for (const BindlessSlot& slot : garbage.bindless) {
        bindlessArrays_[static_cast<size_t>(slot.kind)].free.push_back(slot.index);
    }
    garbage = {};
}

Result VulkanDevice::beginFrame() {
    if (inFrame_) {
        log(LogLevel::Error, "beginFrame() called twice without endFrame()");
        return Result::InvalidArgument;
    }
    const uint32_t next = (frameSlot_ + 1) % kFramesInFlight;
    const Result result = waitFor(frames_[next].submitValue);
    if (result != Result::Ok) return result;
    {
        const std::lock_guard<std::mutex> lock(garbageMutex_);
        frameSlot_ = next;
        collect(frames_[next].garbage);
    }
    frames_[next].usedLists = 0;
    transientUsed_ = 0;
    inFrame_ = true;
    poll();
    return Result::Ok;
}

void VulkanDevice::endFrame() {
    if (!inFrame_) log(LogLevel::Error, "endFrame() called without beginFrame()");
    inFrame_ = false;
}

CommandList* VulkanDevice::beginCommands(const char* name) {
    if (!inFrame_) {
        log(LogLevel::Error, "beginCommands() called outside a frame");
        return nullptr;
    }
    Frame& frame = frames_[frameSlot_];
    if (frame.usedLists == frame.lists.size()) {
        auto list = std::make_unique<VulkanCommandList>(*this);
        if (list->init() != Result::Ok) {
            list->shutdown();
            return nullptr;
        }
        frame.lists.push_back(std::move(list));
    }
    VulkanCommandList* list = frame.lists[frame.usedLists].get();
    if (list->begin(name) != Result::Ok) return nullptr;
    ++frame.usedLists;
    return list;
}

Result VulkanDevice::queueSubmit(const VkSubmitInfo2& info) {
    const Result result =
        check(vk.vkQueueSubmit2(queue_, 1, &info, VK_NULL_HANDLE), "vkQueueSubmit2");
    if (result != Result::Ok) return result;
    ++lastSubmit_;
    frames_[frameSlot_].submitValue = lastSubmit_;
    return Result::Ok;
}

Result VulkanDevice::submit(Span<CommandList* const> lists, SubmitId* out) {
    if (!inFrame_) {
        log(LogLevel::Error, "submit() called outside a frame");
        return Result::InvalidArgument;
    }
    submitScratch_.clear();
    Result result = Result::Ok;
    for (CommandList* item : lists) {
        auto* list = static_cast<VulkanCommandList*>(item);
        const Result finished = list ? list->finish() : Result::InvalidArgument;
        if (finished != Result::Ok) result = finished;
        if (!list) continue;
        VkCommandBufferSubmitInfo info = {};
        info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
        info.commandBuffer = list->commandBuffer();
        submitScratch_.push_back(info);
    }
    if (result != Result::Ok) return result;

    std::vector<VkSemaphoreSubmitInfo> waits;
    surfaces.forEach([&](VulkanSurface& surface) {
        if (!surface.needsWait) return;
        VkSemaphoreSubmitInfo wait = {};
        wait.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
        wait.semaphore = surface.acquireSemaphores[frameSlot_];
        wait.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        waits.push_back(wait);
    });
    VkSemaphoreSubmitInfo signal = {};
    signal.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    signal.semaphore = timeline_;
    signal.value = lastSubmit_ + 1;
    signal.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    VkSubmitInfo2 info = {};
    info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    info.waitSemaphoreInfoCount = static_cast<uint32_t>(waits.size());
    info.pWaitSemaphoreInfos = waits.data();
    info.commandBufferInfoCount = static_cast<uint32_t>(submitScratch_.size());
    info.pCommandBufferInfos = submitScratch_.data();
    info.signalSemaphoreInfoCount = 1;
    info.pSignalSemaphoreInfos = &signal;
    result = queueSubmit(info);
    if (result != Result::Ok) return result;
    surfaces.forEach([](VulkanSurface& surface) { surface.needsWait = false; });
    if (out) *out = lastSubmit_;
    return Result::Ok;
}

bool VulkanDevice::isComplete(SubmitId id) {
    uint64_t value = 0;
    vk.vkGetSemaphoreCounterValue(device, timeline_, &value);
    return value >= id;
}

Result VulkanDevice::waitFor(SubmitId id) {
    if (id > lastSubmit_) return Result::InvalidArgument;
    VkSemaphoreWaitInfo info = {};
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
    info.semaphoreCount = 1;
    info.pSemaphores = &timeline_;
    info.pValues = &id;
    return check(vk.vkWaitSemaphores(device, &info, UINT64_MAX), "vkWaitSemaphores");
}

Result VulkanDevice::waitIdle() {
    const Result result = check(vk.vkDeviceWaitIdle(device), "vkDeviceWaitIdle");
    poll();
    return result;
}

Result VulkanDevice::readBuffer(BufferHandle buffer, uint64_t offset, uint64_t size, ReadFn fn,
                                void* user) {
    const VulkanBuffer* source = buffers.get(buffer);
    if (!source || source->memory != Memory::Readback || offset + size > source->size || !fn) {
        log(LogLevel::Error, "readBuffer() needs a readback buffer and a range inside it");
        return Result::InvalidArgument;
    }
    PendingRead read;
    read.submitValue = lastSubmit_;
    read.buffer = buffer;
    read.offset = offset;
    read.size = size;
    read.fn = fn;
    read.user = user;
    reads_.push_back(read);
    return Result::Ok;
}

Result VulkanDevice::readTimestamps(TimestampHeapHandle heap, uint32_t first, uint32_t count,
                                    ReadFn fn, void* user) {
    const VulkanTimestampHeap* source = timestampHeaps.get(heap);
    if (!source || first + count > source->count || !fn) {
        log(LogLevel::Error, "readTimestamps() needs a heap and a range inside it");
        return Result::InvalidArgument;
    }
    PendingRead read;
    read.submitValue = lastSubmit_;
    read.heap = heap;
    read.offset = first;
    read.size = count;
    read.fn = fn;
    read.user = user;
    reads_.push_back(read);
    return Result::Ok;
}

void VulkanDevice::finishRead(const PendingRead& read) {
    if (read.heap) {
        const VulkanTimestampHeap* heap = timestampHeaps.get(read.heap);
        std::vector<uint64_t> times(read.size);
        const uint64_t bytes = read.size * sizeof(uint64_t);
        Result result = Result::InvalidArgument;
        if (heap) {
            result = toResult(
                vk.vkGetQueryPoolResults(device, heap->pool, static_cast<uint32_t>(read.offset),
                                         static_cast<uint32_t>(read.size), bytes, times.data(),
                                         sizeof(uint64_t), VK_QUERY_RESULT_64_BIT));
        }
        for (uint64_t& time : times) {
            time = static_cast<uint64_t>(static_cast<double>(time) *
                                         static_cast<double>(timestampPeriod_));
        }
        const bool ok = result == Result::Ok;
        read.fn(result, ok ? times.data() : nullptr, ok ? bytes : 0, read.user);
        return;
    }
    const VulkanBuffer* buffer = buffers.get(read.buffer);
    if (!buffer) {
        read.fn(Result::InvalidArgument, nullptr, 0, read.user);
        return;
    }
    vmaInvalidateAllocation(allocator_, buffer->allocation, read.offset, read.size);
    read.fn(Result::Ok, static_cast<const char*>(buffer->mapped) + read.offset, read.size,
            read.user);
}

void VulkanDevice::poll() {
    if (reads_.empty()) return;
    // callbacks can queue more reads, so take the finished ones out first
    std::vector<PendingRead> ready;
    const auto pending = std::stable_partition(
        reads_.begin(), reads_.end(),
        [this](const PendingRead& read) { return !isComplete(read.submitValue); });
    ready.assign(pending, reads_.end());
    reads_.erase(pending, reads_.end());
    for (const PendingRead& read : ready) finishRead(read);
}

TransientAlloc VulkanDevice::allocTransient(uint64_t size, uint32_t alignment) {
    uint64_t start = 0;
    uint64_t used = transientUsed_.load(std::memory_order_relaxed);
    do {
        start = (used + alignment - 1) / alignment * alignment;
        if (start + size > transientPerFrame_) return {};
    } while (!transientUsed_.compare_exchange_weak(used, start + size, std::memory_order_relaxed));
    TransientAlloc result;
    result.offset = frameSlot_ * transientPerFrame_ + start;
    result.cpu = transientMapped_ + result.offset;
    result.buffer = transientBuffer_;
    return result;
}

void createVulkanDevice(const DeviceDesc& desc, DeviceFn fn, void* user) {
    auto* created = new VulkanDevice();
    const Result result = created->init(desc);
    if (result != Result::Ok) {
        created->shutdown();
        delete created;
        created = nullptr;
    }
    fn(result, created, user);
}

void destroyVulkanDevice(Device* device) {
    auto* vulkan = static_cast<VulkanDevice*>(device);
    vulkan->shutdown();
    delete vulkan;
}

}
