#include "text_renderer.hpp"

#include "shaders.hpp"
#include "vk_check.hpp"

#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <utility>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wmissing-field-initializers"
#pragma clang diagnostic ignored "-Wcast-qual"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#pragma GCC diagnostic ignored "-Wcast-qual"
#endif

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace {

struct PushConstants {
    float width;
    float height;
};

static_assert(sizeof(PushConstants) == 8, "text push constants are a vec2");

std::vector<unsigned char> readBinary(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("failed to open " + path.string());
    }
    input.seekg(0, std::ios::end);
    const std::streamoff length = input.tellg();
    if (length <= 0) {
        throw std::runtime_error("font file is empty: " + path.string());
    }
    input.seekg(0, std::ios::beg);
    std::vector<unsigned char> bytes(static_cast<size_t>(length));
    input.read(reinterpret_cast<char*>(bytes.data()), length);
    if (!input) {
        throw std::runtime_error("failed to read " + path.string());
    }
    return bytes;
}

std::optional<uint32_t> findMemoryType(const VkPhysicalDeviceMemoryProperties& props,
                                       uint32_t typeFilter,
                                       VkMemoryPropertyFlags flags) {
    for (uint32_t index = 0; index < props.memoryTypeCount; ++index) {
        const bool typeMatches = (typeFilter & (1u << index)) != 0;
        const bool flagsMatch = (props.memoryTypes[index].propertyFlags & flags) == flags;
        if (typeMatches && flagsMatch) {
            return index;
        }
    }
    return std::nullopt;
}

void transitionImage(VkCommandBuffer command,
                     VkImage image,
                     VkImageLayout oldLayout,
                     VkImageLayout newLayout,
                     VkAccessFlags srcAccess,
                     VkAccessFlags dstAccess,
                     VkPipelineStageFlags srcStage,
                     VkPipelineStageFlags dstStage) {
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask = srcAccess;
    barrier.dstAccessMask = dstAccess;
    barrier.oldLayout = oldLayout;
    barrier.newLayout = newLayout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    barrier.subresourceRange.levelCount = 1;
    barrier.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(command, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

uint32_t decodeUtf8(std::string_view text, size_t& index) {
    if (index >= text.size()) {
        return 0;
    }
    const uint32_t c0 = static_cast<unsigned char>(text[index++]);
    if (c0 < 0x80u) {
        return c0;
    }
    auto continuation = [&]() -> uint32_t {
        if (index >= text.size()) {
            return 0;
        }
        return static_cast<unsigned char>(text[index++]);
    };
    if ((c0 & 0xE0u) == 0xC0u) {
        const uint32_t c1 = continuation();
        if ((c1 & 0xC0u) != 0x80u) {
            return '?';
        }
        return ((c0 & 0x1Fu) << 6) | (c1 & 0x3Fu);
    }
    if ((c0 & 0xF0u) == 0xE0u) {
        const uint32_t c1 = continuation();
        const uint32_t c2 = continuation();
        if ((c1 & 0xC0u) != 0x80u || (c2 & 0xC0u) != 0x80u) {
            return '?';
        }
        return ((c0 & 0x0Fu) << 12) | ((c1 & 0x3Fu) << 6) | (c2 & 0x3Fu);
    }
    if ((c0 & 0xF8u) == 0xF0u) {
        const uint32_t c1 = continuation();
        const uint32_t c2 = continuation();
        const uint32_t c3 = continuation();
        if ((c1 & 0xC0u) != 0x80u || (c2 & 0xC0u) != 0x80u || (c3 & 0xC0u) != 0x80u) {
            return '?';
        }
        return ((c0 & 0x07u) << 18) | ((c1 & 0x3Fu) << 12) | ((c2 & 0x3Fu) << 6) | (c3 & 0x3Fu);
    }
    return '?';
}

VkShaderModule createShaderModule(VkDevice device, const uint32_t* code, size_t bytes) {
    VkShaderModuleCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = bytes;
    info.pCode = code;
    VkShaderModule module = VK_NULL_HANDLE;
    toy::vkCheck(vkCreateShaderModule(device, &info, nullptr, &module), "create shader module");
    return module;
}

}  // namespace

namespace toy {

TextRenderer::~TextRenderer() {
    if (device_ == VK_NULL_HANDLE) {
        return;
    }
    vkDeviceWaitIdle(device_);
    for (Slot& slot : slots_) {
        destroySlot(slot);
    }
    if (pipeline_ != VK_NULL_HANDLE) {
        vkDestroyPipeline(device_, pipeline_, nullptr);
    }
    if (pipelineLayout_ != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device_, pipelineLayout_, nullptr);
    }
    if (descriptorPool_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device_, descriptorPool_, nullptr);
    }
    if (setLayout_ != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device_, setLayout_, nullptr);
    }
    if (sampler_ != VK_NULL_HANDLE) {
        vkDestroySampler(device_, sampler_, nullptr);
    }
    if (imageView_ != VK_NULL_HANDLE) {
        vkDestroyImageView(device_, imageView_, nullptr);
    }
    if (image_ != VK_NULL_HANDLE) {
        vkDestroyImage(device_, image_, nullptr);
    }
    if (imageMemory_ != VK_NULL_HANDLE) {
        vkFreeMemory(device_, imageMemory_, nullptr);
    }
}

void TextRenderer::init(VkContext& context, const std::filesystem::path& fontPath) {
    if (device_ != VK_NULL_HANDLE) {
        throw std::runtime_error("TextRenderer::init called twice");
    }
    device_ = context.device();
    memoryProperties_ = context.memoryProperties();

    std::vector<unsigned char> pixels;
    int atlasDim = 0;
    bakeFont(fontPath, pixels, atlasDim);
    createAtlas(context, pixels, atlasDim);
    createDescriptors();
    createPipeline(context.renderPass());
    vertices_.reserve(1024);
    for (Slot& slot : slots_) {
        createSlot(slot, 8192);
    }
    std::cout << "vulkan_toy: atlas " << atlasDim << "x" << atlasDim << " R8, font " << fontPath.string()
              << std::endl;
}

void TextRenderer::bakeFont(const std::filesystem::path& fontPath,
                            std::vector<unsigned char>& pixels,
                            int& atlasDim) {
    const std::vector<unsigned char> fontBytes = readBinary(fontPath);
    stbtt_fontinfo font{};
    const int offset = stbtt_GetFontOffsetForIndex(fontBytes.data(), 0);
    if (offset < 0 || stbtt_InitFont(&font, fontBytes.data(), offset) == 0) {
        throw std::runtime_error("could not parse TrueType font: " + fontPath.string());
    }

    int ascent = 0;
    int descent = 0;
    int lineGap = 0;
    stbtt_GetFontVMetrics(&font, &ascent, &descent, &lineGap);
    const float scale = stbtt_ScaleForPixelHeight(&font, kBakedPixelHeight);
    ascent_ = static_cast<float>(ascent) * scale;
    lineHeight_ = static_cast<float>(ascent - descent + lineGap) * scale;

    std::vector<stbtt_packedchar> packed(static_cast<size_t>(kGlyphCount));
    atlasDim = 0;
    for (int dim : {1024, 2048}) {
        pixels.assign(static_cast<size_t>(dim) * static_cast<size_t>(dim), 0);
        stbtt_pack_context pack{};
        if (stbtt_PackBegin(&pack, pixels.data(), dim, dim, dim, 1, nullptr) == 0) {
            continue;
        }
        stbtt_PackSetOversampling(&pack, 2, 2);
        const int packedOk = stbtt_PackFontRange(&pack,
                                                  fontBytes.data(),
                                                  0,
                                                  kBakedPixelHeight,
                                                  kFirstCodepoint,
                                                  kGlyphCount,
                                                  packed.data());
        stbtt_PackEnd(&pack);
        if (packedOk != 0) {
            atlasDim = dim;
            break;
        }
    }
    if (atlasDim == 0) {
        throw std::runtime_error("failed to pack glyph atlas from " + fontPath.string());
    }

    glyphs_.resize(static_cast<size_t>(kGlyphCount));
    const float invWidth = 1.f / static_cast<float>(atlasDim);
    const float invHeight = 1.f / static_cast<float>(atlasDim);
    for (int index = 0; index < kGlyphCount; ++index) {
        const stbtt_packedchar& source = packed[static_cast<size_t>(index)];
        BakedGlyph& glyph = glyphs_[static_cast<size_t>(index)];
        glyph.xoff = source.xoff;
        glyph.yoff = source.yoff;
        glyph.xoff2 = source.xoff2;
        glyph.yoff2 = source.yoff2;
        glyph.xadvance = source.xadvance;
        glyph.u0 = static_cast<float>(source.x0) * invWidth;
        glyph.v0 = static_cast<float>(source.y0) * invHeight;
        glyph.u1 = static_cast<float>(source.x1) * invWidth;
        glyph.v1 = static_cast<float>(source.y1) * invHeight;
    }

    kern_.assign(static_cast<size_t>(kGlyphCount * kGlyphCount), 0.f);
    for (int left = 0; left < kGlyphCount; ++left) {
        for (int right = 0; right < kGlyphCount; ++right) {
            const int advance = stbtt_GetCodepointKernAdvance(
                &font, kFirstCodepoint + left, kFirstCodepoint + right);
            kern_[static_cast<size_t>(left * kGlyphCount + right)] = static_cast<float>(advance) * scale;
        }
    }
}

void TextRenderer::createAtlas(VkContext& context, const std::vector<unsigned char>& pixels, int atlasDim) {
    VkFormatProperties formatProps{};
    vkGetPhysicalDeviceFormatProperties(context.physicalDevice(), VK_FORMAT_R8_UNORM, &formatProps);
    const VkFormatFeatureFlags needed = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    if ((formatProps.optimalTilingFeatures & needed) != needed) {
        throw std::runtime_error("VK_FORMAT_R8_UNORM cannot be used as a sampled atlas");
    }

    VkImageCreateInfo imageInfo{};
    imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = VK_FORMAT_R8_UNORM;
    imageInfo.extent.width = static_cast<uint32_t>(atlasDim);
    imageInfo.extent.height = static_cast<uint32_t>(atlasDim);
    imageInfo.extent.depth = 1;
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    vkCheck(vkCreateImage(device_, &imageInfo, nullptr, &image_), "create atlas image");

    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(device_, image_, &requirements);
    std::optional<uint32_t> imageType =
        findMemoryType(memoryProperties_, requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (!imageType) {
        imageType = findMemoryType(memoryProperties_, requirements.memoryTypeBits, 0);
    }
    if (!imageType) {
        throw std::runtime_error("no memory type for the atlas image");
    }
    VkMemoryAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = *imageType;
    vkCheck(vkAllocateMemory(device_, &allocate, nullptr, &imageMemory_), "allocate atlas image memory");
    vkCheck(vkBindImageMemory(device_, image_, imageMemory_, 0), "bind atlas image memory");

    VkBuffer staging = VK_NULL_HANDLE;
    VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size = pixels.size();
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    vkCheck(vkCreateBuffer(device_, &bufferInfo, nullptr, &staging), "create atlas staging buffer");

    VkMemoryRequirements stagingRequirements{};
    vkGetBufferMemoryRequirements(device_, staging, &stagingRequirements);
    std::optional<uint32_t> stagingType = findMemoryType(memoryProperties_,
                                                        stagingRequirements.memoryTypeBits,
                                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    bool stagingCoherent = true;
    if (!stagingType) {
        stagingCoherent = false;
        stagingType = findMemoryType(memoryProperties_, stagingRequirements.memoryTypeBits,
                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    }
    if (!stagingType) {
        vkDestroyBuffer(device_, staging, nullptr);
        throw std::runtime_error("no host-visible memory for the atlas upload");
    }
    VkMemoryAllocateInfo stagingAllocate{};
    stagingAllocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    stagingAllocate.allocationSize = stagingRequirements.size;
    stagingAllocate.memoryTypeIndex = *stagingType;
    vkCheck(vkAllocateMemory(device_, &stagingAllocate, nullptr, &stagingMemory), "allocate atlas staging memory");
    vkCheck(vkBindBufferMemory(device_, staging, stagingMemory, 0), "bind atlas staging memory");

    void* mapped = nullptr;
    vkCheck(vkMapMemory(device_, stagingMemory, 0, pixels.size(), 0, &mapped), "map atlas staging memory");
    std::memcpy(mapped, pixels.data(), pixels.size());
    if (!stagingCoherent) {
        VkMappedMemoryRange range{};
        range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
        range.memory = stagingMemory;
        range.offset = 0;
        range.size = VK_WHOLE_SIZE;
        vkCheck(vkFlushMappedMemoryRanges(device_, 1, &range), "flush atlas staging memory");
    }
    vkUnmapMemory(device_, stagingMemory);

    const uint32_t dim = static_cast<uint32_t>(atlasDim);
    context.submitImmediate([&](VkCommandBuffer command) {
        transitionImage(command,
                        image_,
                        VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        0,
                        VK_ACCESS_TRANSFER_WRITE_BIT,
                        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                        VK_PIPELINE_STAGE_TRANSFER_BIT);
        VkBufferImageCopy copy{};
        copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copy.imageSubresource.layerCount = 1;
        copy.imageExtent = {dim, dim, 1};
        vkCmdCopyBufferToImage(command, staging, image_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
        transitionImage(command,
                        image_,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_ACCESS_TRANSFER_WRITE_BIT,
                        VK_ACCESS_SHADER_READ_BIT,
                        VK_PIPELINE_STAGE_TRANSFER_BIT,
                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    });

    vkDestroyBuffer(device_, staging, nullptr);
    vkFreeMemory(device_, stagingMemory, nullptr);

    VkImageViewCreateInfo view{};
    view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view.image = image_;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = VK_FORMAT_R8_UNORM;
    view.components.r = VK_COMPONENT_SWIZZLE_IDENTITY;
    view.components.g = VK_COMPONENT_SWIZZLE_IDENTITY;
    view.components.b = VK_COMPONENT_SWIZZLE_IDENTITY;
    view.components.a = VK_COMPONENT_SWIZZLE_IDENTITY;
    view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    view.subresourceRange.levelCount = 1;
    view.subresourceRange.layerCount = 1;
    vkCheck(vkCreateImageView(device_, &view, nullptr, &imageView_), "create atlas image view");

    VkSamplerCreateInfo sampler{};
    sampler.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sampler.magFilter = VK_FILTER_LINEAR;
    sampler.minFilter = VK_FILTER_LINEAR;
    sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sampler.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler.mipLodBias = 0.f;
    sampler.anisotropyEnable = VK_FALSE;
    sampler.maxAnisotropy = 1.f;
    sampler.compareEnable = VK_FALSE;
    sampler.compareOp = VK_COMPARE_OP_ALWAYS;
    sampler.minLod = 0.f;
    sampler.maxLod = 0.f;
    sampler.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    sampler.unnormalizedCoordinates = VK_FALSE;
    vkCheck(vkCreateSampler(device_, &sampler, nullptr, &sampler_), "create atlas sampler");
}

void TextRenderer::createDescriptors() {
    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo layout{};
    layout.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layout.bindingCount = 1;
    layout.pBindings = &binding;
    vkCheck(vkCreateDescriptorSetLayout(device_, &layout, nullptr, &setLayout_), "create descriptor set layout");

    VkDescriptorPoolSize poolSize{};
    poolSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    poolSize.descriptorCount = 1;
    VkDescriptorPoolCreateInfo pool{};
    pool.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pool.maxSets = 1;
    pool.poolSizeCount = 1;
    pool.pPoolSizes = &poolSize;
    vkCheck(vkCreateDescriptorPool(device_, &pool, nullptr, &descriptorPool_), "create descriptor pool");

    VkDescriptorSetAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocate.descriptorPool = descriptorPool_;
    allocate.descriptorSetCount = 1;
    allocate.pSetLayouts = &setLayout_;
    vkCheck(vkAllocateDescriptorSets(device_, &allocate, &descriptorSet_), "allocate descriptor set");

    VkDescriptorImageInfo image{};
    image.sampler = sampler_;
    image.imageView = imageView_;
    image.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = descriptorSet_;
    write.dstBinding = 0;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image;
    vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
}

void TextRenderer::createPipeline(VkRenderPass renderPass) {
    VkShaderModule vertex = VK_NULL_HANDLE;
    VkShaderModule fragment = VK_NULL_HANDLE;
    try {
        vertex = createShaderModule(device_, text_vert_spv, sizeof(text_vert_spv));
        fragment = createShaderModule(device_, text_frag_spv, sizeof(text_frag_spv));

        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vertex;
        stages[0].pName = "main";
        stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fragment;
        stages[1].pName = "main";

        VkVertexInputBindingDescription binding{};
        binding.binding = 0;
        binding.stride = sizeof(Vertex);
        binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

        VkVertexInputAttributeDescription attributes[3]{};
        attributes[0].location = 0;
        attributes[0].binding = 0;
        attributes[0].format = VK_FORMAT_R32G32_SFLOAT;
        attributes[0].offset = offsetof(Vertex, x);
        attributes[1].location = 1;
        attributes[1].binding = 0;
        attributes[1].format = VK_FORMAT_R32G32_SFLOAT;
        attributes[1].offset = offsetof(Vertex, u);
        attributes[2].location = 2;
        attributes[2].binding = 0;
        attributes[2].format = VK_FORMAT_R32G32B32A32_SFLOAT;
        attributes[2].offset = offsetof(Vertex, r);

        VkPipelineVertexInputStateCreateInfo vertexInput{};
        vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vertexInput.vertexBindingDescriptionCount = 1;
        vertexInput.pVertexBindingDescriptions = &binding;
        vertexInput.vertexAttributeDescriptionCount = 3;
        vertexInput.pVertexAttributeDescriptions = attributes;

        VkPipelineInputAssemblyStateCreateInfo assembly{};
        assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        VkPipelineViewportStateCreateInfo viewport{};
        viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewport.viewportCount = 1;
        viewport.scissorCount = 1;

        VkPipelineRasterizationStateCreateInfo raster{};
        raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = VK_CULL_MODE_NONE;
        raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        raster.lineWidth = 1.f;

        VkPipelineMultisampleStateCreateInfo multisample{};
        multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        VkPipelineDepthStencilStateCreateInfo depth{};
        depth.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;

        VkPipelineColorBlendAttachmentState blend{};
        blend.blendEnable = VK_TRUE;
        blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend.colorBlendOp = VK_BLEND_OP_ADD;
        blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend.alphaBlendOp = VK_BLEND_OP_ADD;
        blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                               VK_COLOR_COMPONENT_A_BIT;

        VkPipelineColorBlendStateCreateInfo blending{};
        blending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        blending.attachmentCount = 1;
        blending.pAttachments = &blend;

        const VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{};
        dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamic.dynamicStateCount = 2;
        dynamic.pDynamicStates = dynamicStates;

        VkPushConstantRange push{};
        push.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
        push.offset = 0;
        push.size = sizeof(PushConstants);

        VkPipelineLayoutCreateInfo layout{};
        layout.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        layout.setLayoutCount = 1;
        layout.pSetLayouts = &setLayout_;
        layout.pushConstantRangeCount = 1;
        layout.pPushConstantRanges = &push;
        vkCheck(vkCreatePipelineLayout(device_, &layout, nullptr, &pipelineLayout_), "create pipeline layout");

        VkGraphicsPipelineCreateInfo pipeline{};
        pipeline.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        pipeline.stageCount = 2;
        pipeline.pStages = stages;
        pipeline.pVertexInputState = &vertexInput;
        pipeline.pInputAssemblyState = &assembly;
        pipeline.pViewportState = &viewport;
        pipeline.pRasterizationState = &raster;
        pipeline.pMultisampleState = &multisample;
        pipeline.pDepthStencilState = &depth;
        pipeline.pColorBlendState = &blending;
        pipeline.pDynamicState = &dynamic;
        pipeline.layout = pipelineLayout_;
        pipeline.renderPass = renderPass;
        pipeline.subpass = 0;
        vkCheck(vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pipeline, nullptr, &pipeline_),
                "create text pipeline");
    } catch (...) {
        if (vertex != VK_NULL_HANDLE) {
            vkDestroyShaderModule(device_, vertex, nullptr);
        }
        if (fragment != VK_NULL_HANDLE) {
            vkDestroyShaderModule(device_, fragment, nullptr);
        }
        throw;
    }
    vkDestroyShaderModule(device_, vertex, nullptr);
    vkDestroyShaderModule(device_, fragment, nullptr);
}

void TextRenderer::createSlot(Slot& slot, uint32_t capacity) {
    VkBufferCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = static_cast<VkDeviceSize>(capacity) * sizeof(Vertex);
    info.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    vkCheck(vkCreateBuffer(device_, &info, nullptr, &slot.buffer), "create text vertex buffer");

    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(device_, slot.buffer, &requirements);
    std::optional<uint32_t> type = findMemoryType(memoryProperties_,
                                                 requirements.memoryTypeBits,
                                                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                     VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    slot.coherent = true;
    if (!type) {
        slot.coherent = false;
        type = findMemoryType(memoryProperties_, requirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
    }
    if (!type) {
        throw std::runtime_error("no host-visible memory for text vertices");
    }

    VkMemoryAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocate.allocationSize = requirements.size;
    allocate.memoryTypeIndex = *type;
    vkCheck(vkAllocateMemory(device_, &allocate, nullptr, &slot.memory), "allocate text vertex memory");
    vkCheck(vkBindBufferMemory(device_, slot.buffer, slot.memory, 0), "bind text vertex memory");

    void* mapped = nullptr;
    vkCheck(vkMapMemory(device_, slot.memory, 0, info.size, 0, &mapped), "map text vertex memory");
    slot.mapped = static_cast<Vertex*>(mapped);
    slot.capacity = capacity;
}

void TextRenderer::destroySlot(Slot& slot) {
    if (device_ == VK_NULL_HANDLE) {
        return;
    }
    if (slot.mapped != nullptr && slot.memory != VK_NULL_HANDLE) {
        vkUnmapMemory(device_, slot.memory);
        slot.mapped = nullptr;
    }
    if (slot.buffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(device_, slot.buffer, nullptr);
        slot.buffer = VK_NULL_HANDLE;
    }
    if (slot.memory != VK_NULL_HANDLE) {
        vkFreeMemory(device_, slot.memory, nullptr);
        slot.memory = VK_NULL_HANDLE;
    }
    slot.capacity = 0;
    slot.coherent = false;
}

void TextRenderer::pushQuad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, Color color) {
    const Vertex quad[6] = {
        {x0, y0, u0, v0, color.r, color.g, color.b, color.a},
        {x1, y0, u1, v0, color.r, color.g, color.b, color.a},
        {x1, y1, u1, v1, color.r, color.g, color.b, color.a},
        {x0, y0, u0, v0, color.r, color.g, color.b, color.a},
        {x1, y1, u1, v1, color.r, color.g, color.b, color.a},
        {x0, y1, u0, v1, color.r, color.g, color.b, color.a},
    };
    vertices_.insert(vertices_.end(), std::begin(quad), std::end(quad));
}

void TextRenderer::draw(std::string_view text, float x, float top, float pixelHeight, Color color) {
    if (text.empty() || pixelHeight <= 0.f || glyphs_.empty()) {
        return;
    }
    const float scale = pixelHeight / kBakedPixelHeight;
    const float baseline0 = top + ascent_ * scale;
    const float lineStep = lineHeight_ * scale;
    float pen = 0.f;
    int line = 0;
    int previous = -1;

    for (size_t index = 0; index < text.size();) {
        const uint32_t codepoint = decodeUtf8(text, index);
        if (codepoint == '\n') {
            pen = 0.f;
            previous = -1;
            ++line;
            continue;
        }
        if (codepoint == '\r') {
            continue;
        }
        if (codepoint == '\t') {
            pen += glyphs_[0].xadvance * 4.f;
            previous = -1;
            continue;
        }

        int glyphIndex = static_cast<int>(codepoint) - kFirstCodepoint;
        if (glyphIndex < 0 || glyphIndex >= kGlyphCount) {
            glyphIndex = static_cast<int>('?') - kFirstCodepoint;
        }
        if (previous >= 0) {
            pen += kern_[static_cast<size_t>(previous * kGlyphCount + glyphIndex)];
        }
        const BakedGlyph& glyph = glyphs_[static_cast<size_t>(glyphIndex)];
        const float baseline = baseline0 + static_cast<float>(line) * lineStep;
        const float x0 = x + (pen + glyph.xoff) * scale;
        const float y0 = baseline + glyph.yoff * scale;
        const float x1 = x + (pen + glyph.xoff2) * scale;
        const float y1 = baseline + glyph.yoff2 * scale;
        if (x1 > x0 && y1 > y0) {
            pushQuad(x0, y0, x1, y1, glyph.u0, glyph.v0, glyph.u1, glyph.v1, color);
        }
        pen += glyph.xadvance;
        previous = glyphIndex;
    }
}

void TextRenderer::flush(const FrameInfo& frame) {
    if (vertices_.empty()) {
        return;
    }
    if (frame.extent.width == 0 || frame.extent.height == 0) {
        vertices_.clear();
        return;
    }
    if (frame.frameIndex >= VkContext::kMaxFramesInFlight) {
        throw std::runtime_error("text flush frame index is out of range");
    }

    Slot& slot = slots_[frame.frameIndex];
    if (slot.capacity < vertices_.size()) {
        uint32_t capacity = slot.capacity == 0 ? 8192u : slot.capacity;
        while (capacity < vertices_.size()) {
            capacity *= 2u;
        }
        destroySlot(slot);
        createSlot(slot, capacity);
    }

    std::memcpy(slot.mapped, vertices_.data(), vertices_.size() * sizeof(Vertex));
    if (!slot.coherent) {
        VkMappedMemoryRange range{};
        range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
        range.memory = slot.memory;
        range.offset = 0;
        range.size = VK_WHOLE_SIZE;
        vkCheck(vkFlushMappedMemoryRanges(device_, 1, &range), "flush text vertex buffer");
    }

    const VkCommandBuffer command = frame.commandBuffer;
    vkCmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);

    VkViewport viewport{};
    viewport.width = static_cast<float>(frame.extent.width);
    viewport.height = static_cast<float>(frame.extent.height);
    viewport.minDepth = 0.f;
    viewport.maxDepth = 1.f;
    vkCmdSetViewport(command, 0, 1, &viewport);

    VkRect2D scissor{};
    scissor.extent = frame.extent;
    vkCmdSetScissor(command, 0, 1, &scissor);

    vkCmdBindDescriptorSets(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_, 0, 1, &descriptorSet_, 0, nullptr);

    PushConstants push{};
    push.width = static_cast<float>(frame.extent.width);
    push.height = static_cast<float>(frame.extent.height);
    vkCmdPushConstants(command, pipelineLayout_, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(push), &push);

    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(command, 0, 1, &slot.buffer, &offset);
    vkCmdDraw(command, static_cast<uint32_t>(vertices_.size()), 1, 0, 0);
    vertices_.clear();
}

}  // namespace toy
