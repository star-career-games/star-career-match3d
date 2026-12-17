#pragma once

#include <android/asset_manager.h>
#include <android/hardware_buffer.h>
#include <android/native_window.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>

#include <array>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

#include "rife_backend.h"

namespace pitchframe {

struct alignas(16) MotionStateGpu {
    float flowX;
    float flowY;
    float meanAbsDiff;
    uint32_t sceneCut;
    uint32_t conflictTiles;
};

struct alignas(16) HudBlockGpu {
    float rects[16][4]; // x0, y0, x1, y1
    uint32_t count;
    uint32_t pad[3];
};

struct ImportedAhbFrame {
    AHardwareBuffer* ahb = nullptr;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkSamplerYcbcrConversion ycbcrConversion = VK_NULL_HANDLE;
    uint32_t width = 0;
    uint32_t height = 0;
    int64_t timestampNs = 0;
    bool valid = false;
    bool acquiredFromForeign = false;
};

class VulkanEngine {
public:
    explicit VulkanEngine(AAssetManager* assetManager);
    ~VulkanEngine();

    bool setOutputWindow(ANativeWindow* window, int width, int height);
    bool submitHardwareBuffer(AHardwareBuffer* buffer, int64_t timestampNs);
    void clearFrames();
    void setHudRects(const float* flatRects, int count);

    // Returns true if scene cut was detected on this rendered frame
    bool renderFrame(float alpha, int mode);
    float getLastMotionMagnitude() const;

private:
    bool initVulkanCore();
    bool createBuffersAndSamplers();
    bool createDescriptorLayoutsAndPool();
    bool createComputePipeline();
    bool createSwapchain(ANativeWindow* window, int width, int height);
    void destroySwapchain();
    bool createGraphicsPipeline();

    bool importAhbToSlot(AHardwareBuffer* buffer, int64_t timestampNs, ImportedAhbFrame& slot);
    void releaseAhbSlot(ImportedAhbFrame& slot);

    std::vector<uint32_t> loadSpirvAsset(const char* assetPath);
    VkShaderModule createShaderModule(const std::vector<uint32_t>& code);
    uint32_t findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags props);

    AAssetManager* assetManager_ = nullptr;
    mutable std::mutex mutex_;

    // Vulkan core
    VkInstance instance_ = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue graphicsQueue_ = VK_NULL_HANDLE;
    uint32_t queueFamilyIndex_ = 0;
    VkCommandPool commandPool_ = VK_NULL_HANDLE;
    VkCommandBuffer commandBuffer_ = VK_NULL_HANDLE;
    VkFence renderFence_ = VK_NULL_HANDLE;
    VkSemaphore imageAvailableSem_ = VK_NULL_HANDLE;
    VkSemaphore renderFinishedSem_ = VK_NULL_HANDLE;

    // Extension function pointer for AHardwareBuffer import
    PFN_vkGetAndroidHardwareBufferPropertiesANDROID fpGetAhbProps_ = nullptr;

    // Swapchain & output window
    ANativeWindow* window_ = nullptr;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    VkFormat swapchainFormat_ = VK_FORMAT_R8G8B8A8_UNORM;
    VkExtent2D swapchainExtent_{0, 0};
    VkRenderPass renderPass_ = VK_NULL_HANDLE;
    std::vector<VkImage> swapchainImages_;
    std::vector<VkImageView> swapchainViews_;
    std::vector<VkFramebuffer> framebuffers_;

    // Pipelines & descriptors
    VkSampler linearSampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptorSetLayout_ = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
    VkDescriptorSet descriptorSet_ = VK_NULL_HANDLE;

    VkPipelineLayout computePipelineLayout_ = VK_NULL_HANDLE;
    VkPipeline computePipeline_ = VK_NULL_HANDLE;

    VkPipelineLayout graphicsPipelineLayout_ = VK_NULL_HANDLE;
    VkPipeline graphicsPipeline_ = VK_NULL_HANDLE;

    // GPU buffers (host-visible coherent for zero-stall updates/inspection)
    VkBuffer motionBuffer_ = VK_NULL_HANDLE;
    VkDeviceMemory motionMemory_ = VK_NULL_HANDLE;
    MotionStateGpu* motionMapped_ = nullptr;

    VkBuffer hudBuffer_ = VK_NULL_HANDLE;
    VkDeviceMemory hudMemory_ = VK_NULL_HANDLE;
    HudBlockGpu* hudMapped_ = nullptr;
    HudBlockGpu hudCpu_{};

    // Zero-copy cached AHardwareBuffer pool (ImageReader cycles ~4 buffers -> ZERO vkAllocateMemory per frame!)
    static constexpr int kMaxCachedAhbs = 8;
    std::array<ImportedAhbFrame, kMaxCachedAhbs> ahbCache_{};
    int prevSlot_ = -1;
    int currSlot_ = -1;
    bool initialized_ = false;
    bool motionDirty_ = false;
    bool hasForeignQueueExt_ = false;
    bool fenceSubmitted_ = false;

    // Step 5 optional RIFE lite backend hook
    std::unique_ptr<IRifeBackend> rifeBackend_;
};

} // namespace pitchframe
