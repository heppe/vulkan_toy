#pragma once

#include "vk_context.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string_view>
#include <vector>

namespace toy {

// Linear RGBA. The swapchain is sRGB, so these values are written as light, not encoded bytes.
struct Color {
    float r = 1.f;
    float g = 1.f;
    float b = 1.f;
    float a = 1.f;
};

// Bakes an ASCII glyph atlas from a TTF and draws it as alpha-blended quads.
// draw() appends glyphs; flush() uploads them and must be called inside the render pass.
class TextRenderer {
public:
    static constexpr int kFirstCodepoint = 32;
    static constexpr int kGlyphCount = 95;
    static constexpr float kBakedPixelHeight = 64.f;

    TextRenderer() = default;
    ~TextRenderer();

    TextRenderer(const TextRenderer&) = delete;
    TextRenderer& operator=(const TextRenderer&) = delete;

    void init(VkContext& context, const std::filesystem::path& fontPath);

    // `x` and `top` are framebuffer pixels. `top` is the top of the first line.
    // `pixelHeight` is the em size; the atlas is scaled from kBakedPixelHeight.
    // '\n' starts a new line and '\t' advances four spaces. Non-ASCII codepoints
    // are drawn as '?'.
    void draw(std::string_view text, float x, float top, float pixelHeight, Color color);
    void flush(const FrameInfo& frame);

private:
    struct Vertex {
        float x;
        float y;
        float u;
        float v;
        float r;
        float g;
        float b;
        float a;
    };

    struct BakedGlyph {
        float xoff = 0.f;
        float yoff = 0.f;
        float xoff2 = 0.f;
        float yoff2 = 0.f;
        float u0 = 0.f;
        float v0 = 0.f;
        float u1 = 0.f;
        float v1 = 0.f;
        float xadvance = 0.f;
    };

    struct Slot {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        Vertex* mapped = nullptr;
        uint32_t capacity = 0;
        bool coherent = false;
    };

    void bakeFont(const std::filesystem::path& fontPath, std::vector<unsigned char>& pixels, int& atlasDim);
    void createAtlas(VkContext& context, const std::vector<unsigned char>& pixels, int atlasDim);
    void createDescriptors();
    void createPipeline(VkRenderPass renderPass);
    void createSlot(Slot& slot, uint32_t capacity);
    void destroySlot(Slot& slot);
    void pushQuad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, Color color);

    VkDevice device_ = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties memoryProperties_{};
    VkImage image_ = VK_NULL_HANDLE;
    VkDeviceMemory imageMemory_ = VK_NULL_HANDLE;
    VkImageView imageView_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
    VkDescriptorSet descriptorSet_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;

    std::array<Slot, VkContext::kMaxFramesInFlight> slots_{};
    std::vector<Vertex> vertices_;
    std::vector<BakedGlyph> glyphs_;
    std::vector<float> kern_;
    float ascent_ = 0.f;
    float lineHeight_ = 0.f;
};

}  // namespace toy
