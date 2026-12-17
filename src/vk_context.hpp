#pragma once

#ifndef VK_ENABLE_BETA_EXTENSIONS
#define VK_ENABLE_BETA_EXTENSIONS
#endif
#include <vulkan/vulkan.h>

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace toy {

struct FrameInfo {
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    VkExtent2D extent{};
    uint32_t imageIndex = 0;
    uint32_t frameIndex = 0;
};

// Errors reported by the debug messenger since process start. Stays zero when
// validation layers are not enabled.
int validationErrorCount();

// Window, device, swapchain, and the per-frame sync objects.
// The render loop itself lives in main.cpp: beginFrame, record, endFrame.
class VkContext {
public:
    static constexpr uint32_t kMaxFramesInFlight = 2;

    VkContext() = default;
    ~VkContext();

    VkContext(const VkContext&) = delete;
    VkContext& operator=(const VkContext&) = delete;

    void init(int width, int height, const char* title);

    GLFWwindow* window() const { return window_; }
    bool shouldClose() const { return window_ != nullptr && glfwWindowShouldClose(window_) != 0; }
    void pollEvents() const { glfwPollEvents(); }
    float contentScale() const;
    const std::string& deviceName() const { return deviceName_; }

    VkDevice device() const { return device_; }
    VkPhysicalDevice physicalDevice() const { return physicalDevice_; }
    VkRenderPass renderPass() const { return renderPass_; }
    VkQueue graphicsQueue() const { return graphicsQueue_; }
    VkCommandPool commandPool() const { return commandPool_; }
    const VkPhysicalDeviceMemoryProperties& memoryProperties() const { return memoryProperties_; }

    std::optional<uint32_t> findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags properties) const;
    void submitImmediate(const std::function<void(VkCommandBuffer)>& record);

    // Acquires a swapchain image and begins a command buffer. An empty result
    // means the swapchain was recreated (or the window is not drawable yet);
    // skip the frame. A returned frame must be finished with endFrame.
    [[nodiscard]] std::optional<FrameInfo> beginFrame();
    void beginRenderPass(const FrameInfo& frame);
    void endRenderPass(const FrameInfo& frame);
    void endFrame(const FrameInfo& frame);

private:
    void createInstance();
    void createSurface();
    void pickDevice();
    void createDevice();
    void createRenderPass();
    void createSwapchain();
    void createImageViews();
    void createFramebuffers();
    void createCommandPool();
    void createSync();
    void cleanupSwapchain();
    void destroySync();
    void recreateSwapchain();
    void waitUntilDrawable();

    VkSurfaceFormatKHR chooseSurfaceFormat(const std::vector<VkSurfaceFormatKHR>& formats) const;
    VkPresentModeKHR choosePresentMode(const std::vector<VkPresentModeKHR>& modes) const;
    VkExtent2D chooseExtent(const VkSurfaceCapabilitiesKHR& caps) const;

    GLFWwindow* window_ = nullptr;
    bool glfwInitialized_ = false;
    bool validationEnabled_ = false;
    bool portabilityEnumeration_ = false;
    bool portabilitySubset_ = false;
    bool framebufferResized_ = false;
    bool suboptimal_ = false;

    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT debugMessenger_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue graphicsQueue_ = VK_NULL_HANDLE;
    VkQueue presentQueue_ = VK_NULL_HANDLE;
    uint32_t graphicsFamily_ = 0;
    uint32_t presentFamily_ = 0;
    VkPhysicalDeviceMemoryProperties memoryProperties_{};
    std::string deviceName_;

    VkFormat swapchainFormat_ = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR swapchainColorSpace_ = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkPresentModeKHR presentMode_ = VK_PRESENT_MODE_FIFO_KHR;
    VkExtent2D extent_{};
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    std::vector<VkImage> images_;
    std::vector<VkImageView> imageViews_;
    VkRenderPass renderPass_ = VK_NULL_HANDLE;
    std::vector<VkFramebuffer> framebuffers_;

    VkCommandPool commandPool_ = VK_NULL_HANDLE;
    std::array<VkCommandBuffer, kMaxFramesInFlight> commandBuffers_{};
    std::array<VkSemaphore, kMaxFramesInFlight> imageAvailable_{};
    std::array<VkSemaphore, kMaxFramesInFlight> renderFinished_{};
    std::array<VkFence, kMaxFramesInFlight> inFlight_{};
    std::vector<VkFence> imagesInFlight_;
    uint32_t frameIndex_ = 0;
};

}  // namespace toy
