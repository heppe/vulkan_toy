#pragma once

#ifndef VK_ENABLE_BETA_EXTENSIONS
#define VK_ENABLE_BETA_EXTENSIONS
#endif
#include <vulkan/vulkan.h>

#include <stdexcept>
#include <string>

namespace toy {

const char* vkResultName(VkResult result);

inline void vkCheck(VkResult result, const char* what) {
    if (result != VK_SUCCESS) {
        throw std::runtime_error(std::string(what) + " failed (" + vkResultName(result) + ")");
    }
}

}  // namespace toy
