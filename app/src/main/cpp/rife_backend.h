#pragma once

#include <vulkan/vulkan.h>
#include <cstdint>

namespace pitchframe {

struct TileConflictRegion {
    float x0, y0, x1, y1; // Normalized UV bounds of a high-residual tile or Ball ROI
    float priority;
};

/**
 * Step 5 Extension Interface: Tiled RIFE Lite (ncnn / Vulkan) Backend.
 *
 * Architectural contract (locked):
 * - Runs ONLY on conflicted tiles (max 20-40% of screen area) + mandatory Ball ROI.
 * - Uses 480p-540p lite IFNet weights on the shared Adreno single compute queue.
 * - Must stay within remaining GPU budget; if frame time > 16ms, VulkanEngine falls back to Warp-only.
 */
class IRifeBackend {
public:
    virtual ~IRifeBackend() = default;

    virtual bool initialize(VkDevice device, VkPhysicalDevice physicalDevice, uint32_t queueFamilyIndex) = 0;

    virtual void refineConflictTiles(
        VkCommandBuffer cmd,
        VkImageView prevFrame,
        VkImageView currFrame,
        VkImageView warpedOutput,
        const TileConflictRegion* regions,
        uint32_t regionCount,
        float alpha) = 0;
};

} // namespace pitchframe
