#include "vk_context.hpp"

#include "vk_check.hpp"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <iostream>
#include <limits>
#include <utility>
#include <vector>

namespace {

std::atomic<int> gValidationErrors{0};

// Edit this list to change pacing. FIFO is always available and vsyncs to the
// display. Mailbox is lower latency when the driver offers it.
constexpr VkPresentModeKHR kPresentModePreference[] = {
    VK_PRESENT_MODE_MAILBOX_KHR,
    VK_PRESENT_MODE_IMMEDIATE_KHR,
    VK_PRESENT_MODE_FIFO_KHR,
};

constexpr float kClearColor[4] = {0.07f, 0.08f, 0.11f, 1.0f};
constexpr const char* kValidationLayer = "VK_LAYER_KHRONOS_validation";
constexpr const char* kPortabilitySubsetExtension = "VK_KHR_portability_subset";

constexpr bool kRequestValidation =
#if defined(NDEBUG)
    false;
#else
    true;
#endif

VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT,
    const VkDebugUtilsMessengerCallbackDataEXT* data,
    void*) {
    const char* message = (data && data->pMessage) ? data->pMessage : "";
    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) {
        gValidationErrors.fetch_add(1, std::memory_order_relaxed);
        std::cerr << "validation error: " << message << '\n';
    } else {
        std::cerr << "validation warning: " << message << '\n';
    }
    return VK_FALSE;
}

VkDebugUtilsMessengerCreateInfoEXT debugMessengerInfo() {
    VkDebugUtilsMessengerCreateInfoEXT info{};
    info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
    info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                           VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
    info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                       VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
    info.pfnUserCallback = debugCallback;
    return info;
}

bool containsExtension(const std::vector<VkExtensionProperties>& extensions, const char* name) {
    for (const VkExtensionProperties& extension : extensions) {
        if (std::strcmp(extension.extensionName, name) == 0) {
            return true;
        }
    }
    return false;
}

bool containsLayer(const std::vector<VkLayerProperties>& layers, const char* name) {
    for (const VkLayerProperties& layer : layers) {
        if (std::strcmp(layer.layerName, name) == 0) {
            return true;
        }
    }
    return false;
}

void pushUnique(std::vector<const char*>& names, const char* name) {
    for (const char* existing : names) {
        if (std::strcmp(existing, name) == 0) {
            return;
        }
    }
    names.push_back(name);
}

std::vector<VkExtensionProperties> instanceExtensions() {
    uint32_t count = 0;
    toy::vkCheck(vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr),
                 "enumerate instance extensions");
    std::vector<VkExtensionProperties> extensions(count);
    if (count > 0) {
        toy::vkCheck(vkEnumerateInstanceExtensionProperties(nullptr, &count, extensions.data()),
                     "enumerate instance extensions");
    }
    return extensions;
}

std::vector<VkLayerProperties> instanceLayers() {
    uint32_t count = 0;
    toy::vkCheck(vkEnumerateInstanceLayerProperties(&count, nullptr), "enumerate instance layers");
    std::vector<VkLayerProperties> layers(count);
    if (count > 0) {
        toy::vkCheck(vkEnumerateInstanceLayerProperties(&count, layers.data()), "enumerate instance layers");
    }
    return layers;
}

std::vector<VkExtensionProperties> deviceExtensions(VkPhysicalDevice device) {
    uint32_t count = 0;
    toy::vkCheck(vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr),
                 "enumerate device extensions");
    std::vector<VkExtensionProperties> extensions(count);
    if (count > 0) {
        toy::vkCheck(vkEnumerateDeviceExtensionProperties(device, nullptr, &count, extensions.data()),
                     "enumerate device extensions");
    }
    return extensions;
}

const char* formatName(VkFormat format) {
    switch (format) {
    case VK_FORMAT_B8G8R8A8_SRGB:
        return "B8G8R8A8_SRGB";
    case VK_FORMAT_R8G8B8A8_SRGB:
        return "R8G8B8A8_SRGB";
    case VK_FORMAT_B8G8R8A8_UNORM:
        return "B8G8R8A8_UNORM";
    case VK_FORMAT_R8G8B8A8_UNORM:
        return "R8G8B8A8_UNORM";
    default:
        return "other";
    }
}

const char* presentModeName(VkPresentModeKHR mode) {
    switch (mode) {
    case VK_PRESENT_MODE_FIFO_KHR:
        return "fifo";
    case VK_PRESENT_MODE_MAILBOX_KHR:
        return "mailbox";
    case VK_PRESENT_MODE_IMMEDIATE_KHR:
        return "immediate";
    case VK_PRESENT_MODE_FIFO_RELAXED_KHR:
        return "fifo-relaxed";
    default:
        return "other";
    }
}

std::string versionString(uint32_t version) {
    return std::to_string(VK_VERSION_MAJOR(version)) + "." + std::to_string(VK_VERSION_MINOR(version)) + "." +
           std::to_string(VK_VERSION_PATCH(version));
}

struct QueueChoice {
    uint32_t graphicsFamily = 0;
    uint32_t presentFamily = 0;
    bool portabilitySubset = false;
};

bool selectQueues(VkPhysicalDevice device, VkSurfaceKHR surface, QueueChoice& choice) {
    uint32_t count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(device, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    if (count > 0) {
        vkGetPhysicalDeviceQueueFamilyProperties(device, &count, families.data());
    }

    std::optional<uint32_t> graphics;
    std::optional<uint32_t> present;
    for (uint32_t index = 0; index < count; ++index) {
        if (families[index].queueCount == 0) {
            continue;
        }
        const bool isGraphics = (families[index].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0;
        VkBool32 supportsPresent = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(device, index, surface, &supportsPresent);
        if (isGraphics && supportsPresent == VK_TRUE) {
            choice.graphicsFamily = index;
            choice.presentFamily = index;
            return true;
        }
        if (isGraphics && !graphics) {
            graphics = index;
        }
        if (supportsPresent == VK_TRUE && !present) {
            present = index;
        }
    }
    if (!graphics || !present) {
        return false;
    }
    choice.graphicsFamily = *graphics;
    choice.presentFamily = *present;
    return true;
}

int deviceScore(VkPhysicalDeviceType type) {
    switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:
        return 300;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU:
        return 200;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU:
        return 100;
    case VK_PHYSICAL_DEVICE_TYPE_CPU:
        return 50;
    default:
        return 10;
    }
}

}  // namespace

namespace toy {

const char* vkResultName(VkResult result) {
    switch (result) {
    case VK_SUCCESS:
        return "VK_SUCCESS";
    case VK_NOT_READY:
        return "VK_NOT_READY";
    case VK_TIMEOUT:
        return "VK_TIMEOUT";
    case VK_SUBOPTIMAL_KHR:
        return "VK_SUBOPTIMAL_KHR";
    case VK_ERROR_OUT_OF_HOST_MEMORY:
        return "VK_ERROR_OUT_OF_HOST_MEMORY";
    case VK_ERROR_OUT_OF_DEVICE_MEMORY:
        return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
    case VK_ERROR_INITIALIZATION_FAILED:
        return "VK_ERROR_INITIALIZATION_FAILED";
    case VK_ERROR_DEVICE_LOST:
        return "VK_ERROR_DEVICE_LOST";
    case VK_ERROR_MEMORY_MAP_FAILED:
        return "VK_ERROR_MEMORY_MAP_FAILED";
    case VK_ERROR_LAYER_NOT_PRESENT:
        return "VK_ERROR_LAYER_NOT_PRESENT";
    case VK_ERROR_EXTENSION_NOT_PRESENT:
        return "VK_ERROR_EXTENSION_NOT_PRESENT";
    case VK_ERROR_FEATURE_NOT_PRESENT:
        return "VK_ERROR_FEATURE_NOT_PRESENT";
    case VK_ERROR_INCOMPATIBLE_DRIVER:
        return "VK_ERROR_INCOMPATIBLE_DRIVER";
    case VK_ERROR_TOO_MANY_OBJECTS:
        return "VK_ERROR_TOO_MANY_OBJECTS";
    case VK_ERROR_FORMAT_NOT_SUPPORTED:
        return "VK_ERROR_FORMAT_NOT_SUPPORTED";
    case VK_ERROR_SURFACE_LOST_KHR:
        return "VK_ERROR_SURFACE_LOST_KHR";
    case VK_ERROR_NATIVE_WINDOW_IN_USE_KHR:
        return "VK_ERROR_NATIVE_WINDOW_IN_USE_KHR";
    case VK_ERROR_OUT_OF_DATE_KHR:
        return "VK_ERROR_OUT_OF_DATE_KHR";
    case VK_ERROR_INCOMPATIBLE_DISPLAY_KHR:
        return "VK_ERROR_INCOMPATIBLE_DISPLAY_KHR";
    case VK_ERROR_VALIDATION_FAILED_EXT:
        return "VK_ERROR_VALIDATION_FAILED_EXT";
    default:
        return "VkResult";
    }
}

int validationErrorCount() {
    return gValidationErrors.load(std::memory_order_relaxed);
}

VkContext::~VkContext() {
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
        cleanupSwapchain();
        destroySync();
        if (commandPool_ != VK_NULL_HANDLE) {
            vkDestroyCommandPool(device_, commandPool_, nullptr);
        }
        if (renderPass_ != VK_NULL_HANDLE) {
            vkDestroyRenderPass(device_, renderPass_, nullptr);
        }
        vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
    }
    if (surface_ != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(instance_, surface_, nullptr);
    }
    if (debugMessenger_ != VK_NULL_HANDLE) {
        auto destroyFn = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance_, "vkDestroyDebugUtilsMessengerEXT"));
        if (destroyFn != nullptr) {
            destroyFn(instance_, debugMessenger_, nullptr);
        }
    }
    if (instance_ != VK_NULL_HANDLE) {
        vkDestroyInstance(instance_, nullptr);
    }
    if (window_ != nullptr) {
        glfwDestroyWindow(window_);
    }
    if (glfwInitialized_) {
        glfwTerminate();
    }
}

void VkContext::init(int width, int height, const char* title) {
    if (width <= 0 || height <= 0) {
        throw std::runtime_error("window size must be positive");
    }
    if (title == nullptr) {
        title = "vulkan_toy";
    }

    glfwSetErrorCallback([](int code, const char* description) {
        std::cerr << "GLFW " << code << ": " << (description != nullptr ? description : "") << '\n';
    });
    if (glfwInit() != GLFW_TRUE) {
        const char* description = nullptr;
        glfwGetError(&description);
        throw std::runtime_error(std::string("glfwInit failed: ") + (description != nullptr ? description : ""));
    }
    glfwInitialized_ = true;

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    glfwWindowHint(GLFW_RESIZABLE, GLFW_TRUE);
    window_ = glfwCreateWindow(width, height, title, nullptr, nullptr);
    if (window_ == nullptr) {
        const char* description = nullptr;
        glfwGetError(&description);
        throw std::runtime_error(std::string("glfwCreateWindow failed: ") +
                                 (description != nullptr ? description : ""));
    }
    glfwSetWindowUserPointer(window_, this);
    glfwSetFramebufferSizeCallback(window_, [](GLFWwindow* window, int, int) {
        auto* self = static_cast<VkContext*>(glfwGetWindowUserPointer(window));
        if (self != nullptr) {
            self->framebufferResized_ = true;
        }
    });

    createInstance();
    createSurface();
    pickDevice();
    createDevice();
    createRenderPass();
    waitUntilDrawable();
    createSwapchain();
    createImageViews();
    createFramebuffers();
    createCommandPool();
    createSync();

    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physicalDevice_, &properties);
    std::cout << "vulkan_toy: GPU " << deviceName_ << " (Vulkan " << versionString(properties.apiVersion) << ")\n"
              << "vulkan_toy: swapchain " << extent_.width << "x" << extent_.height << " "
              << formatName(swapchainFormat_) << ", " << presentModeName(presentMode_) << "\n"
              << "vulkan_toy: validation " << (validationEnabled_ ? "on" : "off")
              << ", portability enumeration " << (portabilityEnumeration_ ? "on" : "off")
              << ", portability subset " << (portabilitySubset_ ? "on" : "off") << std::endl;
}

float VkContext::contentScale() const {
    float x = 1.f;
    float y = 1.f;
    glfwGetWindowContentScale(window_, &x, &y);
    return x > 0.f ? x : 1.f;
}

std::optional<uint32_t> VkContext::findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags properties) const {
    for (uint32_t index = 0; index < memoryProperties_.memoryTypeCount; ++index) {
        const bool typeMatches = (typeFilter & (1u << index)) != 0;
        const bool flagsMatch = (memoryProperties_.memoryTypes[index].propertyFlags & properties) == properties;
        if (typeMatches && flagsMatch) {
            return index;
        }
    }
    return std::nullopt;
}

void VkContext::submitImmediate(const std::function<void(VkCommandBuffer)>& record) {
    VkCommandBufferAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocate.commandPool = commandPool_;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;

    VkCommandBuffer command = VK_NULL_HANDLE;
    vkCheck(vkAllocateCommandBuffers(device_, &allocate, &command), "allocate immediate command buffer");

    bool submitted = false;
    try {
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkCheck(vkBeginCommandBuffer(command, &begin), "begin immediate command buffer");
        record(command);
        vkCheck(vkEndCommandBuffer(command), "end immediate command buffer");

        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &command;
        vkCheck(vkQueueSubmit(graphicsQueue_, 1, &submit, VK_NULL_HANDLE), "submit immediate command buffer");
        submitted = true;
        vkCheck(vkQueueWaitIdle(graphicsQueue_), "wait immediate command buffer");
    } catch (...) {
        if (submitted) {
            vkQueueWaitIdle(graphicsQueue_);
        }
        vkFreeCommandBuffers(device_, commandPool_, 1, &command);
        throw;
    }
    vkFreeCommandBuffers(device_, commandPool_, 1, &command);
}

std::optional<FrameInfo> VkContext::beginFrame() {
    vkCheck(vkWaitForFences(device_, 1, &inFlight_[frameIndex_], VK_TRUE, UINT64_MAX), "wait frame fence");

    uint32_t imageIndex = 0;
    const VkResult acquired = vkAcquireNextImageKHR(
        device_, swapchain_, UINT64_MAX, imageAvailable_[frameIndex_], VK_NULL_HANDLE, &imageIndex);
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR) {
        framebufferResized_ = false;
        recreateSwapchain();
        return std::nullopt;
    }
    if (acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR) {
        throw std::runtime_error(std::string("acquire swapchain image failed (") + vkResultName(acquired) + ")");
    }
    if (acquired == VK_SUBOPTIMAL_KHR) {
        suboptimal_ = true;
    }

    if (imageIndex < imagesInFlight_.size() && imagesInFlight_[imageIndex] != VK_NULL_HANDLE) {
        vkCheck(vkWaitForFences(device_, 1, &imagesInFlight_[imageIndex], VK_TRUE, UINT64_MAX),
                "wait image fence");
    }
    imagesInFlight_[imageIndex] = inFlight_[frameIndex_];

    vkCheck(vkResetFences(device_, 1, &inFlight_[frameIndex_]), "reset frame fence");
    vkCheck(vkResetCommandBuffer(commandBuffers_[frameIndex_], 0), "reset command buffer");

    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkCheck(vkBeginCommandBuffer(commandBuffers_[frameIndex_], &begin), "begin command buffer");

    FrameInfo frame;
    frame.commandBuffer = commandBuffers_[frameIndex_];
    frame.extent = extent_;
    frame.imageIndex = imageIndex;
    frame.frameIndex = frameIndex_;
    return frame;
}

void VkContext::beginRenderPass(const FrameInfo& frame) {
    VkClearValue clear{};
    clear.color.float32[0] = kClearColor[0];
    clear.color.float32[1] = kClearColor[1];
    clear.color.float32[2] = kClearColor[2];
    clear.color.float32[3] = kClearColor[3];

    VkRenderPassBeginInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    info.renderPass = renderPass_;
    info.framebuffer = framebuffers_.at(frame.imageIndex);
    info.renderArea.offset = {0, 0};
    info.renderArea.extent = extent_;
    info.clearValueCount = 1;
    info.pClearValues = &clear;
    vkCmdBeginRenderPass(frame.commandBuffer, &info, VK_SUBPASS_CONTENTS_INLINE);
}

void VkContext::endRenderPass(const FrameInfo& frame) {
    vkCmdEndRenderPass(frame.commandBuffer);
}

void VkContext::endFrame(const FrameInfo& frame) {
    if (frame.frameIndex != frameIndex_) {
        throw std::runtime_error("endFrame called with a frame that is not in flight");
    }
    vkCheck(vkEndCommandBuffer(frame.commandBuffer), "end command buffer");

    const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &imageAvailable_[frame.frameIndex];
    submit.pWaitDstStageMask = &waitStage;
    submit.commandBufferCount = 1;
    VkCommandBuffer command = frame.commandBuffer;
    submit.pCommandBuffers = &command;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &renderFinished_[frame.frameIndex];
    vkCheck(vkQueueSubmit(graphicsQueue_, 1, &submit, inFlight_[frame.frameIndex]), "submit frame");

    VkPresentInfoKHR present{};
    present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &renderFinished_[frame.frameIndex];
    present.swapchainCount = 1;
    present.pSwapchains = &swapchain_;
    present.pImageIndices = &frame.imageIndex;
    const VkResult presented = vkQueuePresentKHR(presentQueue_, &present);

    const bool recreate = framebufferResized_ || suboptimal_ || presented == VK_ERROR_OUT_OF_DATE_KHR ||
                          presented == VK_SUBOPTIMAL_KHR;
    if (!recreate && presented != VK_SUCCESS) {
        throw std::runtime_error(std::string("present swapchain image failed (") + vkResultName(presented) + ")");
    }

    if (recreate) {
        framebufferResized_ = false;
        suboptimal_ = false;
        recreateSwapchain();
    } else {
        frameIndex_ = (frameIndex_ + 1) % kMaxFramesInFlight;
    }
}

void VkContext::createInstance() {
    const auto availableExtensions = instanceExtensions();
    const auto availableLayers = instanceLayers();

    uint32_t glfwCount = 0;
    const char** glfwExtensions = glfwGetRequiredInstanceExtensions(&glfwCount);
    if (glfwExtensions == nullptr || glfwCount == 0) {
        throw std::runtime_error("GLFW did not return Vulkan instance extensions");
    }

    std::vector<const char*> extensions(glfwExtensions, glfwExtensions + glfwCount);

#ifdef VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME
    if (containsExtension(availableExtensions, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME)) {
        pushUnique(extensions, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
        portabilityEnumeration_ = true;
    }
#endif

    validationEnabled_ = false;
    if (kRequestValidation) {
        if (containsLayer(availableLayers, kValidationLayer)) {
            validationEnabled_ = true;
            if (containsExtension(availableExtensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
                pushUnique(extensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            } else {
                std::cout << "vulkan_toy: validation layer found without VK_EXT_debug_utils\n";
            }
        } else {
            std::cout << "vulkan_toy: VK_LAYER_KHRONOS_validation was not found; continuing without it\n";
        }
    }

    VkApplicationInfo application{};
    application.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    application.pApplicationName = "vulkan_toy";
    application.applicationVersion = VK_MAKE_API_VERSION(0, 1, 0, 0);
    application.pEngineName = "vulkan_toy";
    application.engineVersion = VK_MAKE_API_VERSION(0, 1, 0, 0);
    application.apiVersion = VK_API_VERSION_1_1;

    VkDebugUtilsMessengerCreateInfoEXT debugInfo = debugMessengerInfo();

    VkInstanceCreateInfo create{};
    create.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    create.pApplicationInfo = &application;
    create.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    create.ppEnabledExtensionNames = extensions.data();
#ifdef VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR
    if (portabilityEnumeration_) {
        create.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
    }
#endif
    if (validationEnabled_) {
        create.enabledLayerCount = 1;
        create.ppEnabledLayerNames = &kValidationLayer;
        if (containsExtension(availableExtensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
            create.pNext = &debugInfo;
        }
    }

    vkCheck(vkCreateInstance(&create, nullptr, &instance_), "create Vulkan instance");

    if (validationEnabled_ && containsExtension(availableExtensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME)) {
        auto createFn = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance_, "vkCreateDebugUtilsMessengerEXT"));
        if (createFn == nullptr) {
            throw std::runtime_error("vkCreateDebugUtilsMessengerEXT is unavailable");
        }
        vkCheck(createFn(instance_, &debugInfo, nullptr, &debugMessenger_), "create debug messenger");
    }
}

void VkContext::createSurface() {
    vkCheck(glfwCreateWindowSurface(instance_, window_, nullptr, &surface_), "create window surface");
}

void VkContext::pickDevice() {
    uint32_t count = 0;
    vkCheck(vkEnumeratePhysicalDevices(instance_, &count, nullptr), "enumerate physical devices");
    if (count == 0) {
        throw std::runtime_error(
            "no Vulkan physical devices were found. Install a Vulkan driver, or on macOS the Vulkan SDK "
            "(MoltenVK). Recent MoltenVK loaders also require VK_KHR_portability_enumeration, which this "
            "app enables when the loader advertises it.");
    }
    std::vector<VkPhysicalDevice> devices(count);
    vkCheck(vkEnumeratePhysicalDevices(instance_, &count, devices.data()), "enumerate physical devices");

    int bestScore = -1;
    VkPhysicalDevice best = VK_NULL_HANDLE;
    QueueChoice bestQueues;
    VkPhysicalDeviceProperties bestProperties{};

    for (VkPhysicalDevice device : devices) {
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(device, &properties);
        if (properties.apiVersion < VK_API_VERSION_1_1) {
            continue;
        }

        QueueChoice queues;
        if (!selectQueues(device, surface_, queues)) {
            continue;
        }

        const auto extensions = deviceExtensions(device);
        if (!containsExtension(extensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
            continue;
        }
        queues.portabilitySubset = containsExtension(extensions, kPortabilitySubsetExtension);

        uint32_t formatCount = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(device, surface_, &formatCount, nullptr);
        uint32_t modeCount = 0;
        vkGetPhysicalDeviceSurfacePresentModesKHR(device, surface_, &modeCount, nullptr);
        if (formatCount == 0 || modeCount == 0) {
            continue;
        }

        const int score = deviceScore(properties.deviceType);
        if (score > bestScore) {
            bestScore = score;
            best = device;
            bestQueues = queues;
            bestProperties = properties;
        }
    }

    if (best == VK_NULL_HANDLE) {
        throw std::runtime_error(
            "no Vulkan device can present to this window (needs Vulkan 1.1, a graphics queue, and VK_KHR_swapchain)");
    }

    physicalDevice_ = best;
    graphicsFamily_ = bestQueues.graphicsFamily;
    presentFamily_ = bestQueues.presentFamily;
    portabilitySubset_ = bestQueues.portabilitySubset;
    deviceName_ = bestProperties.deviceName;
    vkGetPhysicalDeviceMemoryProperties(physicalDevice_, &memoryProperties_);
}

void VkContext::createDevice() {
    const float priority = 1.f;
    const uint32_t familyCount = graphicsFamily_ == presentFamily_ ? 1u : 2u;
    const uint32_t families[2] = {graphicsFamily_, presentFamily_};

    std::vector<VkDeviceQueueCreateInfo> queues;
    queues.reserve(familyCount);
    for (uint32_t index = 0; index < familyCount; ++index) {
        VkDeviceQueueCreateInfo queue{};
        queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queue.queueFamilyIndex = families[index];
        queue.queueCount = 1;
        queue.pQueuePriorities = &priority;
        queues.push_back(queue);
    }

    std::vector<const char*> extensions;
    extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    if (portabilitySubset_) {
        extensions.push_back(kPortabilitySubsetExtension);
    }

    VkPhysicalDeviceFeatures features{};

#ifdef VK_KHR_portability_subset
    // All subset feature bits stay false: this renderer does not use triangle fans,
    // non-identity swizzles, mip LOD bias, or the other optional portability features.
    VkPhysicalDevicePortabilitySubsetFeaturesKHR subset{};
    subset.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PORTABILITY_SUBSET_FEATURES_KHR;
#endif

    VkDeviceCreateInfo create{};
    create.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    create.queueCreateInfoCount = static_cast<uint32_t>(queues.size());
    create.pQueueCreateInfos = queues.data();
    create.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
    create.ppEnabledExtensionNames = extensions.data();
    create.pEnabledFeatures = &features;
#ifdef VK_KHR_portability_subset
    if (portabilitySubset_) {
        create.pNext = &subset;
    }
#endif

    vkCheck(vkCreateDevice(physicalDevice_, &create, nullptr, &device_), "create logical device");
    vkGetDeviceQueue(device_, graphicsFamily_, 0, &graphicsQueue_);
    if (presentFamily_ == graphicsFamily_) {
        presentQueue_ = graphicsQueue_;
    } else {
        vkGetDeviceQueue(device_, presentFamily_, 0, &presentQueue_);
    }
}

void VkContext::createRenderPass() {
    // Pick the swapchain format before the pass so the attachment matches it.
    // Resize keeps this format; the text pipeline does not need to be rebuilt.
    uint32_t formatCount = 0;
    vkCheck(vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_, surface_, &formatCount, nullptr),
            "query surface formats");
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    vkCheck(vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_, surface_, &formatCount, formats.data()),
            "query surface formats");
    const VkSurfaceFormatKHR chosen = chooseSurfaceFormat(formats);
    swapchainFormat_ = chosen.format;
    swapchainColorSpace_ = chosen.colorSpace;

    VkAttachmentDescription color{};
    color.format = swapchainFormat_;
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    color.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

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

    VkRenderPassCreateInfo create{};
    create.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    create.attachmentCount = 1;
    create.pAttachments = &color;
    create.subpassCount = 1;
    create.pSubpasses = &subpass;
    create.dependencyCount = 1;
    create.pDependencies = &dependency;
    vkCheck(vkCreateRenderPass(device_, &create, nullptr, &renderPass_), "create render pass");
}

void VkContext::createSwapchain() {
    VkSurfaceCapabilitiesKHR caps{};
    vkCheck(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physicalDevice_, surface_, &caps), "query surface capabilities");

    uint32_t formatCount = 0;
    vkCheck(vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_, surface_, &formatCount, nullptr),
            "query surface formats");
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    vkCheck(vkGetPhysicalDeviceSurfaceFormatsKHR(physicalDevice_, surface_, &formatCount, formats.data()),
            "query surface formats");
    const VkSurfaceFormatKHR format = chooseSurfaceFormat(formats);
    if (swapchainFormat_ != VK_FORMAT_UNDEFINED && format.format != swapchainFormat_) {
        throw std::runtime_error("swapchain format changed; restart the app");
    }
    swapchainFormat_ = format.format;
    swapchainColorSpace_ = format.colorSpace;

    uint32_t modeCount = 0;
    vkCheck(vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice_, surface_, &modeCount, nullptr),
            "query present modes");
    std::vector<VkPresentModeKHR> modes(modeCount);
    vkCheck(vkGetPhysicalDeviceSurfacePresentModesKHR(physicalDevice_, surface_, &modeCount, modes.data()),
            "query present modes");
    presentMode_ = choosePresentMode(modes);
    extent_ = chooseExtent(caps);

    if ((caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) == 0) {
        throw std::runtime_error("swapchain images cannot be used as color attachments");
    }

    uint32_t imageCount = caps.minImageCount + 1;
    if (caps.maxImageCount > 0 && imageCount > caps.maxImageCount) {
        imageCount = caps.maxImageCount;
    }

    VkCompositeAlphaFlagBitsKHR composite = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    const VkCompositeAlphaFlagBitsKHR compositeCandidates[] = {
        VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
        VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
        VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
        VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
    };
    for (VkCompositeAlphaFlagBitsKHR candidate : compositeCandidates) {
        if ((caps.supportedCompositeAlpha & candidate) != 0) {
            composite = candidate;
            break;
        }
    }

    VkSwapchainCreateInfoKHR create{};
    create.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    create.surface = surface_;
    create.minImageCount = imageCount;
    create.imageFormat = swapchainFormat_;
    create.imageColorSpace = swapchainColorSpace_;
    create.imageExtent = extent_;
    create.imageArrayLayers = 1;
    create.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    const uint32_t families[2] = {graphicsFamily_, presentFamily_};
    if (graphicsFamily_ != presentFamily_) {
        create.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
        create.queueFamilyIndexCount = 2;
        create.pQueueFamilyIndices = families;
    } else {
        create.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    }
    create.preTransform = caps.currentTransform;
    create.compositeAlpha = composite;
    create.presentMode = presentMode_;
    create.clipped = VK_TRUE;
    create.oldSwapchain = VK_NULL_HANDLE;
    vkCheck(vkCreateSwapchainKHR(device_, &create, nullptr, &swapchain_), "create swapchain");

    uint32_t actualCount = 0;
    vkCheck(vkGetSwapchainImagesKHR(device_, swapchain_, &actualCount, nullptr), "get swapchain images");
    images_.resize(actualCount);
    vkCheck(vkGetSwapchainImagesKHR(device_, swapchain_, &actualCount, images_.data()), "get swapchain images");
}

void VkContext::createImageViews() {
    imageViews_.resize(images_.size());
    for (size_t index = 0; index < images_.size(); ++index) {
        VkImageViewCreateInfo view{};
        view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view.image = images_[index];
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = swapchainFormat_;
        view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        view.subresourceRange.levelCount = 1;
        view.subresourceRange.layerCount = 1;
        vkCheck(vkCreateImageView(device_, &view, nullptr, &imageViews_[index]), "create swapchain image view");
    }
}

void VkContext::createFramebuffers() {
    framebuffers_.resize(imageViews_.size());
    for (size_t index = 0; index < imageViews_.size(); ++index) {
        const VkImageView attachment = imageViews_[index];
        VkFramebufferCreateInfo framebuffer{};
        framebuffer.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        framebuffer.renderPass = renderPass_;
        framebuffer.attachmentCount = 1;
        framebuffer.pAttachments = &attachment;
        framebuffer.width = extent_.width;
        framebuffer.height = extent_.height;
        framebuffer.layers = 1;
        vkCheck(vkCreateFramebuffer(device_, &framebuffer, nullptr, &framebuffers_[index]), "create framebuffer");
    }
}

void VkContext::createCommandPool() {
    VkCommandPoolCreateInfo pool{};
    pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pool.queueFamilyIndex = graphicsFamily_;
    vkCheck(vkCreateCommandPool(device_, &pool, nullptr, &commandPool_), "create command pool");

    VkCommandBufferAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocate.commandPool = commandPool_;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = kMaxFramesInFlight;
    vkCheck(vkAllocateCommandBuffers(device_, &allocate, commandBuffers_.data()), "allocate command buffers");
}

void VkContext::createSync() {
    VkSemaphoreCreateInfo semaphore{};
    semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    VkFenceCreateInfo fence{};
    fence.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;

    for (uint32_t index = 0; index < kMaxFramesInFlight; ++index) {
        vkCheck(vkCreateSemaphore(device_, &semaphore, nullptr, &imageAvailable_[index]), "create image semaphore");
        vkCheck(vkCreateSemaphore(device_, &semaphore, nullptr, &renderFinished_[index]), "create render semaphore");
        vkCheck(vkCreateFence(device_, &fence, nullptr, &inFlight_[index]), "create frame fence");
    }
    imagesInFlight_.assign(images_.size(), VK_NULL_HANDLE);
    frameIndex_ = 0;
}

void VkContext::cleanupSwapchain() {
    for (VkFramebuffer framebuffer : framebuffers_) {
        vkDestroyFramebuffer(device_, framebuffer, nullptr);
    }
    framebuffers_.clear();
    for (VkImageView view : imageViews_) {
        vkDestroyImageView(device_, view, nullptr);
    }
    imageViews_.clear();
    images_.clear();
    if (swapchain_ != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(device_, swapchain_, nullptr);
        swapchain_ = VK_NULL_HANDLE;
    }
}

void VkContext::destroySync() {
    if (device_ == VK_NULL_HANDLE) {
        return;
    }
    for (uint32_t index = 0; index < kMaxFramesInFlight; ++index) {
        if (imageAvailable_[index] != VK_NULL_HANDLE) {
            vkDestroySemaphore(device_, imageAvailable_[index], nullptr);
            imageAvailable_[index] = VK_NULL_HANDLE;
        }
        if (renderFinished_[index] != VK_NULL_HANDLE) {
            vkDestroySemaphore(device_, renderFinished_[index], nullptr);
            renderFinished_[index] = VK_NULL_HANDLE;
        }
        if (inFlight_[index] != VK_NULL_HANDLE) {
            vkDestroyFence(device_, inFlight_[index], nullptr);
            inFlight_[index] = VK_NULL_HANDLE;
        }
    }
    imagesInFlight_.clear();
}

void VkContext::recreateSwapchain() {
    waitUntilDrawable();
    vkDeviceWaitIdle(device_);
    cleanupSwapchain();
    createSwapchain();
    createImageViews();
    createFramebuffers();
    destroySync();
    createSync();
}

void VkContext::waitUntilDrawable() {
    int width = 0;
    int height = 0;
    glfwGetFramebufferSize(window_, &width, &height);
    while (width == 0 || height == 0) {
        glfwGetFramebufferSize(window_, &width, &height);
        glfwWaitEvents();
    }
}

VkSurfaceFormatKHR VkContext::chooseSurfaceFormat(const std::vector<VkSurfaceFormatKHR>& formats) const {
    if (formats.size() == 1 && formats[0].format == VK_FORMAT_UNDEFINED) {
        VkSurfaceFormatKHR chosen{};
        chosen.format = VK_FORMAT_B8G8R8A8_SRGB;
        chosen.colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        return chosen;
    }

    const VkFormat preferred[] = {
        VK_FORMAT_B8G8R8A8_SRGB,
        VK_FORMAT_R8G8B8A8_SRGB,
        VK_FORMAT_B8G8R8A8_UNORM,
        VK_FORMAT_R8G8B8A8_UNORM,
    };
    for (VkFormat format : preferred) {
        if (swapchainFormat_ != VK_FORMAT_UNDEFINED && format != swapchainFormat_) {
            continue;
        }
        for (const VkSurfaceFormatKHR& candidate : formats) {
            if (candidate.format == format && candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                return candidate;
            }
        }
    }
    if (swapchainFormat_ != VK_FORMAT_UNDEFINED) {
        for (const VkSurfaceFormatKHR& candidate : formats) {
            if (candidate.format == swapchainFormat_) {
                return candidate;
            }
        }
    }
    return formats.at(0);
}

VkPresentModeKHR VkContext::choosePresentMode(const std::vector<VkPresentModeKHR>& modes) const {
    for (VkPresentModeKHR preferred : kPresentModePreference) {
        for (VkPresentModeKHR mode : modes) {
            if (mode == preferred) {
                return mode;
            }
        }
    }
    return VK_PRESENT_MODE_FIFO_KHR;
}

VkExtent2D VkContext::chooseExtent(const VkSurfaceCapabilitiesKHR& caps) const {
    if (caps.currentExtent.width != std::numeric_limits<uint32_t>::max()) {
        return caps.currentExtent;
    }
    int width = 0;
    int height = 0;
    glfwGetFramebufferSize(window_, &width, &height);
    VkExtent2D extent{};
    extent.width = static_cast<uint32_t>(std::max(width, 0));
    extent.height = static_cast<uint32_t>(std::max(height, 0));
    extent.width = std::clamp(extent.width, caps.minImageExtent.width, caps.maxImageExtent.width);
    extent.height = std::clamp(extent.height, caps.minImageExtent.height, caps.maxImageExtent.height);
    return extent;
}

}  // namespace toy
