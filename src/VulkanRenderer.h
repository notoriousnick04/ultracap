#pragma once

#include "Config.h"
#include "FramePool.h"
#include "Stats.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <vulkan/vulkan.h>

#include <cstdint>
#include <string>
#include <vector>

struct ImDrawData;

namespace ultracap {

class VulkanRenderer {
public:
    struct FrameResult {
        bool presented = false;
        bool consumedFrame = false;
        double renderMs = 0.0;
        double presentMs = 0.0;
        uint64_t intervalNs = 0;
    };

    ~VulkanRenderer();

    bool init(SDL_Window* window, FramePool& pool, const Config& config, std::string* error);
    bool reconfigure(const Config& config, FramePool& pool, std::string* error);
    void shutdown();

    FrameResult render(SDL_Window* window, FramePool& pool, Stats& stats,
                       const Config& config, ImDrawData* drawData, bool testPattern,
                       std::string* error);

    VkInstance instance() const { return m_instance; }
    VkPhysicalDevice physicalDevice() const { return m_physicalDevice; }
    VkDevice device() const { return m_device; }
    VkQueue queue() const { return m_queue; }
    uint32_t queueFamily() const { return m_queueFamily; }
    VkRenderPass renderPass() const { return m_renderPass; }
    VkDescriptorPool imguiDescriptorPool() const { return m_imguiPool; }
    uint32_t minImageCount() const { return m_imageCount; }
    bool ready() const { return m_ready; }

private:
    struct SwapchainEntry {
        VkImageView view = VK_NULL_HANDLE;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
    };

    struct FrameResource {
        VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        VkSemaphore imageAvailable = VK_NULL_HANDLE;
        VkSemaphore renderFinished = VK_NULL_HANDLE;
        uint32_t slotInFlight = FramePool::kInvalid;
    };

    bool createInstance(std::string* error);
    bool createSurface(SDL_Window* window, std::string* error);
    bool selectPhysicalDevice(std::string* error);
    bool createDevice(std::string* error);
    bool createSwapchain(SDL_Window* window, const Config& config, VkSwapchainKHR old,
                         std::string* error);
    void destroySwapchain();
    bool createRenderPass(std::string* error);
    bool createFrameResources(std::string* error);
    bool createPipelines(std::string* error);
    bool createPatternPipeline(std::string* error);
    bool createDescriptors(std::string* error);
    bool createVideoResources(const Config& config, FramePool& pool, std::string* error);
    void destroyVideoResources();

    VkShaderModule createShaderModule(const uint8_t* data, size_t size) const;
    uint32_t findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags properties) const;
    VkSurfaceFormatKHR chooseSurfaceFormat(const Config& config) const;
    VkPresentModeKHR choosePresentMode(const Config& config) const;
    void recordCompute(VkCommandBuffer commandBuffer, FramePool& pool, uint32_t slot,
                       const Config& config);
    void recordPresent(VkCommandBuffer commandBuffer, uint32_t imageIndex,
                       VkExtent2D extent, uint32_t width, uint32_t height,
                       ImDrawData* drawData, bool testPattern);
    bool recreateSwapchain(SDL_Window* window, const Config& config, std::string* error);

    VkInstance m_instance = VK_NULL_HANDLE;
    VkSurfaceKHR m_surface = VK_NULL_HANDLE;
    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_queue = VK_NULL_HANDLE;
    uint32_t m_queueFamily = 0;

    VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
    VkFormat m_swapchainFormat = VK_FORMAT_B8G8R8A8_UNORM;
    VkExtent2D m_extent{1, 1};
    std::vector<SwapchainEntry> m_swapchainEntries;
    uint32_t m_imageCount = 2;

    VkRenderPass m_renderPass = VK_NULL_HANDLE;
    VkCommandPool m_commandPool = VK_NULL_HANDLE;
    std::vector<FrameResource> m_frames;
    uint32_t m_frameIndex = 0;

    VkDescriptorPool m_appPool = VK_NULL_HANDLE;
    VkDescriptorPool m_imguiPool = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_computeLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_blitLayout = VK_NULL_HANDLE;
    VkDescriptorSet m_computeSet = VK_NULL_HANDLE;
    VkDescriptorSet m_blitSet = VK_NULL_HANDLE;
    VkPipelineLayout m_computePipelineLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_blitPipelineLayout = VK_NULL_HANDLE;
    VkPipelineLayout m_patternPipelineLayout = VK_NULL_HANDLE;
    VkPipeline m_computePipeline = VK_NULL_HANDLE;
    VkPipeline m_blitPipeline = VK_NULL_HANDLE;
    VkPipeline m_patternPipeline = VK_NULL_HANDLE;
    VkSampler m_sampler = VK_NULL_HANDLE;

    VkBuffer m_stagingBuffer = VK_NULL_HANDLE;
    VkDeviceMemory m_stagingMemory = VK_NULL_HANDLE;
    std::byte* m_mapped = nullptr;
    uint32_t m_slotBytes = 0;
    VkDeviceSize m_storageAlignment = 256;

    VkImage m_offscreenImage = VK_NULL_HANDLE;
    VkDeviceMemory m_offscreenMemory = VK_NULL_HANDLE;
    VkImageView m_offscreenView = VK_NULL_HANDLE;
    VkImageLayout m_offscreenLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    uint32_t m_videoWidth = 0;
    uint32_t m_videoHeight = 0;
    bool m_videoReady = false;

    uint64_t m_startNs = 0;
    uint64_t m_lastPresentNs = 0;
    bool m_ready = false;
};

} // namespace ultracap
