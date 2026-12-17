#include "text_renderer.hpp"
#include "vk_context.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

namespace {

std::filesystem::path executableDirectory() {
#if defined(_WIN32)
    std::wstring buffer(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            throw std::runtime_error("GetModuleFileNameW failed");
        }
        if (length < buffer.size() - 1) {
            buffer.resize(length);
            break;
        }
        buffer.resize(buffer.size() * 2);
    }
    return std::filesystem::path(buffer).parent_path();
#elif defined(__APPLE__)
    std::string buffer(1024, '\0');
    uint32_t size = static_cast<uint32_t>(buffer.size());
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) {
        buffer.resize(size);
        if (_NSGetExecutablePath(buffer.data(), &size) != 0) {
            throw std::runtime_error("_NSGetExecutablePath failed");
        }
    }
    return std::filesystem::weakly_canonical(std::filesystem::path(buffer.c_str())).parent_path();
#else
    return std::filesystem::canonical("/proc/self/exe").parent_path();
#endif
}

std::filesystem::path locateFont() {
    std::vector<std::filesystem::path> candidates;
    const std::filesystem::path executable = executableDirectory();
    candidates.push_back(executable / "assets/fonts/Roboto-Regular.ttf");
#ifdef VULKAN_TOY_SOURCE_DIR
    candidates.push_back(std::filesystem::path(VULKAN_TOY_SOURCE_DIR) / "assets/fonts/Roboto-Regular.ttf");
#endif
    candidates.push_back("assets/fonts/Roboto-Regular.ttf");
    candidates.emplace_back("/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf");
    candidates.emplace_back("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
    candidates.emplace_back("/usr/share/fonts/TTF/DejaVuSans.ttf");
    candidates.emplace_back("/System/Library/Fonts/Supplemental/Arial.ttf");
    candidates.emplace_back("/Library/Fonts/Arial.ttf");
    candidates.emplace_back("C:/Windows/Fonts/arial.ttf");

    for (const std::filesystem::path& candidate : candidates) {
        std::error_code error;
        if (std::filesystem::is_regular_file(candidate, error)) {
            return candidate;
        }
    }
    throw std::runtime_error(
        "could not find a TrueType font. Expected assets/fonts/Roboto-Regular.ttf next to the executable.");
}

std::string format1(double value) {
    std::ostringstream stream;
    stream.setf(std::ios::fixed);
    stream.precision(1);
    stream << value;
    return stream.str();
}

int frameLimitFromEnv() {
    const char* value = std::getenv("VULKAN_TOY_FRAMES");
    if (value == nullptr || value[0] == '\0') {
        return 0;
    }
    return std::atoi(value);
}

void run(toy::VkContext& context, toy::TextRenderer& text) {
    const int frameLimit = frameLimitFromEnv();
    const std::string gpuLine = "GPU  " + context.deviceName();

    double previous = glfwGetTime();
    double accum = 0.0;
    int samples = 0;
    double fps = 0.0;
    double frameMs = 0.0;
    bool haveSample = false;
    int presented = 0;

    // The frame loop is the part to edit. Poll, acquire, record, submit, present.
    // draw() only queues glyphs; flush() uploads the quads inside the render pass.
    while (!context.shouldClose()) {
        context.pollEvents();
        if (glfwGetKey(context.window(), GLFW_KEY_ESCAPE) == GLFW_PRESS) {
            glfwSetWindowShouldClose(context.window(), GLFW_TRUE);
            continue;
        }

        const double now = glfwGetTime();
        accum += now - previous;
        previous = now;
        ++samples;
        if (accum >= 0.25) {
            fps = static_cast<double>(samples) / accum;
            frameMs = (accum / static_cast<double>(samples)) * 1000.0;
            accum = 0.0;
            samples = 0;
            haveSample = true;
        }

        auto frame = context.beginFrame();
        if (!frame) {
            glfwWaitEventsTimeout(0.01);
            continue;
        }

        const float scale = context.contentScale();
        const float x = 56.f * scale;
        float y = 48.f * scale;
        const std::string fpsLine = haveSample ? format1(fps) + " fps    " + format1(frameMs) + " ms" : "-- fps";

        context.beginRenderPass(*frame);
        text.draw("vulkan_toy", x, y, 64.f * scale, toy::Color{0.94f, 0.96f, 1.f});
        y += 84.f * scale;
        text.draw("Explicit Vulkan text rendering", x, y, 32.f * scale, toy::Color{0.55f, 0.82f, 0.96f});
        y += 48.f * scale;
        text.draw("Glyph atlas baked with stb_truetype, drawn as quads.\n"
                  "Change this scene in src/main.cpp.",
                  x,
                  y,
                  22.f * scale,
                  toy::Color{0.62f, 0.66f, 0.72f});
        y += 72.f * scale;
        text.draw(gpuLine, x, y, 22.f * scale, toy::Color{0.76f, 0.70f, 0.96f});

        const float footer = 28.f * scale;
        const float footerY =
            std::max(0.f, static_cast<float>(frame->extent.height) - footer - 36.f * scale);
        text.draw("Esc to close", x, footerY - 36.f * scale, 20.f * scale, toy::Color{0.45f, 0.86f, 0.68f});
        text.draw(fpsLine, x, footerY, footer, toy::Color{1.f, 0.78f, 0.38f});

        text.flush(*frame);
        context.endRenderPass(*frame);
        context.endFrame(*frame);

        ++presented;
        if (frameLimit > 0 && presented >= frameLimit) {
            break;
        }
    }
}

}  // namespace

int main() {
    try {
        toy::VkContext context;
        context.init(1280, 720, "vulkan_toy");

        toy::TextRenderer text;
        text.init(context, locateFont());

        run(context, text);
    } catch (const std::exception& error) {
        std::cerr << "vulkan_toy: " << error.what() << '\n';
        return EXIT_FAILURE;
    }

    const int errors = toy::validationErrorCount();
    if (errors > 0) {
        std::cerr << "vulkan_toy: " << errors << " validation error(s)\n";
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
