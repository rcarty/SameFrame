// plain Vulkan until the RHI can run these
#include <volk.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "gpu_sort/sort_plan.h"
#include "sort_cases.h"

namespace sameframe {
namespace {

constexpr int kSkipped = 77;
constexpr uint32_t kMaxStorageBuffers = 5;
constexpr uint32_t kConstantSlot = 256;
constexpr uint32_t kGuardWords = 64;
constexpr uint32_t kPoison = 0xdeadbeef;

const char* const kShaderFiles[kSortShaderCount] = {
    "radix_histogram", "radix_scatter", "radix_scatter_kv", "scan_blocks",
    "scan_add",        "bitonic_local", "bitonic_global",
};
const uint32_t kStorageBuffers[kSortShaderCount] = {2, 3, 5, 2, 2, 1, 1};

int validationErrors = 0;

void check(VkResult result, const char* what) {
    if (result != VK_SUCCESS) {
        std::printf("%s failed with %d\n", what, static_cast<int>(result));
        std::exit(1);
    }
}

template <typename T>
T vkStruct(VkStructureType type) {
    T value = {};
    value.sType = type;
    return value;
}

VKAPI_ATTR VkBool32 VKAPI_CALL onMessage(VkDebugUtilsMessageSeverityFlagBitsEXT,
                                         VkDebugUtilsMessageTypeFlagsEXT,
                                         const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    std::printf("validation: %s\n", data->pMessage);
    validationErrors++;
    return VK_FALSE;
}

struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint32_t* mapped = nullptr;
};

class Runner {
public:
    Runner() = default;
    Runner(const Runner&) = delete;
    Runner& operator=(const Runner&) = delete;
    ~Runner();

    bool init(const char* shaderDir);
    bool run(const SortCase& test);

private:
    bool createDevice();
    void createPipelines(const char* shaderDir);
    Buffer createBuffer(uint32_t words, VkBufferUsageFlags usage);
    void destroyBuffer(const Buffer& buffer);
    void submit(const SortPlan& plan, const std::vector<Buffer>& buffers, const Buffer& constants);

    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger_ = VK_NULL_HANDLE;
    VkPhysicalDevice gpu_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    VkCommandPool commandPool_ = VK_NULL_HANDLE;
    uint32_t queueFamily_ = 0;
    VkDescriptorSetLayout setLayouts_[kSortShaderCount] = {};
    VkPipelineLayout layouts_[kSortShaderCount] = {};
    VkPipeline pipelines_[kSortShaderCount] = {};
};

Runner::~Runner() {
    if (device_ != VK_NULL_HANDLE) {
        for (uint32_t i = 0; i < kSortShaderCount; i++) {
            vkDestroyPipeline(device_, pipelines_[i], nullptr);
            vkDestroyPipelineLayout(device_, layouts_[i], nullptr);
            vkDestroyDescriptorSetLayout(device_, setLayouts_[i], nullptr);
        }
        vkDestroyCommandPool(device_, commandPool_, nullptr);
        vkDestroyDevice(device_, nullptr);
    }
    if (messenger_ != VK_NULL_HANDLE) {
        const auto destroy = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance_, "vkDestroyDebugUtilsMessengerEXT"));
        destroy(instance_, messenger_, nullptr);
    }
    if (instance_ != VK_NULL_HANDLE) {
        vkDestroyInstance(instance_, nullptr);
    }
}

bool Runner::init(const char* shaderDir) {
    if (!createDevice()) {
        return false;
    }
    createPipelines(shaderDir);
    return true;
}

bool Runner::createDevice() {
    if (volkInitialize() != VK_SUCCESS) return false;
    uint32_t layerCount = 0;
    vkEnumerateInstanceLayerProperties(&layerCount, nullptr);
    std::vector<VkLayerProperties> layers(layerCount);
    vkEnumerateInstanceLayerProperties(&layerCount, layers.data());
    const char* validationLayer = "VK_LAYER_KHRONOS_validation";
    const bool validate =
        std::any_of(layers.begin(), layers.end(), [&](const VkLayerProperties& layer) {
            return std::strcmp(layer.layerName, validationLayer) == 0;
        });

    auto app = vkStruct<VkApplicationInfo>(VK_STRUCTURE_TYPE_APPLICATION_INFO);
    app.apiVersion = VK_API_VERSION_1_3;

    auto messages = vkStruct<VkDebugUtilsMessengerCreateInfoEXT>(
        VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT);
    messages.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                               VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    messages.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
    messages.pfnUserCallback = onMessage;

    // doesn't notice a missing barrier between dispatches
    const VkValidationFeatureEnableEXT syncValidation =
        VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
    auto features = vkStruct<VkValidationFeaturesEXT>(VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT);
    features.pNext = &messages;
    features.enabledValidationFeatureCount = 1;
    features.pEnabledValidationFeatures = &syncValidation;

    const char* debugExtension = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    auto instanceInfo = vkStruct<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
    instanceInfo.pApplicationInfo = &app;
    if (validate) {
        instanceInfo.pNext = &features;
        instanceInfo.enabledLayerCount = 1;
        instanceInfo.ppEnabledLayerNames = &validationLayer;
        instanceInfo.enabledExtensionCount = 1;
        instanceInfo.ppEnabledExtensionNames = &debugExtension;
    }
    if (vkCreateInstance(&instanceInfo, nullptr, &instance_) != VK_SUCCESS) {
        return false;
    }
    volkLoadInstance(instance_);
    if (validate) {
        const auto create = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance_, "vkCreateDebugUtilsMessengerEXT"));
        check(create(instance_, &messages, nullptr, &messenger_), "vkCreateDebugUtilsMessengerEXT");
    }

    uint32_t gpuCount = 0;
    vkEnumeratePhysicalDevices(instance_, &gpuCount, nullptr);
    std::vector<VkPhysicalDevice> gpus(gpuCount);
    vkEnumeratePhysicalDevices(instance_, &gpuCount, gpus.data());
    VkPhysicalDeviceProperties best = {};
    for (VkPhysicalDevice gpu : gpus) {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(gpu, &properties);
        if (properties.apiVersion < VK_API_VERSION_1_3) {
            continue;
        }
        if (gpu_ == VK_NULL_HANDLE ||
            properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
            gpu_ = gpu;
            best = properties;
        }
    }
    if (gpu_ == VK_NULL_HANDLE) {
        return false;
    }
    std::printf("%s, validation %s\n", best.deviceName, validate ? "on" : "off");

    uint32_t familyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(gpu_, &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu_, &familyCount, families.data());
    while (queueFamily_ < familyCount &&
           (families[queueFamily_].queueFlags & VK_QUEUE_COMPUTE_BIT) == 0) {
        queueFamily_++;
    }
    if (queueFamily_ == familyCount) {
        return false;
    }

    const float priority = 1.0f;
    auto queueInfo = vkStruct<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
    queueInfo.queueFamilyIndex = queueFamily_;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;
    auto deviceInfo = vkStruct<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    check(vkCreateDevice(gpu_, &deviceInfo, nullptr, &device_), "vkCreateDevice");
    volkLoadDevice(device_);
    vkGetDeviceQueue(device_, queueFamily_, 0, &queue_);

    auto poolInfo = vkStruct<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
    poolInfo.queueFamilyIndex = queueFamily_;
    check(vkCreateCommandPool(device_, &poolInfo, nullptr, &commandPool_), "vkCreateCommandPool");
    return true;
}

std::vector<uint32_t> readSpirv(const std::string& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) {
        std::printf("can't open %s\n", path.c_str());
        std::exit(1);
    }
    const auto size = static_cast<size_t>(file.tellg());
    std::vector<uint32_t> words(size / sizeof(uint32_t));
    file.seekg(0);
    file.read(reinterpret_cast<char*>(words.data()), static_cast<std::streamsize>(size));
    return words;
}

void Runner::createPipelines(const char* shaderDir) {
    for (uint32_t i = 0; i < kSortShaderCount; i++) {
        VkDescriptorSetLayoutBinding bindings[1 + kMaxStorageBuffers] = {};
        for (uint32_t slot = 0; slot <= kStorageBuffers[i]; slot++) {
            bindings[slot].binding = slot;
            bindings[slot].descriptorType =
                slot == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            bindings[slot].descriptorCount = 1;
            bindings[slot].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        }
        auto setInfo = vkStruct<VkDescriptorSetLayoutCreateInfo>(
            VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
        setInfo.bindingCount = 1 + kStorageBuffers[i];
        setInfo.pBindings = bindings;
        check(vkCreateDescriptorSetLayout(device_, &setInfo, nullptr, &setLayouts_[i]),
              "vkCreateDescriptorSetLayout");

        auto layoutInfo =
            vkStruct<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &setLayouts_[i];
        check(vkCreatePipelineLayout(device_, &layoutInfo, nullptr, &layouts_[i]),
              "vkCreatePipelineLayout");

        const std::vector<uint32_t> code =
            readSpirv(std::string(shaderDir) + "/" + kShaderFiles[i] + ".spirv");
        auto moduleInfo =
            vkStruct<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
        moduleInfo.codeSize = code.size() * sizeof(uint32_t);
        moduleInfo.pCode = code.data();
        VkShaderModule module = VK_NULL_HANDLE;
        check(vkCreateShaderModule(device_, &moduleInfo, nullptr, &module), "vkCreateShaderModule");

        auto pipelineInfo =
            vkStruct<VkComputePipelineCreateInfo>(VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO);
        pipelineInfo.stage = vkStruct<VkPipelineShaderStageCreateInfo>(
            VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO);
        pipelineInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        pipelineInfo.stage.module = module;
        pipelineInfo.stage.pName = "main";
        pipelineInfo.layout = layouts_[i];
        check(vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr,
                                       &pipelines_[i]),
              "vkCreateComputePipelines");
        vkDestroyShaderModule(device_, module, nullptr);
    }
}

Buffer Runner::createBuffer(uint32_t words, VkBufferUsageFlags usage) {
    Buffer result;
    auto info = vkStruct<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
    info.size = VkDeviceSize{words} * sizeof(uint32_t);
    info.usage = usage;
    check(vkCreateBuffer(device_, &info, nullptr, &result.buffer), "vkCreateBuffer");

    VkMemoryRequirements needs;
    vkGetBufferMemoryRequirements(device_, result.buffer, &needs);
    VkPhysicalDeviceMemoryProperties memory;
    vkGetPhysicalDeviceMemoryProperties(gpu_, &memory);
    // Vulkan promises a type like this for buffers
    const VkMemoryPropertyFlags wanted =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t type = 0;
    while ((needs.memoryTypeBits & (1u << type)) == 0 ||
           (memory.memoryTypes[type].propertyFlags & wanted) != wanted) {
        type++;
    }
    auto allocate = vkStruct<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
    allocate.allocationSize = needs.size;
    allocate.memoryTypeIndex = type;
    check(vkAllocateMemory(device_, &allocate, nullptr, &result.memory), "vkAllocateMemory");
    check(vkBindBufferMemory(device_, result.buffer, result.memory, 0), "vkBindBufferMemory");
    void* mapped = nullptr;
    check(vkMapMemory(device_, result.memory, 0, VK_WHOLE_SIZE, 0, &mapped), "vkMapMemory");
    result.mapped = static_cast<uint32_t*>(mapped);
    return result;
}

void Runner::destroyBuffer(const Buffer& buffer) {
    vkDestroyBuffer(device_, buffer.buffer, nullptr);
    vkFreeMemory(device_, buffer.memory, nullptr);
}

void Runner::submit(const SortPlan& plan, const std::vector<Buffer>& buffers,
                    const Buffer& constants) {
    const auto stepCount = static_cast<uint32_t>(plan.steps.size());
    const VkDescriptorPoolSize poolSizes[] = {
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, stepCount},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, stepCount * kMaxStorageBuffers},
    };
    auto poolInfo =
        vkStruct<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
    poolInfo.maxSets = stepCount;
    poolInfo.poolSizeCount = 2;
    poolInfo.pPoolSizes = poolSizes;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    check(vkCreateDescriptorPool(device_, &poolInfo, nullptr, &pool), "vkCreateDescriptorPool");

    auto commandsInfo =
        vkStruct<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
    commandsInfo.commandPool = commandPool_;
    commandsInfo.commandBufferCount = 1;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    check(vkAllocateCommandBuffers(device_, &commandsInfo, &commands), "vkAllocateCommandBuffers");
    auto begin = vkStruct<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
    check(vkBeginCommandBuffer(commands, &begin), "vkBeginCommandBuffer");

    for (uint32_t i = 0; i < stepCount; i++) {
        const SortStep& step = plan.steps[i];
        const auto shader = static_cast<uint32_t>(step.shader);
        std::memcpy(constants.mapped + size_t{i} * (kConstantSlot / sizeof(uint32_t)),
                    step.constants, sizeof(step.constants));

        auto setInfo =
            vkStruct<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
        setInfo.descriptorPool = pool;
        setInfo.descriptorSetCount = 1;
        setInfo.pSetLayouts = &setLayouts_[shader];
        VkDescriptorSet set = VK_NULL_HANDLE;
        check(vkAllocateDescriptorSets(device_, &setInfo, &set), "vkAllocateDescriptorSets");

        VkDescriptorBufferInfo infos[1 + kMaxStorageBuffers] = {};
        VkWriteDescriptorSet writes[1 + kMaxStorageBuffers] = {};
        for (uint32_t slot = 0; slot <= step.bufferCount; slot++) {
            infos[slot] = slot == 0 ? VkDescriptorBufferInfo{constants.buffer,
                                                             VkDeviceSize{i} * kConstantSlot,
                                                             sizeof(step.constants)}
                                    : VkDescriptorBufferInfo{buffers[step.buffers[slot - 1]].buffer,
                                                             0, VK_WHOLE_SIZE};
            writes[slot] = vkStruct<VkWriteDescriptorSet>(VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET);
            writes[slot].dstSet = set;
            writes[slot].dstBinding = slot;
            writes[slot].descriptorCount = 1;
            writes[slot].descriptorType =
                slot == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[slot].pBufferInfo = &infos[slot];
        }
        vkUpdateDescriptorSets(device_, 1 + step.bufferCount, writes, 0, nullptr);

        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipelines_[shader]);
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, layouts_[shader], 0, 1,
                                &set, 0, nullptr);
        vkCmdDispatch(commands, step.groupsX, step.groupsY, 1);

        const bool last = i + 1 == stepCount;
        auto barrier = vkStruct<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask =
            last ? VK_ACCESS_HOST_READ_BIT : VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(
            commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            last ? VK_PIPELINE_STAGE_HOST_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1,
            &barrier, 0, nullptr, 0, nullptr);
    }
    check(vkEndCommandBuffer(commands), "vkEndCommandBuffer");

    auto submitInfo = vkStruct<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commands;
    check(vkQueueSubmit(queue_, 1, &submitInfo, VK_NULL_HANDLE), "vkQueueSubmit");
    check(vkQueueWaitIdle(queue_), "vkQueueWaitIdle");
    vkFreeCommandBuffers(device_, commandPool_, 1, &commands);
    vkDestroyDescriptorPool(device_, pool, nullptr);
}

bool matches(const Buffer& buffer, const std::vector<uint32_t>& expected) {
    return std::equal(expected.begin(), expected.end(), buffer.mapped);
}

bool Runner::run(const SortCase& test) {
    const std::vector<uint32_t>& sizes = test.plan.bufferSizes;
    std::vector<Buffer> buffers;
    for (uint32_t size : sizes) {
        const Buffer buffer = createBuffer(size + kGuardWords, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        std::fill_n(buffer.mapped, size + kGuardWords, kPoison);
        buffers.push_back(buffer);
    }
    std::copy(test.keys.begin(), test.keys.end(), buffers[kSortKeys].mapped);
    std::copy(test.values.begin(), test.values.end(), buffers[kSortValues].mapped);

    const auto stepCount = static_cast<uint32_t>(test.plan.steps.size());
    const Buffer constants =
        createBuffer(stepCount * (kConstantSlot / static_cast<uint32_t>(sizeof(uint32_t))),
                     VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    submit(test.plan, buffers, constants);

    bool ok = matches(buffers[kSortKeys], test.expectedKeys) &&
              matches(buffers[kSortValues], test.expectedValues);
    if (test.isScan) {
        ok = ok && buffers.back().mapped[0] == test.expectedTotal;
    }
    // nothing may write past the end of a buffer
    for (size_t i = 0; i < buffers.size(); i++) {
        const uint32_t* guard = buffers[i].mapped + sizes[i];
        ok = ok &&
             std::all_of(guard, guard + kGuardWords, [](uint32_t word) { return word == kPoison; });
    }

    for (const Buffer& buffer : buffers) {
        destroyBuffer(buffer);
    }
    destroyBuffer(constants);
    return ok;
}

int runAll(const char* shaderDir) {
    const std::vector<SortCase> cases = makeSortCases();
    if (cases.empty()) {
        return 1;
    }
    int failed = 0;
    {
        Runner runner;
        if (!runner.init(shaderDir)) {
            std::printf("no Vulkan 1.3 device, skipped\n");
            return kSkipped;
        }
        for (const SortCase& test : cases) {
            const bool ok = runner.run(test);
            std::printf("%s  %s\n", ok ? "ok  " : "FAIL", test.name.c_str());
            failed += ok ? 0 : 1;
        }
    }
    std::printf("%d of %d failed, %d validation messages\n", failed, static_cast<int>(cases.size()),
                validationErrors);
    return failed == 0 && validationErrors == 0 ? 0 : 1;
}

}
}

int main(int argc, char** argv) {
    if (argc != 2) {
        std::printf("usage: gpu_sort_vulkan <folder of .spirv files>\n");
        return 1;
    }
    return sameframe::runAll(argv[1]);
}
