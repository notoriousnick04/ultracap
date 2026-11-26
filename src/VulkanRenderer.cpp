#include "VulkanRenderer.h"

#include "imgui.h"
#include "imgui_impl_vulkan.h"
#include "blit_frag_spv.h"
#include "blit_vert_spv.h"
#include "pattern_frag_spv.h"
#include "yuv_to_rgb_spv.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <limits>

namespace ultracap {
namespace {

constexpr uint32_t kMaxFrames = 4;

uint64_t nowNs() {
    return static_cast<uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
}

uint32_t alignUp(uint32_t value, uint32_t alignment) {
    return (value + alignment - 1) / alignment * alignment;
}

bool hasExtension(const std::vector<VkExtensionProperties>& extensions, const char* name) {
    return std::any_of(extensions.begin(), extensions.end(), [name](const auto& extension) {
        return std::strcmp(extension.extensionName, name) == 0;
    });
}

} // namespace

VulkanRenderer::~VulkanRenderer() {
    shutdown();
}

bool VulkanRenderer::init(SDL_Window* window, FramePool& pool, const Config& config,
                          std::string* error) {
    if (!createInstance(error)) return false;
    if (!createSurface(window, error)) return false;
    if (!selectPhysicalDevice(error)) return false;
    if (!createDevice(error)) return false;
    if (!createRenderPass(error)) return false;
    if (!createSwapchain(window, config, VK_NULL_HANDLE, error)) return false;
    if (!createFrameResources(error)) return false;
    if (!createDescriptors(error)) return false;
    if (!createPipelines(error)) return false;
    if (!createPatternPipeline(error)) return false;
    if (!reconfigure(config, pool, error)) return false;

    m_startNs = nowNs();
    m_ready = true;
    return true;
}

bool VulkanRenderer::createInstance(std::string* error) {
    uint32_t extensionCount = 0;
    const char* const* sdlExtensions = SDL_Vulkan_GetInstanceExtensions(&extensionCount);
    if (!sdlExtensions || extensionCount == 0) {
        if (error) *error = std::string("SDL_Vulkan_GetInstanceExtensions: ") + SDL_GetError();
        return false;
    }

    VkApplicationInfo application{};
    application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    application.pApplicationName = "ultracap";
    application.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
    application.pEngineName = "ultracap";
    application.engineVersion = VK_MAKE_VERSION(1, 0, 0);
    application.apiVersion = VK_API_VERSION_1_3;

    VkInstanceCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    createInfo.pApplicationInfo = &application;
    createInfo.enabledExtensionCount = extensionCount;
    createInfo.ppEnabledExtensionNames = sdlExtensions;

    const VkResult result = vkCreateInstance(&createInfo, nullptr, &m_instance);
    if (result != VK_SUCCESS) {
        if (error) *error = "vkCreateInstance failed: " + std::to_string(result);
        return false;
    }
    return true;
}

bool VulkanRenderer::createSurface(SDL_Window* window, std::string* error) {
    if (!SDL_Vulkan_CreateSurface(window, m_instance, nullptr, &m_surface)) {
        if (error) *error = std::string("SDL_Vulkan_CreateSurface: ") + SDL_GetError();
        return false;
    }
    return true;
}

bool VulkanRenderer::selectPhysicalDevice(std::string* error) {
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(m_instance, &count, nullptr);
    if (count == 0) {
        if (error) *error = "No Vulkan-capable GPU found";
        return false;
    }

    std::vector<VkPhysicalDevice> devices(count);
    vkEnumeratePhysicalDevices(m_instance, &count, devices.data());

    int bestScore = -1;
    for (const auto device : devices) {
        uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(device, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(device, &familyCount, families.data());

        bool foundFamily = false;
        for (uint32_t i = 0; i < familyCount; ++i) {
            const auto flags = families[i].queueFlags;
            if ((flags & VK_QUEUE_GRAPHICS_BIT) && (flags & VK_QUEUE_COMPUTE_BIT) &&
                SDL_Vulkan_GetPresentationSupport(m_instance, device, i)) {
                m_queueFamily = i;
                foundFamily = true;
                break;
            }
        }
        if (!foundFamily) continue;

        uint32_t extensionCount = 0;
        vkEnumerateDeviceExtensionProperties(device, nullptr, &extensionCount, nullptr);
        std::vector<VkExtensionProperties> extensions(extensionCount);
        vkEnumerateDeviceExtensionProperties(device, nullptr, &extensionCount, extensions.data());
        if (!hasExtension(extensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) continue;

        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(device, &properties);
        int score = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 1000 :
                    properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 500 : 100;
        if (score > bestScore) {
            bestScore = score;
            m_physicalDevice = device;
        }
    }

    if (!m_physicalDevice) {
        if (error) *error = "No GPU supports graphics, compute and presentation";
        return false;
    }

    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(m_physicalDevice, &properties);
    m_storageAlignment = std::max<uint32_t>(
        256, properties.limits.minStorageBufferOffsetAlignment);
    return true;
}

bool VulkanRenderer::createDevice(std::string* error) {
    uint32_t extensionCount = 0;
    vkEnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &extensionCount, nullptr);
    std::vector<VkExtensionProperties> extensions(extensionCount);
    vkEnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &extensionCount, extensions.data());

    std::vector<const char*> enabled{VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    if (hasExtension(extensions, "VK_KHR_portability_subset")) {
        enabled.push_back("VK_KHR_portability_subset");
    }

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{};
    queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueInfo.queueFamilyIndex = m_queueFamily;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;

    VkDeviceCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    createInfo.queueCreateInfoCount = 1;
    createInfo.pQueueCreateInfos = &queueInfo;
    createInfo.enabledExtensionCount = static_cast<uint32_t>(enabled.size());
    createInfo.ppEnabledExtensionNames = enabled.data();

    const VkResult result = vkCreateDevice(m_physicalDevice, &createInfo, nullptr, &m_device);
    if (result != VK_SUCCESS) {
        if (error) *error = "vkCreateDevice failed: " + std::to_string(result);
        return false;
    }
    vkGetDeviceQueue(m_device, m_queueFamily, 0, &m_queue);
    return true;
}

VkSurfaceFormatKHR VulkanRenderer::chooseSurfaceFormat(const Config&) const {
    uint32_t count = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(m_physicalDevice, m_surface, &count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(m_physicalDevice, m_surface, &count, formats.data());

    for (const auto& format : formats) {
        if (format.format == VK_FORMAT_B8G8R8A8_UNORM &&
            format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            return format;
        }
    }
    for (const auto& format : formats) {
        if (format.format == VK_FORMAT_R8G8B8A8_UNORM) {
            return format;
        }
    }
    return formats.empty() ? VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_UNORM,
                                                VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}
                           : formats.front();
}

VkPresentModeKHR VulkanRenderer::choosePresentMode(const Config& config) const {
    uint32_t count = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(m_physicalDevice, m_surface, &count, nullptr);
    std::vector<VkPresentModeKHR> modes(count);
    vkGetPhysicalDeviceSurfacePresentModesKHR(m_physicalDevice, m_surface, &count, modes.data());

    auto available = [&](VkPresentModeKHR mode) {
        return std::find(modes.begin(), modes.end(), mode) != modes.end();
    };

    if (config.presentMode == 1 && available(VK_PRESENT_MODE_IMMEDIATE_KHR))
        return VK_PRESENT_MODE_IMMEDIATE_KHR;
    if (config.presentMode == 2 && available(VK_PRESENT_MODE_MAILBOX_KHR))
        return VK_PRESENT_MODE_MAILBOX_KHR;
    if (config.presentMode == 3 && available(VK_PRESENT_MODE_FIFO_KHR))
        return VK_PRESENT_MODE_FIFO_KHR;

    if (available(VK_PRESENT_MODE_IMMEDIATE_KHR)) return VK_PRESENT_MODE_IMMEDIATE_KHR;
    if (available(VK_PRESENT_MODE_MAILBOX_KHR)) return VK_PRESENT_MODE_MAILBOX_KHR;
    return VK_PRESENT_MODE_FIFO_KHR;
}

bool VulkanRenderer::createSwapchain(SDL_Window* window, const Config& config,
                                     VkSwapchainKHR old, std::string* error) {
    VkSurfaceCapabilitiesKHR capabilities{};
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_physicalDevice, m_surface, &capabilities);

    uint32_t imageCount = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount > 0 && imageCount > capabilities.maxImageCount) {
        imageCount = capabilities.maxImageCount;
    }

    const auto format = chooseSurfaceFormat(config);
    const auto presentMode = choosePresentMode(config);

    VkExtent2D extent = capabilities.currentExtent;
    if (extent.width == std::numeric_limits<uint32_t>::max()) {
        int width = 1;
        int height = 1;
        SDL_GetWindowSize(window, &width, &height);
        extent.width = std::clamp(static_cast<uint32_t>(width),
                                  capabilities.minImageExtent.width,
                                  capabilities.maxImageExtent.width);
        extent.height = std::clamp(static_cast<uint32_t>(height),
                                   capabilities.minImageExtent.height,
                                   capabilities.maxImageExtent.height);
    }

    VkSwapchainCreateInfoKHR createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    createInfo.surface = m_surface;
    createInfo.minImageCount = imageCount;
    createInfo.imageFormat = format.format;
    createInfo.imageColorSpace = format.colorSpace;
    createInfo.imageExtent = extent;
    createInfo.imageArrayLayers = 1;
    createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    createInfo.preTransform = capabilities.currentTransform;
    createInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    createInfo.presentMode = presentMode;
    createInfo.clipped = VK_TRUE;
    createInfo.oldSwapchain = old;

    const VkResult result = vkCreateSwapchainKHR(m_device, &createInfo, nullptr, &m_swapchain);
    if (result != VK_SUCCESS) {
        if (error) *error = "vkCreateSwapchainKHR failed: " + std::to_string(result);
        return false;
    }

    vkGetSwapchainImagesKHR(m_device, m_swapchain, &imageCount, nullptr);
    std::vector<VkImage> images(imageCount);
    vkGetSwapchainImagesKHR(m_device, m_swapchain, &imageCount, images.data());

    m_swapchainFormat = format.format;
    m_extent = extent;
    m_imageCount = imageCount;
    m_swapchainEntries.resize(imageCount);

    for (uint32_t i = 0; i < imageCount; ++i) {
        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = images[i];
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = m_swapchainFormat;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.layerCount = 1;
        if (vkCreateImageView(m_device, &viewInfo, nullptr, &m_swapchainEntries[i].view) != VK_SUCCESS) {
            if (error) *error = "Failed to create swapchain image view";
            return false;
        }

        VkFramebufferCreateInfo framebufferInfo{};
        framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        framebufferInfo.renderPass = m_renderPass;
        framebufferInfo.attachmentCount = 1;
        framebufferInfo.pAttachments = &m_swapchainEntries[i].view;
        framebufferInfo.width = extent.width;
        framebufferInfo.height = extent.height;
        framebufferInfo.layers = 1;
        if (vkCreateFramebuffer(m_device, &framebufferInfo, nullptr,
                                &m_swapchainEntries[i].framebuffer) != VK_SUCCESS) {
            if (error) *error = "Failed to create framebuffer";
            return false;
        }
    }
    return true;
}

void VulkanRenderer::destroySwapchain() {
    for (auto& entry : m_swapchainEntries) {
        if (entry.framebuffer) vkDestroyFramebuffer(m_device, entry.framebuffer, nullptr);
        if (entry.view) vkDestroyImageView(m_device, entry.view, nullptr);
    }
    m_swapchainEntries.clear();
    if (m_swapchain) {
        vkDestroySwapchainKHR(m_device, m_swapchain, nullptr);
        m_swapchain = VK_NULL_HANDLE;
    }
}

bool VulkanRenderer::createRenderPass(std::string* error) {
    m_swapchainFormat = chooseSurfaceFormat(Config{}).format;
    VkAttachmentDescription attachment{};
    attachment.format = m_swapchainFormat;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    VkAttachmentReference reference{};
    reference.attachment = 0;
    reference.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &reference;

    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.srcAccessMask = 0;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    createInfo.attachmentCount = 1;
    createInfo.pAttachments = &attachment;
    createInfo.subpassCount = 1;
    createInfo.pSubpasses = &subpass;
    createInfo.dependencyCount = 1;
    createInfo.pDependencies = &dependency;

    const VkResult result = vkCreateRenderPass(m_device, &createInfo, nullptr, &m_renderPass);
    if (result != VK_SUCCESS) {
        if (error) *error = "vkCreateRenderPass failed: " + std::to_string(result);
        return false;
    }
    return true;
}

bool VulkanRenderer::createFrameResources(std::string* error) {
    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = m_queueFamily;
    if (vkCreateCommandPool(m_device, &poolInfo, nullptr, &m_commandPool) != VK_SUCCESS) {
        if (error) *error = "Failed to create command pool";
        return false;
    }

    m_frames.resize(kMaxFrames);
    std::vector<VkCommandBuffer> commandBuffers(kMaxFrames);
    VkCommandBufferAllocateInfo allocateInfo{};
    allocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocateInfo.commandPool = m_commandPool;
    allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocateInfo.commandBufferCount = kMaxFrames;
    if (vkAllocateCommandBuffers(m_device, &allocateInfo, commandBuffers.data()) != VK_SUCCESS) {
        if (error) *error = "Failed to allocate command buffers";
        return false;
    }
    for (uint32_t i = 0; i < kMaxFrames; ++i) {
        m_frames[i].commandBuffer = commandBuffers[i];
    }

    for (auto& frame : m_frames) {
        VkFenceCreateInfo fenceInfo{};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (vkCreateFence(m_device, &fenceInfo, nullptr, &frame.fence) != VK_SUCCESS) {
            if (error) *error = "Failed to create fence";
            return false;
        }
        VkSemaphoreCreateInfo semaphoreInfo{};
        semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        if (vkCreateSemaphore(m_device, &semaphoreInfo, nullptr, &frame.imageAvailable) != VK_SUCCESS ||
            vkCreateSemaphore(m_device, &semaphoreInfo, nullptr, &frame.renderFinished) != VK_SUCCESS) {
            if (error) *error = "Failed to create semaphores";
            return false;
        }
    }
    return true;
}

VkShaderModule VulkanRenderer::createShaderModule(const uint8_t* data, size_t size) const {
    VkShaderModuleCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    createInfo.codeSize = size;
    createInfo.pCode = reinterpret_cast<const uint32_t*>(data);
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(m_device, &createInfo, nullptr, &module) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return module;
}

bool VulkanRenderer::createDescriptors(std::string* error) {
    VkDescriptorPoolSize sizes[] = {
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 1},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1},
    };
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets = 2;
    poolInfo.poolSizeCount = 3;
    poolInfo.pPoolSizes = sizes;
    if (vkCreateDescriptorPool(m_device, &poolInfo, nullptr, &m_appPool) != VK_SUCCESS) {
        if (error) *error = "Failed to create descriptor pool";
        return false;
    }

    VkDescriptorPoolSize imguiSizes[] = {
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 64},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 64},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 16},
    };
    VkDescriptorPoolCreateInfo imguiInfo{};
    imguiInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    imguiInfo.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    imguiInfo.maxSets = 64;
    imguiInfo.poolSizeCount = 3;
    imguiInfo.pPoolSizes = imguiSizes;
    if (vkCreateDescriptorPool(m_device, &imguiInfo, nullptr, &m_imguiPool) != VK_SUCCESS) {
        if (error) *error = "Failed to create ImGui descriptor pool";
        return false;
    }

    VkDescriptorSetLayoutBinding computeBindings[2]{};
    computeBindings[0].binding = 0;
    computeBindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
    computeBindings[0].descriptorCount = 1;
    computeBindings[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    computeBindings[1].binding = 1;
    computeBindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    computeBindings[1].descriptorCount = 1;
    computeBindings[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;

    VkDescriptorSetLayoutCreateInfo computeLayoutInfo{};
    computeLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    computeLayoutInfo.bindingCount = 2;
    computeLayoutInfo.pBindings = computeBindings;
    if (vkCreateDescriptorSetLayout(m_device, &computeLayoutInfo, nullptr, &m_computeLayout) != VK_SUCCESS) {
        if (error) *error = "Failed to create compute descriptor layout";
        return false;
    }

    VkDescriptorSetLayoutBinding blitBinding{};
    blitBinding.binding = 0;
    blitBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    blitBinding.descriptorCount = 1;
    blitBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo blitLayoutInfo{};
    blitLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    blitLayoutInfo.bindingCount = 1;
    blitLayoutInfo.pBindings = &blitBinding;
    if (vkCreateDescriptorSetLayout(m_device, &blitLayoutInfo, nullptr, &m_blitLayout) != VK_SUCCESS) {
        if (error) *error = "Failed to create blit descriptor layout";
        return false;
    }

    VkDescriptorSetAllocateInfo allocateInfo{};
    allocateInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocateInfo.descriptorPool = m_appPool;
    allocateInfo.descriptorSetCount = 1;
    allocateInfo.pSetLayouts = &m_computeLayout;
    if (vkAllocateDescriptorSets(m_device, &allocateInfo, &m_computeSet) != VK_SUCCESS) {
        if (error) *error = "Failed to allocate compute descriptor set";
        return false;
    }
    allocateInfo.pSetLayouts = &m_blitLayout;
    if (vkAllocateDescriptorSets(m_device, &allocateInfo, &m_blitSet) != VK_SUCCESS) {
        if (error) *error = "Failed to allocate blit descriptor set";
        return false;
    }

    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter = VK_FILTER_LINEAR;
    samplerInfo.minFilter = VK_FILTER_LINEAR;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
    samplerInfo.unnormalizedCoordinates = VK_FALSE;
    if (vkCreateSampler(m_device, &samplerInfo, nullptr, &m_sampler) != VK_SUCCESS) {
        if (error) *error = "Failed to create sampler";
        return false;
    }
    return true;
}

bool VulkanRenderer::createPipelines(std::string* error) {
    const auto computeModule = createShaderModule(yuv_to_rgb_spv, yuv_to_rgb_spv_size);
    const auto vertexModule = createShaderModule(blit_vert_spv, blit_vert_spv_size);
    const auto fragmentModule = createShaderModule(blit_frag_spv, blit_frag_spv_size);
    if (!computeModule || !vertexModule || !fragmentModule) {
        if (error) *error = "Failed to load compiled shaders";
        return false;
    }

    VkPushConstantRange computeRange{};
    computeRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    computeRange.size = 24;

    VkPipelineLayoutCreateInfo computeLayoutInfo{};
    computeLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    computeLayoutInfo.setLayoutCount = 1;
    computeLayoutInfo.pSetLayouts = &m_computeLayout;
    computeLayoutInfo.pushConstantRangeCount = 1;
    computeLayoutInfo.pPushConstantRanges = &computeRange;
    if (vkCreatePipelineLayout(m_device, &computeLayoutInfo, nullptr,
                               &m_computePipelineLayout) != VK_SUCCESS) {
        if (error) *error = "Failed to create compute pipeline layout";
        return false;
    }

    VkComputePipelineCreateInfo computeInfo{};
    computeInfo.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    computeInfo.layout = m_computePipelineLayout;
    computeInfo.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    computeInfo.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    computeInfo.stage.module = computeModule;
    computeInfo.stage.pName = "main";
    if (vkCreateComputePipelines(m_device, VK_NULL_HANDLE, 1, &computeInfo, nullptr,
                                 &m_computePipeline) != VK_SUCCESS) {
        if (error) *error = "Failed to create compute pipeline";
        return false;
    }

    VkPushConstantRange blitRange{};
    blitRange.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    blitRange.size = 16;
    VkPipelineLayoutCreateInfo blitLayoutInfo{};
    blitLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    blitLayoutInfo.setLayoutCount = 1;
    blitLayoutInfo.pSetLayouts = &m_blitLayout;
    blitLayoutInfo.pushConstantRangeCount = 1;
    blitLayoutInfo.pPushConstantRanges = &blitRange;
    if (vkCreatePipelineLayout(m_device, &blitLayoutInfo, nullptr,
                               &m_blitPipelineLayout) != VK_SUCCESS) {
        if (error) *error = "Failed to create blit pipeline layout";
        return false;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertexModule;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragmentModule;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterization{};
    rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterization.polygonMode = VK_POLYGON_MODE_FILL;
    rasterization.cullMode = VK_CULL_MODE_NONE;
    rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterization.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                     VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend.attachmentCount = 1;
    blend.pAttachments = &blendAttachment;

    VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = 2;
    dynamicState.pDynamicStates = dynamicStates;

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = stages;
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterization;
    pipelineInfo.pMultisampleState = &multisample;
    pipelineInfo.pColorBlendState = &blend;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = m_blitPipelineLayout;
    pipelineInfo.renderPass = m_renderPass;
    pipelineInfo.subpass = 0;

    const VkResult result = vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1,
                                                       &pipelineInfo, nullptr, &m_blitPipeline);
    vkDestroyShaderModule(m_device, computeModule, nullptr);
    vkDestroyShaderModule(m_device, vertexModule, nullptr);
    vkDestroyShaderModule(m_device, fragmentModule, nullptr);
    if (result != VK_SUCCESS) {
        if (error) *error = "Failed to create blit pipeline: " + std::to_string(result);
        return false;
    }
    return true;
}

bool VulkanRenderer::createPatternPipeline(std::string* error) {
    const auto fragmentModule = createShaderModule(pattern_frag_spv, pattern_frag_spv_size);
    const auto vertexModule = createShaderModule(blit_vert_spv, blit_vert_spv_size);
    if (!fragmentModule || !vertexModule) {
        if (error) *error = "Failed to load compiled test-pattern shaders";
        return false;
    }

    VkPushConstantRange range{};
    range.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    range.size = 20; // vec4 rect + float time
    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &range;
    if (vkCreatePipelineLayout(m_device, &layoutInfo, nullptr,
                               &m_patternPipelineLayout) != VK_SUCCESS) {
        if (error) *error = "Failed to create test-pattern pipeline layout";
        return false;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertexModule;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragmentModule;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterization{};
    rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterization.polygonMode = VK_POLYGON_MODE_FILL;
    rasterization.cullMode = VK_CULL_MODE_NONE;
    rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterization.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                     VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{};
    blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    blend.attachmentCount = 1;
    blend.pAttachments = &blendAttachment;

    VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = 2;
    dynamicState.pDynamicStates = dynamicStates;

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = stages;
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterization;
    pipelineInfo.pMultisampleState = &multisample;
    pipelineInfo.pColorBlendState = &blend;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = m_patternPipelineLayout;
    pipelineInfo.renderPass = m_renderPass;
    pipelineInfo.subpass = 0;

    const VkResult result = vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1,
                                                       &pipelineInfo, nullptr, &m_patternPipeline);
    vkDestroyShaderModule(m_device, fragmentModule, nullptr);
    vkDestroyShaderModule(m_device, vertexModule, nullptr);
    if (result != VK_SUCCESS) {
        if (error) *error = "Failed to create test-pattern pipeline: " + std::to_string(result);
        return false;
    }
    return true;
}

uint32_t VulkanRenderer::findMemoryType(uint32_t typeFilter,
                                        VkMemoryPropertyFlags properties) const {
    VkPhysicalDeviceMemoryProperties memory{};
    vkGetPhysicalDeviceMemoryProperties(m_physicalDevice, &memory);
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
        if ((typeFilter & (1u << i)) && (memory.memoryTypes[i].propertyFlags & properties) == properties) {
            return i;
        }
    }
    return std::numeric_limits<uint32_t>::max();
}

bool VulkanRenderer::createVideoResources(const Config& config, FramePool& pool,
                                          std::string* error) {
    m_videoReady = false;
    m_videoWidth = static_cast<uint32_t>(std::max(1, config.width));
    m_videoHeight = static_cast<uint32_t>(std::max(1, config.height));

    const uint64_t bytesPerFrame = static_cast<uint64_t>(m_videoWidth) * m_videoHeight * 3;
    m_slotBytes = alignUp(static_cast<uint32_t>(bytesPerFrame), m_storageAlignment);

    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = static_cast<VkDeviceSize>(m_slotBytes) * FramePool::kSlots;
    bufferInfo.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(m_device, &bufferInfo, nullptr, &m_stagingBuffer) != VK_SUCCESS) {
        if (error) *error = "Failed to create staging buffer";
        return false;
    }

    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(m_device, m_stagingBuffer, &requirements);
    constexpr auto hostFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                               VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    uint32_t memoryType = findMemoryType(requirements.memoryTypeBits,
                                         hostFlags | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (memoryType == std::numeric_limits<uint32_t>::max()) {
        memoryType = findMemoryType(requirements.memoryTypeBits, hostFlags);
    }
    if (memoryType == std::numeric_limits<uint32_t>::max()) {
        if (error) *error = "No host-visible memory for staging buffer";
        return false;
    }

    VkMemoryAllocateInfo allocateInfo{};
    allocateInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocateInfo.allocationSize = requirements.size;
    allocateInfo.memoryTypeIndex = memoryType;
    if (vkAllocateMemory(m_device, &allocateInfo, nullptr, &m_stagingMemory) != VK_SUCCESS) {
        if (error) *error = "Failed to allocate staging memory";
        return false;
    }
    vkBindBufferMemory(m_device, m_stagingBuffer, m_stagingMemory, 0);
    if (vkMapMemory(m_device, m_stagingMemory, 0, requirements.size, 0,
                    reinterpret_cast<void**>(&m_mapped)) != VK_SUCCESS) {
        if (error) *error = "Failed to map staging memory";
        return false;
    }

    VkImageCreateInfo imageInfo{};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
    imageInfo.extent = {m_videoWidth, m_videoHeight, 1};
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(m_device, &imageInfo, nullptr, &m_offscreenImage) != VK_SUCCESS) {
        if (error) *error = "Failed to create offscreen image";
        return false;
    }

    vkGetImageMemoryRequirements(m_device, m_offscreenImage, &requirements);
    memoryType = findMemoryType(requirements.memoryTypeBits,
                                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (memoryType == std::numeric_limits<uint32_t>::max()) {
        memoryType = findMemoryType(requirements.memoryTypeBits, 0);
    }
    allocateInfo.allocationSize = requirements.size;
    allocateInfo.memoryTypeIndex = memoryType;
    if (vkAllocateMemory(m_device, &allocateInfo, nullptr, &m_offscreenMemory) != VK_SUCCESS ||
        vkBindImageMemory(m_device, m_offscreenImage, m_offscreenMemory, 0) != VK_SUCCESS) {
        if (error) *error = "Failed to allocate offscreen image memory";
        return false;
    }

    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = m_offscreenImage;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
    viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    viewInfo.subresourceRange.levelCount = 1;
    viewInfo.subresourceRange.layerCount = 1;
    if (vkCreateImageView(m_device, &viewInfo, nullptr, &m_offscreenView) != VK_SUCCESS) {
        if (error) *error = "Failed to create offscreen image view";
        return false;
    }

    VkCommandBufferAllocateInfo allocateCommandInfo{};
    allocateCommandInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocateCommandInfo.commandPool = m_commandPool;
    allocateCommandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocateCommandInfo.commandBufferCount = 1;
    VkCommandBuffer command = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(m_device, &allocateCommandInfo, &command);

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(command, &beginInfo);
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask = 0;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.image = m_offscreenImage;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                         1, &barrier);
    vkEndCommandBuffer(command);
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    vkQueueSubmit(m_queue, 1, &submit, VK_NULL_HANDLE);
    vkDeviceWaitIdle(m_device);
    vkFreeCommandBuffers(m_device, m_commandPool, 1, &command);
    m_offscreenLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkDescriptorBufferInfo bufferDescription{m_stagingBuffer, 0, m_slotBytes};
    VkDescriptorImageInfo computeImage{VK_NULL_HANDLE, m_offscreenView, VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet writes[2]{};
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = m_computeSet;
    writes[0].dstBinding = 0;
    writes[0].descriptorCount = 1;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;
    writes[0].pBufferInfo = &bufferDescription;
    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = m_computeSet;
    writes[1].dstBinding = 1;
    writes[1].descriptorCount = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[1].pImageInfo = &computeImage;
    vkUpdateDescriptorSets(m_device, 2, writes, 0, nullptr);

    VkDescriptorImageInfo blitImage{m_sampler, m_offscreenView,
                                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet blitWrite{};
    blitWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    blitWrite.dstSet = m_blitSet;
    blitWrite.dstBinding = 0;
    blitWrite.descriptorCount = 1;
    blitWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    blitWrite.pImageInfo = &blitImage;
    vkUpdateDescriptorSets(m_device, 1, &blitWrite, 0, nullptr);

    pool.setBuffer(m_stagingBuffer, m_mapped, m_slotBytes);
    m_videoReady = true;
    return true;
}

void VulkanRenderer::destroyVideoResources() {
    vkDeviceWaitIdle(m_device);
    if (m_mapped) {
        vkUnmapMemory(m_device, m_stagingMemory);
        m_mapped = nullptr;
    }
    if (m_stagingBuffer) vkDestroyBuffer(m_device, m_stagingBuffer, nullptr);
    if (m_stagingMemory) vkFreeMemory(m_device, m_stagingMemory, nullptr);
    if (m_offscreenView) vkDestroyImageView(m_device, m_offscreenView, nullptr);
    if (m_offscreenImage) vkDestroyImage(m_device, m_offscreenImage, nullptr);
    if (m_offscreenMemory) vkFreeMemory(m_device, m_offscreenMemory, nullptr);
    m_stagingBuffer = VK_NULL_HANDLE;
    m_stagingMemory = VK_NULL_HANDLE;
    m_offscreenView = VK_NULL_HANDLE;
    m_offscreenImage = VK_NULL_HANDLE;
    m_offscreenMemory = VK_NULL_HANDLE;
    m_videoReady = false;
}

bool VulkanRenderer::reconfigure(const Config& config, FramePool& pool, std::string* error) {
    if (!m_device) {
        if (error) *error = "Renderer is not initialized";
        return false;
    }
    destroyVideoResources();
    for (auto& frame : m_frames) {
        frame.slotInFlight = FramePool::kInvalid;
    }
    return createVideoResources(config, pool, error);
}

void VulkanRenderer::recordCompute(VkCommandBuffer commandBuffer, FramePool& pool,
                                   uint32_t slot, const Config& config) {
    if (m_offscreenLayout != VK_IMAGE_LAYOUT_GENERAL) {
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
        barrier.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_GENERAL;
        barrier.image = m_offscreenImage;
        barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        barrier.subresourceRange.levelCount = 1;
        barrier.subresourceRange.layerCount = 1;
        vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                             1, &barrier);
        m_offscreenLayout = VK_IMAGE_LAYOUT_GENERAL;
    }

    VkBufferMemoryBarrier bufferBarrier{};
    bufferBarrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    bufferBarrier.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
    bufferBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    bufferBarrier.buffer = pool.buffer();
    bufferBarrier.offset = static_cast<VkDeviceSize>(slot) * m_slotBytes;
    bufferBarrier.size = m_slotBytes;
    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_HOST_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 1,
                         &bufferBarrier, 0, nullptr);

    const auto& meta = pool.meta(slot);
    const uint32_t width = meta.width > 0 ? meta.width : m_videoWidth;
    const uint32_t height = meta.height > 0 ? meta.height : m_videoHeight;

    struct PushConstants {
        uint32_t width;
        uint32_t height;
        uint32_t format;
        uint32_t range;
        uint32_t matrix;
        uint32_t padding;
    } push{
        width, height, meta.formatCode,
        static_cast<uint32_t>(config.colorRange), static_cast<uint32_t>(config.colorMatrix), 0,
    };

    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE, m_computePipeline);
    const uint32_t offset = slot * m_slotBytes;
    vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                            m_computePipelineLayout, 0, 1, &m_computeSet, 1, &offset);
    vkCmdPushConstants(commandBuffer, m_computePipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT,
                       0, sizeof(push), &push);
    vkCmdDispatch(commandBuffer, (width + 7) / 8, (height + 7) / 8, 1);

    VkImageMemoryBarrier imageBarrier{};
    imageBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    imageBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    imageBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    imageBarrier.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
    imageBarrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    imageBarrier.image = m_offscreenImage;
    imageBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    imageBarrier.subresourceRange.levelCount = 1;
    imageBarrier.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr,
                         1, &imageBarrier);
    m_offscreenLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}

void VulkanRenderer::recordPresent(VkCommandBuffer commandBuffer, uint32_t imageIndex,
                                   VkExtent2D extent, uint32_t width, uint32_t height,
                                   ImDrawData* drawData, bool testPattern) {
    VkViewport viewport{0.0f, 0.0f, static_cast<float>(extent.width),
                        static_cast<float>(extent.height), 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, extent};
    vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);

    VkRenderPassBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    beginInfo.renderPass = m_renderPass;
    beginInfo.framebuffer = m_swapchainEntries[imageIndex].framebuffer;
    beginInfo.renderArea.offset = {0, 0};
    beginInfo.renderArea.extent = extent;
    VkClearValue clear{};
    clear.color = {0.0f, 0.0f, 0.0f, 1.0f};
    beginInfo.clearValueCount = 1;
    beginInfo.pClearValues = &clear;

    vkCmdBeginRenderPass(commandBuffer, &beginInfo, VK_SUBPASS_CONTENTS_INLINE);

    if (testPattern) {
        struct PatternPush {
            float rect[4];
            float time;
        } push{{0.0f, 0.0f, 1.0f, 1.0f},
               static_cast<float>(nowNs() - m_startNs) / 1e9f};
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_patternPipeline);
        vkCmdPushConstants(commandBuffer, m_patternPipelineLayout,
                           VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);
        vkCmdDraw(commandBuffer, 3, 1, 0, 0);
    } else if (m_videoReady && width > 0 && height > 0) {
        const float videoAspect = static_cast<float>(width) / height;
        const float outputAspect = static_cast<float>(extent.width) / extent.height;
        float scaleX = 1.0f;
        float scaleY = 1.0f;
        if (videoAspect > outputAspect) {
            scaleY = outputAspect / videoAspect;
        } else {
            scaleX = videoAspect / outputAspect;
        }
        const float rect[4] = {(1.0f - scaleX) * 0.5f, (1.0f - scaleY) * 0.5f,
                               scaleX, scaleY};

        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_blitPipeline);
        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                m_blitPipelineLayout, 0, 1, &m_blitSet, 0, nullptr);
        vkCmdPushConstants(commandBuffer, m_blitPipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, sizeof(rect), rect);
        vkCmdDraw(commandBuffer, 3, 1, 0, 0);
    }

    if (drawData) {
        ImGui_ImplVulkan_RenderDrawData(drawData, commandBuffer);
    }
    vkCmdEndRenderPass(commandBuffer);
}

bool VulkanRenderer::recreateSwapchain(SDL_Window* window, const Config& config,
                                       std::string* error) {
    vkDeviceWaitIdle(m_device);
    destroySwapchain();
    if (!createSwapchain(window, config, VK_NULL_HANDLE, error)) {
        return false;
    }
    m_frameIndex = 0;
    return true;
}

VulkanRenderer::FrameResult VulkanRenderer::render(SDL_Window* window, FramePool& pool,
                                                   Stats& stats, const Config& config,
                                                   ImDrawData* drawData, bool testPattern,
                                                   std::string* error) {
    FrameResult result;
    if (!m_ready || m_frames.empty()) return result;

    auto& frame = m_frames[m_frameIndex % m_frames.size()];
    vkWaitForFences(m_device, 1, &frame.fence, VK_TRUE, UINT64_MAX);
    if (frame.slotInFlight != FramePool::kInvalid) {
        pool.release(frame.slotInFlight);
        frame.slotInFlight = FramePool::kInvalid;
    }

    uint32_t imageIndex = 0;
    VkResult acquire = vkAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX,
                                             frame.imageAvailable, VK_NULL_HANDLE, &imageIndex);
    if (acquire == VK_ERROR_OUT_OF_DATE_KHR || acquire == VK_SUBOPTIMAL_KHR) {
        if (!recreateSwapchain(window, config, error)) return result;
        acquire = vkAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX,
                                        frame.imageAvailable, VK_NULL_HANDLE, &imageIndex);
        if (acquire != VK_SUCCESS) return result;
    } else if (acquire != VK_SUCCESS) {
        if (error) *error = "vkAcquireNextImageKHR failed: " + std::to_string(acquire);
        return result;
    }

    vkResetFences(m_device, 1, &frame.fence);
    vkResetCommandBuffer(frame.commandBuffer, 0);

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(frame.commandBuffer, &beginInfo);

    double captureMs = 0.0;
    double driverMs = 0.0;
    double copyMs = 0.0;
    uint32_t frameWidth = m_videoWidth;
    uint32_t frameHeight = m_videoHeight;
    const uint32_t slot = pool.consume();
    if (testPattern) {
        // Drain any frame left over from a previous connection; we never want
        // to convert or show a stale frame while waiting for a card.
        if (slot != FramePool::kInvalid) pool.release(slot);
    } else if (slot != FramePool::kInvalid && m_videoReady) {
        recordCompute(frame.commandBuffer, pool, slot, config);
        frame.slotInFlight = slot;
        const auto& meta = pool.meta(slot);
        if (meta.width > 0 && meta.height > 0) {
            frameWidth = meta.width;
            frameHeight = meta.height;
        }
        const uint64_t current = nowNs();
        captureMs = meta.timestampNs > 0 && current > meta.timestampNs
                        ? static_cast<double>(current - meta.timestampNs) / 1e6 : 0.0;
        driverMs = meta.copyStartNs > meta.timestampNs
                       ? static_cast<double>(meta.copyStartNs - meta.timestampNs) / 1e6 : 0.0;
        copyMs = meta.copyEndNs > meta.copyStartNs
                     ? static_cast<double>(meta.copyEndNs - meta.copyStartNs) / 1e6 : 0.0;
        result.consumedFrame = true;
    }

    recordPresent(frame.commandBuffer, imageIndex, m_extent, frameWidth, frameHeight,
                  drawData, testPattern);
    vkEndCommandBuffer(frame.commandBuffer);

    const uint64_t submitStart = nowNs();
    VkSemaphore waitSemaphores[] = {frame.imageAvailable};
    VkSemaphore signalSemaphores[] = {frame.renderFinished};
    VkPipelineStageFlags waitStages[] = {VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores = waitSemaphores;
    submitInfo.pWaitDstStageMask = waitStages;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &frame.commandBuffer;
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = signalSemaphores;
    const VkResult submitted = vkQueueSubmit(m_queue, 1, &submitInfo, frame.fence);
    if (submitted != VK_SUCCESS) {
        if (error) *error = "vkQueueSubmit failed: " + std::to_string(submitted);
        return result;
    }
    const double renderMs = static_cast<double>(nowNs() - submitStart) / 1e6;

    const uint64_t presentStart = nowNs();
    VkSwapchainKHR swapchains[] = {m_swapchain};
    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = signalSemaphores;
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = swapchains;
    presentInfo.pImageIndices = &imageIndex;
    const VkResult presentResult = vkQueuePresentKHR(m_queue, &presentInfo);
    result.presentMs = static_cast<double>(nowNs() - presentStart) / 1e6;
    result.renderMs = renderMs;

    const uint64_t current = nowNs();
    if (m_lastPresentNs != 0) {
        result.intervalNs = current - m_lastPresentNs;
        stats.addFrameInterval(static_cast<double>(result.intervalNs) / 1e6);
    }
    m_lastPresentNs = current;

    if (result.consumedFrame) {
        stats.addFrame(captureMs, driverMs, copyMs, renderMs, result.presentMs);
    }

    result.presented = true;
    m_frameIndex++;

    if (presentResult == VK_ERROR_OUT_OF_DATE_KHR || presentResult == VK_SUBOPTIMAL_KHR) {
        recreateSwapchain(window, config, error);
    } else if (presentResult != VK_SUCCESS && error) {
        *error = "vkQueuePresentKHR failed: " + std::to_string(presentResult);
    }
    return result;
}

void VulkanRenderer::shutdown() {
    if (!m_device) return;
    vkDeviceWaitIdle(m_device);

    destroyVideoResources();

    if (m_blitPipeline) vkDestroyPipeline(m_device, m_blitPipeline, nullptr);
    if (m_patternPipeline) vkDestroyPipeline(m_device, m_patternPipeline, nullptr);
    if (m_computePipeline) vkDestroyPipeline(m_device, m_computePipeline, nullptr);
    if (m_blitPipelineLayout) vkDestroyPipelineLayout(m_device, m_blitPipelineLayout, nullptr);
    if (m_patternPipelineLayout) vkDestroyPipelineLayout(m_device, m_patternPipelineLayout, nullptr);
    if (m_computePipelineLayout) vkDestroyPipelineLayout(m_device, m_computePipelineLayout, nullptr);
    if (m_sampler) vkDestroySampler(m_device, m_sampler, nullptr);
    if (m_computeLayout) vkDestroyDescriptorSetLayout(m_device, m_computeLayout, nullptr);
    if (m_blitLayout) vkDestroyDescriptorSetLayout(m_device, m_blitLayout, nullptr);
    if (m_appPool) vkDestroyDescriptorPool(m_device, m_appPool, nullptr);
    if (m_imguiPool) vkDestroyDescriptorPool(m_device, m_imguiPool, nullptr);

    for (auto& frame : m_frames) {
        if (frame.fence) vkDestroyFence(m_device, frame.fence, nullptr);
        if (frame.imageAvailable) vkDestroySemaphore(m_device, frame.imageAvailable, nullptr);
        if (frame.renderFinished) vkDestroySemaphore(m_device, frame.renderFinished, nullptr);
    }
    m_frames.clear();
    if (m_commandPool) vkDestroyCommandPool(m_device, m_commandPool, nullptr);

    destroySwapchain();
    if (m_renderPass) vkDestroyRenderPass(m_device, m_renderPass, nullptr);
    if (m_surface) SDL_Vulkan_DestroySurface(m_instance, m_surface, nullptr);
    vkDestroyDevice(m_device, nullptr);
    vkDestroyInstance(m_instance, nullptr);

    m_device = VK_NULL_HANDLE;
    m_instance = VK_NULL_HANDLE;
    m_surface = VK_NULL_HANDLE;
    m_renderPass = VK_NULL_HANDLE;
    m_commandPool = VK_NULL_HANDLE;
    m_appPool = VK_NULL_HANDLE;
    m_imguiPool = VK_NULL_HANDLE;
    m_computeLayout = VK_NULL_HANDLE;
    m_blitLayout = VK_NULL_HANDLE;
    m_sampler = VK_NULL_HANDLE;
    m_computePipeline = VK_NULL_HANDLE;
    m_blitPipeline = VK_NULL_HANDLE;
    m_patternPipeline = VK_NULL_HANDLE;
    m_computePipelineLayout = VK_NULL_HANDLE;
    m_blitPipelineLayout = VK_NULL_HANDLE;
    m_patternPipelineLayout = VK_NULL_HANDLE;
    m_ready = false;
}

} // namespace ultracap
