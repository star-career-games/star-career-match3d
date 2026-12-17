#include "vulkan_engine.h"

#include <android/log.h>
#include <algorithm>
#include <cmath>
#include <cstring>

#define LOG_TAG "PitchFrameVK"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace pitchframe {

namespace {

struct MotionPushConstants {
    float hudRects[5][4];
    uint32_t hudCount;
    float sceneCutThreshold;
};

struct WarpPushConstants {
    float alpha;
    int32_t mode;
};

} // namespace

VulkanEngine::VulkanEngine(AAssetManager* assetManager)
    : assetManager_(assetManager) {
    if (initVulkanCore() && createBuffersAndSamplers() && createDescriptorLayoutsAndPool() && createComputePipeline()) {
        initialized_ = true;
        LOGI("VulkanEngine initialized successfully");
    } else {
        LOGE("VulkanEngine initialization failed");
    }
}

VulkanEngine::~VulkanEngine() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
    }
    destroySwapchain();

    for (auto& slot : ahbCache_) {
        releaseAhbSlot(slot);
    }

    if (device_ != VK_NULL_HANDLE) {
        if (computePipeline_) vkDestroyPipeline(device_, computePipeline_, nullptr);
        if (computePipelineLayout_) vkDestroyPipelineLayout(device_, computePipelineLayout_, nullptr);
        if (graphicsPipeline_) vkDestroyPipeline(device_, graphicsPipeline_, nullptr);
        if (graphicsPipelineLayout_) vkDestroyPipelineLayout(device_, graphicsPipelineLayout_, nullptr);
        if (descriptorPool_) vkDestroyDescriptorPool(device_, descriptorPool_, nullptr);
        if (descriptorSetLayout_) vkDestroyDescriptorSetLayout(device_, descriptorSetLayout_, nullptr);
        if (linearSampler_) vkDestroySampler(device_, linearSampler_, nullptr);
        if (motionBuffer_) vkDestroyBuffer(device_, motionBuffer_, nullptr);
        if (motionMemory_) vkFreeMemory(device_, motionMemory_, nullptr);
        if (hudBuffer_) vkDestroyBuffer(device_, hudBuffer_, nullptr);
        if (hudMemory_) vkFreeMemory(device_, hudMemory_, nullptr);
        if (renderFence_) vkDestroyFence(device_, renderFence_, nullptr);
        if (imageAvailableSem_) vkDestroySemaphore(device_, imageAvailableSem_, nullptr);
        if (renderFinishedSem_) vkDestroySemaphore(device_, renderFinishedSem_, nullptr);
        if (commandPool_) vkDestroyCommandPool(device_, commandPool_, nullptr);
        vkDestroyDevice(device_, nullptr);
    }

    if (surface_ != VK_NULL_HANDLE && instance_ != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(instance_, surface_, nullptr);
    }
    if (instance_ != VK_NULL_HANDLE) {
        vkDestroyInstance(instance_, nullptr);
    }
    if (window_) {
        ANativeWindow_release(window_);
        window_ = nullptr;
    }
}

bool VulkanEngine::initVulkanCore() {
    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "PitchFrame";
    appInfo.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    appInfo.pEngineName = "PitchFrameVK";
    appInfo.engineVersion = VK_MAKE_VERSION(0, 1, 0);
    appInfo.apiVersion = VK_API_VERSION_1_1;

    const char* instExts[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_KHR_ANDROID_SURFACE_EXTENSION_NAME,
    };

    VkInstanceCreateInfo instCi{};
    instCi.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instCi.pApplicationInfo = &appInfo;
    instCi.enabledExtensionCount = 2;
    instCi.ppEnabledExtensionNames = instExts;

    if (vkCreateInstance(&instCi, nullptr, &instance_) != VK_SUCCESS) {
        LOGE("vkCreateInstance failed");
        return false;
    }

    uint32_t gpuCount = 0;
    vkEnumeratePhysicalDevices(instance_, &gpuCount, nullptr);
    if (gpuCount == 0) {
        LOGE("No Vulkan physical devices found");
        return false;
    }
    std::vector<VkPhysicalDevice> gpus(gpuCount);
    vkEnumeratePhysicalDevices(instance_, &gpuCount, gpus.data());
    physicalDevice_ = gpus[0];

    uint32_t qfCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice_, &qfCount, nullptr);
    std::vector<VkQueueFamilyProperties> qfProps(qfCount);
    vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice_, &qfCount, qfProps.data());

    bool foundQueue = false;
    for (uint32_t i = 0; i < qfCount; ++i) {
        if ((qfProps[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) &&
            (qfProps[i].queueFlags & VK_QUEUE_COMPUTE_BIT)) {
            queueFamilyIndex_ = i;
            foundQueue = true;
            break;
        }
    }
    if (!foundQueue) {
        LOGE("No combined graphics+compute queue family found");
        return false;
    }

    float priority = 1.0f;
    VkDeviceQueueCreateInfo qCi{};
    qCi.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qCi.queueFamilyIndex = queueFamilyIndex_;
    qCi.queueCount = 1;
    qCi.pQueuePriorities = &priority;

    const char* devExts[] = {
        VK_KHR_SWAPCHAIN_EXTENSION_NAME,
        VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME,
        VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME,
        VK_KHR_SAMPLER_YCBCR_CONVERSION_EXTENSION_NAME,
        VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME,
        VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME,
        VK_KHR_BIND_MEMORY_2_EXTENSION_NAME,
        VK_KHR_MAINTENANCE1_EXTENSION_NAME,
        VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME
    };

    // Filter to extensions actually supported by the device (mandatory ones: swapchain + AHB)
    uint32_t availCount = 0;
    vkEnumerateDeviceExtensionProperties(physicalDevice_, nullptr, &availCount, nullptr);
    std::vector<VkExtensionProperties> availExts(availCount);
    vkEnumerateDeviceExtensionProperties(physicalDevice_, nullptr, &availCount, availExts.data());

    std::vector<const char*> enabledExts;
    for (const char* wanted : devExts) {
        for (const auto& avail : availExts) {
            if (std::strcmp(wanted, avail.extensionName) == 0) {
                enabledExts.push_back(wanted);
                if (std::strcmp(wanted, VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME) == 0) {
                    hasForeignQueueExt_ = true;
                }
                break;
            }
        }
    }

    VkDeviceCreateInfo devCi{};
    devCi.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    devCi.queueCreateInfoCount = 1;
    devCi.pQueueCreateInfos = &qCi;
    devCi.enabledExtensionCount = static_cast<uint32_t>(enabledExts.size());
    devCi.ppEnabledExtensionNames = enabledExts.data();

    if (vkCreateDevice(physicalDevice_, &devCi, nullptr, &device_) != VK_SUCCESS) {
        LOGE("vkCreateDevice failed");
        return false;
    }

    vkGetDeviceQueue(device_, queueFamilyIndex_, 0, &graphicsQueue_);
    fpGetAhbProps_ = reinterpret_cast<PFN_vkGetAndroidHardwareBufferPropertiesANDROID>(
        vkGetDeviceProcAddr(device_, "vkGetAndroidHardwareBufferPropertiesANDROID"));

    if (!fpGetAhbProps_) {
        LOGE("vkGetAndroidHardwareBufferPropertiesANDROID not available");
        return false;
    }

    VkCommandPoolCreateInfo poolCi{};
    poolCi.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolCi.queueFamilyIndex = queueFamilyIndex_;
    poolCi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    if (vkCreateCommandPool(device_, &poolCi, nullptr, &commandPool_) != VK_SUCCESS) return false;

    VkCommandBufferAllocateInfo cmdAi{};
    cmdAi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmdAi.commandPool = commandPool_;
    cmdAi.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmdAi.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(device_, &cmdAi, &commandBuffer_) != VK_SUCCESS) return false;

    VkFenceCreateInfo fenceCi{};
    fenceCi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fenceCi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (vkCreateFence(device_, &fenceCi, nullptr, &renderFence_) != VK_SUCCESS) return false;

    VkSemaphoreCreateInfo semCi{};
    semCi.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    if (vkCreateSemaphore(device_, &semCi, nullptr, &imageAvailableSem_) != VK_SUCCESS) return false;
    if (vkCreateSemaphore(device_, &semCi, nullptr, &renderFinishedSem_) != VK_SUCCESS) return false;

    return true;
}

uint32_t VulkanEngine::findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags props) {
    VkPhysicalDeviceMemoryProperties memProps{};
    vkGetPhysicalDeviceMemoryProperties(physicalDevice_, &memProps);
    for (uint32_t i = 0; i < memProps.memoryTypeCount; ++i) {
        if ((typeFilter & (1u << i)) && (memProps.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    return 0;
}

bool VulkanEngine::createBuffersAndSamplers() {
    auto createHostBuffer = [&](VkDeviceSize size, VkBufferUsageFlags usage,
                                VkBuffer& buf, VkDeviceMemory& mem, void** mapped) -> bool {
        VkBufferCreateInfo bCi{};
        bCi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bCi.size = size;
        bCi.usage = usage;
        bCi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(device_, &bCi, nullptr, &buf) != VK_SUCCESS) return false;

        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device_, buf, &req);

        VkMemoryAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        alloc.allocationSize = req.size;
        alloc.memoryTypeIndex = findMemoryType(
            req.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (vkAllocateMemory(device_, &alloc, nullptr, &mem) != VK_SUCCESS) return false;
        if (vkBindBufferMemory(device_, buf, mem, 0) != VK_SUCCESS) return false;
        if (vkMapMemory(device_, mem, 0, size, 0, mapped) != VK_SUCCESS) return false;
        std::memset(*mapped, 0, size);
        return true;
    };

    if (!createHostBuffer(sizeof(MotionStateGpu), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                          motionBuffer_, motionMemory_, reinterpret_cast<void**>(&motionMapped_))) {
        return false;
    }

    if (!createHostBuffer(sizeof(HudBlockGpu), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                          hudBuffer_, hudMemory_, reinterpret_cast<void**>(&hudMapped_))) {
        return false;
    }

    VkSamplerCreateInfo sCi{};
    sCi.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sCi.magFilter = VK_FILTER_LINEAR;
    sCi.minFilter = VK_FILTER_LINEAR;
    sCi.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sCi.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sCi.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sCi.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    return vkCreateSampler(device_, &sCi, nullptr, &linearSampler_) == VK_SUCCESS;
}

bool VulkanEngine::createDescriptorLayoutsAndPool() {
    VkDescriptorSetLayoutBinding bindings[4]{};

    // 0: prevFrame sampler
    bindings[0].binding = 0;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[0].descriptorCount = 1;
    bindings[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    // 1: currFrame sampler
    bindings[1].binding = 1;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[1].descriptorCount = 1;
    bindings[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    // 2: MotionState SSBO
    bindings[2].binding = 2;
    bindings[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    bindings[2].descriptorCount = 1;
    bindings[2].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    // 3: HudBlock UBO
    bindings[3].binding = 3;
    bindings[3].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    bindings[3].descriptorCount = 1;
    bindings[3].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo layoutCi{};
    layoutCi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutCi.bindingCount = 4;
    layoutCi.pBindings = bindings;
    if (vkCreateDescriptorSetLayout(device_, &layoutCi, nullptr, &descriptorSetLayout_) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorPoolSize poolSizes[3]{};
    poolSizes[0] = {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 4};
    poolSizes[1] = {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2};
    poolSizes[2] = {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 2};

    VkDescriptorPoolCreateInfo poolCi{};
    poolCi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolCi.maxSets = 2;
    poolCi.poolSizeCount = 3;
    poolCi.pPoolSizes = poolSizes;
    if (vkCreateDescriptorPool(device_, &poolCi, nullptr, &descriptorPool_) != VK_SUCCESS) {
        return false;
    }

    VkDescriptorSetAllocateInfo dsAi{};
    dsAi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dsAi.descriptorPool = descriptorPool_;
    dsAi.descriptorSetCount = 1;
    dsAi.pSetLayouts = &descriptorSetLayout_;
    if (vkAllocateDescriptorSets(device_, &dsAi, &descriptorSet_) != VK_SUCCESS) {
        return false;
    }

    // Bind static SSBO & UBO descriptors immediately
    VkDescriptorBufferInfo motionInfo{motionBuffer_, 0, sizeof(MotionStateGpu)};
    VkDescriptorBufferInfo hudInfo{hudBuffer_, 0, sizeof(HudBlockGpu)};

    VkWriteDescriptorSet writes[2]{};
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = descriptorSet_;
    writes[0].dstBinding = 2;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[0].pBufferInfo = &motionInfo;

    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = descriptorSet_;
    writes[1].dstBinding = 3;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    writes[1].pBufferInfo = &hudInfo;

    vkUpdateDescriptorSets(device_, 2, writes, 0, nullptr);
    return true;
}

std::vector<uint32_t> VulkanEngine::loadSpirvAsset(const char* assetPath) {
    if (!assetManager_) return {};
    AAsset* asset = AAssetManager_open(assetManager_, assetPath, AASSET_MODE_BUFFER);
    if (!asset) {
        LOGE("Failed to open shader asset: %s", assetPath);
        return {};
    }
    const off_t size = AAsset_getLength(asset);
    std::vector<uint32_t> code(static_cast<size_t>(size) / sizeof(uint32_t));
    AAsset_read(asset, code.data(), size);
    AAsset_close(asset);
    return code;
}

VkShaderModule VulkanEngine::createShaderModule(const std::vector<uint32_t>& code) {
    if (code.empty()) return VK_NULL_HANDLE;
    VkShaderModuleCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    ci.codeSize = code.size() * sizeof(uint32_t);
    ci.pCode = code.data();
    VkShaderModule mod = VK_NULL_HANDLE;
    vkCreateShaderModule(device_, &ci, nullptr, &mod);
    return mod;
}

bool VulkanEngine::createComputePipeline() {
    auto spv = loadSpirvAsset("shaders/motion_160p.comp.spv");
    VkShaderModule compMod = createShaderModule(spv);
    if (compMod == VK_NULL_HANDLE) return false;

    VkPushConstantRange pcRange{};
    pcRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    pcRange.offset = 0;
    pcRange.size = sizeof(MotionPushConstants);

    VkPipelineLayoutCreateInfo plCi{};
    plCi.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plCi.setLayoutCount = 1;
    plCi.pSetLayouts = &descriptorSetLayout_;
    plCi.pushConstantRangeCount = 1;
    plCi.pPushConstantRanges = &pcRange;
    if (vkCreatePipelineLayout(device_, &plCi, nullptr, &computePipelineLayout_) != VK_SUCCESS) {
        vkDestroyShaderModule(device_, compMod, nullptr);
        return false;
    }

    VkComputePipelineCreateInfo cpCi{};
    cpCi.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cpCi.layout = computePipelineLayout_;
    cpCi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpCi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpCi.stage.module = compMod;
    cpCi.stage.pName = "main";

    VkResult res = vkCreateComputePipelines(device_, VK_NULL_HANDLE, 1, &cpCi, nullptr, &computePipeline_);
    vkDestroyShaderModule(device_, compMod, nullptr);
    return res == VK_SUCCESS;
}

bool VulkanEngine::setOutputWindow(ANativeWindow* window, int width, int height) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_) return false;

    vkDeviceWaitIdle(device_);
    destroySwapchain();

    if (surface_ != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(instance_, surface_, nullptr);
        surface_ = VK_NULL_HANDLE;
    }
    if (window_) {
        ANativeWindow_release(window_);
        window_ = nullptr;
    }
    if (!window || width <= 0 || height <= 0) {
        return false;
    }

    ANativeWindow_acquire(window);
    window_ = window;

    VkAndroidSurfaceCreateInfoKHR surfCi{};
    surfCi.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
    surfCi.window = window_;
    if (vkCreateAndroidSurfaceKHR(instance_, &surfCi, nullptr, &surface_) != VK_SUCCESS) {
        LOGE("vkCreateAndroidSurfaceKHR failed");
        return false;
    }

    return createSwapchain(window_, width, height) && createGraphicsPipeline();
}

bool VulkanEngine::createSwapchain(ANativeWindow* /*window*/, int width, int height) {
    VkSurfaceCapabilitiesKHR caps{};
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice_, surface_, &caps);

    swapchainExtent_.width = std::clamp(static_cast<uint32_t>(width), caps.minImageExtent.width, caps.maxImageExtent.width);
    swapchainExtent_.height = std::clamp(static_cast<uint32_t>(height), caps.minImageExtent.height, caps.maxImageExtent.height);
    swapchainFormat_ = VK_FORMAT_R8G8B8A8_UNORM;

    uint32_t imgCount = std::max(caps.minImageCount, 2u);
    if (caps.maxImageCount > 0 && imgCount > caps.maxImageCount) {
        imgCount = caps.maxImageCount;
    }

    VkSwapchainCreateInfoKHR scCi{};
    scCi.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    scCi.surface = surface_;
    scCi.minImageCount = imgCount;
    scCi.imageFormat = swapchainFormat_;
    scCi.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    scCi.imageExtent = swapchainExtent_;
    scCi.imageArrayLayers = 1;
    scCi.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    scCi.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    // Use IDENTITY so SurfaceFlinger/DPU handles landscape rotation in hardware
    // (fullscreen.vert renders in logical display orientation without pre-rotation)
    scCi.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
        ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
        : caps.currentTransform;
    scCi.compositeAlpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR)
        ? VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR
        : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    scCi.presentMode = VK_PRESENT_MODE_FIFO_KHR; // VSync aligned to 120Hz Choreographer
    scCi.clipped = VK_TRUE;

    if (vkCreateSwapchainKHR(device_, &scCi, nullptr, &swapchain_) != VK_SUCCESS) {
        LOGE("vkCreateSwapchainKHR failed");
        return false;
    }

    uint32_t actualCount = 0;
    vkGetSwapchainImagesKHR(device_, swapchain_, &actualCount, nullptr);
    swapchainImages_.resize(actualCount);
    vkGetSwapchainImagesKHR(device_, swapchain_, &actualCount, swapchainImages_.data());

    // Render pass
    VkAttachmentDescription colorAtt{};
    colorAtt.format = swapchainFormat_;
    colorAtt.samples = VK_SAMPLE_COUNT_1_BIT;
    colorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAtt.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorAtt.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    colorAtt.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    colorAtt.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorRef;

    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dep.srcAccessMask = 0;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo rpCi{};
    rpCi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpCi.attachmentCount = 1;
    rpCi.pAttachments = &colorAtt;
    rpCi.subpassCount = 1;
    rpCi.pSubpasses = &subpass;
    rpCi.dependencyCount = 1;
    rpCi.pDependencies = &dep;
    if (vkCreateRenderPass(device_, &rpCi, nullptr, &renderPass_) != VK_SUCCESS) return false;

    swapchainViews_.resize(actualCount);
    framebuffers_.resize(actualCount);
    for (uint32_t i = 0; i < actualCount; ++i) {
        VkImageViewCreateInfo ivCi{};
        ivCi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivCi.image = swapchainImages_[i];
        ivCi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivCi.format = swapchainFormat_;
        ivCi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(device_, &ivCi, nullptr, &swapchainViews_[i]) != VK_SUCCESS) return false;

        VkFramebufferCreateInfo fbCi{};
        fbCi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbCi.renderPass = renderPass_;
        fbCi.attachmentCount = 1;
        fbCi.pAttachments = &swapchainViews_[i];
        fbCi.width = swapchainExtent_.width;
        fbCi.height = swapchainExtent_.height;
        fbCi.layers = 1;
        if (vkCreateFramebuffer(device_, &fbCi, nullptr, &framebuffers_[i]) != VK_SUCCESS) return false;
    }

    return true;
}

void VulkanEngine::destroySwapchain() {
    if (device_ == VK_NULL_HANDLE) return;
    if (graphicsPipeline_) {
        vkDestroyPipeline(device_, graphicsPipeline_, nullptr);
        graphicsPipeline_ = VK_NULL_HANDLE;
    }
    if (graphicsPipelineLayout_) {
        vkDestroyPipelineLayout(device_, graphicsPipelineLayout_, nullptr);
        graphicsPipelineLayout_ = VK_NULL_HANDLE;
    }
    for (auto fb : framebuffers_) vkDestroyFramebuffer(device_, fb, nullptr);
    framebuffers_.clear();
    for (auto iv : swapchainViews_) vkDestroyImageView(device_, iv, nullptr);
    swapchainViews_.clear();
    if (renderPass_) {
        vkDestroyRenderPass(device_, renderPass_, nullptr);
        renderPass_ = VK_NULL_HANDLE;
    }
    if (swapchain_) {
        vkDestroySwapchainKHR(device_, swapchain_, nullptr);
        swapchain_ = VK_NULL_HANDLE;
    }
    swapchainImages_.clear();
}

bool VulkanEngine::createGraphicsPipeline() {
    auto vertSpv = loadSpirvAsset("shaders/fullscreen.vert.spv");
    auto fragSpv = loadSpirvAsset("shaders/homography_warp.frag.spv");
    VkShaderModule vertMod = createShaderModule(vertSpv);
    VkShaderModule fragMod = createShaderModule(fragSpv);
    if (!vertMod || !fragMod) {
        if (vertMod) vkDestroyShaderModule(device_, vertMod, nullptr);
        if (fragMod) vkDestroyShaderModule(device_, fragMod, nullptr);
        return false;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertMod;
    stages[0].pName = "main";

    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragMod;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkViewport vp{0.0f, 0.0f, static_cast<float>(swapchainExtent_.width),
                  static_cast<float>(swapchainExtent_.height), 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, swapchainExtent_};
    VkPipelineViewportStateCreateInfo vpState{};
    vpState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vpState.viewportCount = 1;
    vpState.pViewports = &vp;
    vpState.scissorCount = 1;
    vpState.pScissors = &scissor;

    VkPipelineRasterizationStateCreateInfo rast{};
    rast.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rast.polygonMode = VK_POLYGON_MODE_FILL;
    rast.cullMode = VK_CULL_MODE_NONE;
    rast.frontFace = VK_FRONT_FACE_CLOCKWISE;
    rast.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineColorBlendAttachmentState cbAtt{};
    cbAtt.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    cbAtt.blendEnable = VK_FALSE;

    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1;
    cb.pAttachments = &cbAtt;

    VkPushConstantRange pcRange{};
    pcRange.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    pcRange.offset = 0;
    pcRange.size = sizeof(WarpPushConstants);

    VkPipelineLayoutCreateInfo plCi{};
    plCi.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plCi.setLayoutCount = 1;
    plCi.pSetLayouts = &descriptorSetLayout_;
    plCi.pushConstantRangeCount = 1;
    plCi.pPushConstantRanges = &pcRange;
    if (vkCreatePipelineLayout(device_, &plCi, nullptr, &graphicsPipelineLayout_) != VK_SUCCESS) {
        vkDestroyShaderModule(device_, vertMod, nullptr);
        vkDestroyShaderModule(device_, fragMod, nullptr);
        return false;
    }

    VkGraphicsPipelineCreateInfo gpCi{};
    gpCi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpCi.stageCount = 2;
    gpCi.pStages = stages;
    gpCi.pVertexInputState = &vi;
    gpCi.pInputAssemblyState = &ia;
    gpCi.pViewportState = &vpState;
    gpCi.pRasterizationState = &rast;
    gpCi.pMultisampleState = &ms;
    gpCi.pColorBlendState = &cb;
    gpCi.layout = graphicsPipelineLayout_;
    gpCi.renderPass = renderPass_;
    gpCi.subpass = 0;

    VkResult res = vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &gpCi, nullptr, &graphicsPipeline_);
    vkDestroyShaderModule(device_, vertMod, nullptr);
    vkDestroyShaderModule(device_, fragMod, nullptr);
    return res == VK_SUCCESS;
}

void VulkanEngine::releaseAhbSlot(ImportedAhbFrame& slot) {
    if (device_ != VK_NULL_HANDLE) {
        if (slot.view) vkDestroyImageView(device_, slot.view, nullptr);
        if (slot.image) vkDestroyImage(device_, slot.image, nullptr);
        if (slot.memory) vkFreeMemory(device_, slot.memory, nullptr);
    }
    if (slot.ahb) {
        AHardwareBuffer_release(slot.ahb);
    }
    slot = ImportedAhbFrame{};
}

bool VulkanEngine::importAhbToSlot(AHardwareBuffer* buffer, int64_t timestampNs, ImportedAhbFrame& slot) {
    releaseAhbSlot(slot);

    AHardwareBuffer_Desc desc{};
    AHardwareBuffer_describe(buffer, &desc);

    VkAndroidHardwareBufferFormatPropertiesANDROID fmtProps{};
    fmtProps.sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID;

    VkAndroidHardwareBufferPropertiesANDROID ahbProps{};
    ahbProps.sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID;
    ahbProps.pNext = &fmtProps;

    if (fpGetAhbProps_(device_, buffer, &ahbProps) != VK_SUCCESS) {
        LOGE("vkGetAndroidHardwareBufferPropertiesANDROID failed");
        return false;
    }

    VkExternalMemoryImageCreateInfo extImgCi{};
    extImgCi.sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO;
    extImgCi.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;

    VkExternalFormatANDROID extFmt{};
    extFmt.sType = VK_STRUCTURE_TYPE_EXTERNAL_FORMAT_ANDROID;
    extFmt.externalFormat = fmtProps.externalFormat;
    if (fmtProps.format == VK_FORMAT_UNDEFINED) {
        extImgCi.pNext = &extFmt;
    }

    VkImageCreateInfo imgCi{};
    imgCi.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imgCi.pNext = &extImgCi;
    imgCi.imageType = VK_IMAGE_TYPE_2D;
    imgCi.format = (fmtProps.format != VK_FORMAT_UNDEFINED) ? fmtProps.format : VK_FORMAT_R8G8B8A8_UNORM;
    imgCi.extent = {desc.width, desc.height, 1};
    imgCi.mipLevels = 1;
    imgCi.arrayLayers = 1;
    imgCi.samples = VK_SAMPLE_COUNT_1_BIT;
    imgCi.tiling = VK_IMAGE_TILING_OPTIMAL;
    imgCi.usage = VK_IMAGE_USAGE_SAMPLED_BIT;
    imgCi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imgCi.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    if (vkCreateImage(device_, &imgCi, nullptr, &slot.image) != VK_SUCCESS) {
        LOGE("vkCreateImage for AHB failed");
        return false;
    }

    VkImportAndroidHardwareBufferInfoANDROID importInfo{};
    importInfo.sType = VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID;
    importInfo.buffer = buffer;

    VkMemoryDedicatedAllocateInfo dedAlloc{};
    dedAlloc.sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO;
    dedAlloc.pNext = &importInfo;
    dedAlloc.image = slot.image;

    VkMemoryAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.pNext = &dedAlloc;
    allocInfo.allocationSize = ahbProps.allocationSize;
    allocInfo.memoryTypeIndex = findMemoryType(ahbProps.memoryTypeBits, 0);

    if (vkAllocateMemory(device_, &allocInfo, nullptr, &slot.memory) != VK_SUCCESS) {
        LOGE("vkAllocateMemory for AHB failed");
        releaseAhbSlot(slot);
        return false;
    }

    if (vkBindImageMemory(device_, slot.image, slot.memory, 0) != VK_SUCCESS) {
        LOGE("vkBindImageMemory for AHB failed");
        releaseAhbSlot(slot);
        return false;
    }

    VkImageViewCreateInfo ivCi{};
    ivCi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivCi.image = slot.image;
    ivCi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivCi.format = imgCi.format;
    ivCi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

    if (vkCreateImageView(device_, &ivCi, nullptr, &slot.view) != VK_SUCCESS) {
        LOGE("vkCreateImageView for AHB failed");
        releaseAhbSlot(slot);
        return false;
    }

    AHardwareBuffer_acquire(buffer);
    slot.ahb = buffer;
    slot.width = desc.width;
    slot.height = desc.height;
    slot.timestampNs = timestampNs;
    slot.valid = true;
    slot.acquiredFromForeign = false;
    return true;
}

void VulkanEngine::clearFrames() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        fenceSubmitted_ = false;
    }
    for (auto& slot : ahbCache_) {
        releaseAhbSlot(slot);
    }
    prevSlot_ = -1;
    currSlot_ = -1;
    motionDirty_ = false;
}

bool VulkanEngine::submitHardwareBuffer(AHardwareBuffer* buffer, int64_t timestampNs) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_ || !buffer) return false;

    // 1. Fast path: O(1) lookup in cached AHB pool (ZERO Vulkan allocations per frame!)
    int foundIdx = -1;
    for (int i = 0; i < kMaxCachedAhbs; ++i) {
        if (ahbCache_[i].valid && ahbCache_[i].ahb == buffer) {
            foundIdx = i;
            break;
        }
    }

    if (foundIdx >= 0) {
        ahbCache_[foundIdx].timestampNs = timestampNs;
        ahbCache_[foundIdx].acquiredFromForeign = false;
        prevSlot_ = (currSlot_ >= 0) ? currSlot_ : foundIdx;
        currSlot_ = foundIdx;
        motionDirty_ = true;
        return true;
    }

    // 2. Cold path (only runs ~4 times on startup/rotation): find free slot or evict oldest unused
    int targetIdx = -1;
    for (int i = 0; i < kMaxCachedAhbs; ++i) {
        if (!ahbCache_[i].valid) {
            targetIdx = i;
            break;
        }
    }
    if (targetIdx < 0) {
        if (fenceSubmitted_) {
            vkWaitForFences(device_, 1, &renderFence_, VK_TRUE, UINT64_MAX);
            fenceSubmitted_ = false;
        }
        for (int i = 0; i < kMaxCachedAhbs; ++i) {
            if (i != currSlot_ && i != prevSlot_) {
                targetIdx = i;
                break;
            }
        }
        if (targetIdx < 0) targetIdx = 0;
    }

    if (!importAhbToSlot(buffer, timestampNs, ahbCache_[targetIdx])) {
        return false;
    }
    prevSlot_ = (currSlot_ >= 0) ? currSlot_ : targetIdx;
    currSlot_ = targetIdx;
    motionDirty_ = true;
    return true;
}

void VulkanEngine::setHudRects(const float* flatRects, int count) {
    std::lock_guard<std::mutex> lock(mutex_);
    int clamped = std::clamp(count, 0, 16);
    hudCpu_.count = static_cast<uint32_t>(clamped);
    for (int i = 0; i < clamped; ++i) {
        hudCpu_.rects[i][0] = flatRects[i * 4 + 0];
        hudCpu_.rects[i][1] = flatRects[i * 4 + 1];
        hudCpu_.rects[i][2] = flatRects[i * 4 + 2];
        hudCpu_.rects[i][3] = flatRects[i * 4 + 3];
    }
    if (hudMapped_) {
        std::memcpy(hudMapped_, &hudCpu_, sizeof(HudBlockGpu));
    }
}

bool VulkanEngine::renderFrame(float alpha, int mode) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!initialized_ || swapchain_ == VK_NULL_HANDLE || currSlot_ < 0 || !ahbCache_[currSlot_].valid) {
        return false;
    }

    ImportedAhbFrame& curr = ahbCache_[currSlot_];
    ImportedAhbFrame& prev = (prevSlot_ >= 0 && ahbCache_[prevSlot_].valid) ? ahbCache_[prevSlot_] : curr;
    const bool sameDims = (prev.width == curr.width && prev.height == curr.height);

    if (fenceSubmitted_) {
        vkWaitForFences(device_, 1, &renderFence_, VK_TRUE, UINT64_MAX);
        fenceSubmitted_ = false;
    }

    uint32_t imgIndex = 0;
    VkResult acq = vkAcquireNextImageKHR(device_, swapchain_, 16000000ULL, imageAvailableSem_, VK_NULL_HANDLE, &imgIndex);
    if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
        if (window_) {
            vkDeviceWaitIdle(device_);
            destroySwapchain();
            createSwapchain(window_, ANativeWindow_getWidth(window_), ANativeWindow_getHeight(window_));
            createGraphicsPipeline();
        }
        return false;
    }
    if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) {
        return false;
    }

    // Update descriptors to point to prev & curr zero-copy AHB images
    VkDescriptorImageInfo prevImg{linearSampler_, prev.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkDescriptorImageInfo currImg{linearSampler_, curr.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};

    VkWriteDescriptorSet writes[2]{};
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = descriptorSet_;
    writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[0].pImageInfo = &prevImg;

    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = descriptorSet_;
    writes[1].dstBinding = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[1].pImageInfo = &currImg;
    vkUpdateDescriptorSets(device_, 2, writes, 0, nullptr);

    vkResetCommandBuffer(commandBuffer_, 0);

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(commandBuffer_, &beginInfo);

    // Transition each newly imported AHB ONCE from GENERAL (FOREIGN -> graphics queue)
    // to preserve Adreno UBWC compressed contents (never use UNDEFINED on imported AHBs!)
    VkImageMemoryBarrier barriers[2]{};
    int barrierCount = 0;
    auto maybeAcquireAhb = [&](ImportedAhbFrame& slot) {
        if (slot.acquiredFromForeign) return;
        auto& b = barriers[barrierCount++];
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        b.srcQueueFamilyIndex = hasForeignQueueExt_ ? VK_QUEUE_FAMILY_FOREIGN_EXT : VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = hasForeignQueueExt_ ? queueFamilyIndex_ : VK_QUEUE_FAMILY_IGNORED;
        b.image = slot.image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        b.srcAccessMask = 0;
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        slot.acquiredFromForeign = true;
    };
    maybeAcquireAhb(curr);
    if (prev.image != curr.image) maybeAcquireAhb(prev);

    if (barrierCount > 0) {
        vkCmdPipelineBarrier(
            commandBuffer_,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            0, 0, nullptr, 0, nullptr, barrierCount, barriers);
    }

    // 1. Run 160p planar motion & scene-cut estimation once per new captured frame pair
    if (motionDirty_ && mode != 0 && prev.image != curr.image && sameDims) {
        vkCmdBindPipeline(commandBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE, computePipeline_);
        vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_COMPUTE,
                                computePipelineLayout_, 0, 1, &descriptorSet_, 0, nullptr);

        MotionPushConstants mpc{};
        mpc.hudCount = std::min(hudCpu_.count, 5u);
        for (uint32_t i = 0; i < mpc.hudCount; ++i) {
            std::memcpy(mpc.hudRects[i], hudCpu_.rects[i], sizeof(float) * 4);
        }
        mpc.sceneCutThreshold = 0.14f; // Tuned for replay / camera angle cut detection
        vkCmdPushConstants(commandBuffer_, computePipelineLayout_, VK_SHADER_STAGE_COMPUTE_BIT,
                           0, sizeof(MotionPushConstants), &mpc);

        vkCmdDispatch(commandBuffer_, 1, 1, 1);

        // Memory barrier: compute write -> fragment read of MotionState SSBO
        VkBufferMemoryBarrier ssboBarrier{};
        ssboBarrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        ssboBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        ssboBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        ssboBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        ssboBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        ssboBarrier.buffer = motionBuffer_;
        ssboBarrier.offset = 0;
        ssboBarrier.size = sizeof(MotionStateGpu);

        vkCmdPipelineBarrier(
            commandBuffer_,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            0, 0, nullptr, 1, &ssboBarrier, 0, nullptr);

        motionDirty_ = false;
    }

    // 2. Single-pass fullscreen Homography Warp + Static HUD Mask render pass
    VkRenderPassBeginInfo rpBi{};
    rpBi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpBi.renderPass = renderPass_;
    rpBi.framebuffer = framebuffers_[imgIndex];
    rpBi.renderArea = {{0, 0}, swapchainExtent_};
    vkCmdBeginRenderPass(commandBuffer_, &rpBi, VK_SUBPASS_CONTENTS_INLINE);

    vkCmdBindPipeline(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS, graphicsPipeline_);
    vkCmdBindDescriptorSets(commandBuffer_, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            graphicsPipelineLayout_, 0, 1, &descriptorSet_, 0, nullptr);

    WarpPushConstants wpc{alpha, mode};
    vkCmdPushConstants(commandBuffer_, graphicsPipelineLayout_, VK_SHADER_STAGE_FRAGMENT_BIT,
                       0, sizeof(WarpPushConstants), &wpc);

    vkCmdDraw(commandBuffer_, 3, 1, 0, 0);
    vkCmdEndRenderPass(commandBuffer_);
    vkEndCommandBuffer(commandBuffer_);

    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores = &imageAvailableSem_;
    submitInfo.pWaitDstStageMask = &waitStage;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer_;
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = &renderFinishedSem_;

    vkResetFences(device_, 1, &renderFence_);
    if (vkQueueSubmit(graphicsQueue_, 1, &submitInfo, renderFence_) != VK_SUCCESS) {
        return false;
    }
    fenceSubmitted_ = true;

    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = &renderFinishedSem_;
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = &swapchain_;
    presentInfo.pImageIndices = &imgIndex;
    VkResult pres = vkQueuePresentKHR(graphicsQueue_, &presentInfo);
    if (pres == VK_ERROR_OUT_OF_DATE_KHR && window_) {
        vkDeviceWaitIdle(device_);
        fenceSubmitted_ = false;
        destroySwapchain();
        createSwapchain(window_, ANativeWindow_getWidth(window_), ANativeWindow_getHeight(window_));
        createGraphicsPipeline();
    }

    return motionMapped_ && (motionMapped_->sceneCut != 0u);
}

float VulkanEngine::getLastMotionMagnitude() const {
    if (!motionMapped_) return 0.0f;
    return std::hypot(motionMapped_->flowX, motionMapped_->flowY);
}

} // namespace pitchframe
