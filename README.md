# vulkan_toy

A small C++20 Vulkan app that draws text into a window you drive yourself. The frame loop in `src/main.cpp` acquires a swapchain image, records a render pass, submits, and presents. Glyphs come from a TrueType atlas (`stb_truetype`) drawn as textured quads.

## Prerequisites

- CMake 3.20 or newer
- A C++20 compiler (g++ 9+, Clang 10+, or Visual Studio 2019+)
- Git, used once to fetch GLFW
- A Vulkan 1.3 SDK or distro packages that provide the loader headers and a SPIR-V compiler (`glslc` or `glslangValidator`)
- A Vulkan driver at run time. On macOS that is MoltenVK from the Vulkan SDK.

Debug builds turn on `VK_LAYER_KHRONOS_validation` when that layer is installed. Release builds leave it off.

### Linux

```bash
sudo apt install cmake g++ git libvulkan-dev glslang-tools \
  libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev
```

The X11 packages are there so the fetched GLFW can build. GLFW's Wayland backend is included when `wayland-scanner` is on `PATH`; otherwise the build uses X11. A driver such as `mesa-vulkan-drivers` (or your GPU package) is needed to run. `vulkan-validationlayers` is optional and used by Debug builds.

### macOS

Install the [Vulkan SDK](https://vulkan.lunarg.com/) and point the shell at it:

```bash
source "$HOME/VulkanSDK/<version>/setup-env.sh"
```

The app enables `VK_KHR_portability_enumeration` (and `VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR`) when the loader advertises it, which is what recent MoltenVK needs in order to list any device. If the chosen device exposes `VK_KHR_portability_subset`, that extension is enabled with its optional features left off: the renderer uses triangle lists, identity image swizzles, and a mip LOD bias of zero.

### Windows

Install CMake, Git, Visual Studio with the C++ workload, and the Vulkan SDK. Use a developer prompt so `cmake` and the SDK are on `PATH`.

## Build

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The first configure clones GLFW 3.4. Shaders are compiled to SPIR-V and embedded in the binary. Multi-config generators (Visual Studio) ignore `CMAKE_BUILD_TYPE`; pass `--config Release` to the build command instead.

A Debug configure requests validation layers. Reported validation errors are printed and, once the window closes, the process exits non-zero:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
```

## Run

```bash
./build/vulkan_toy
```

On Windows the executable is `build\Release\vulkan_toy.exe` (or `Debug`). Esc closes the window. Resize is handled. `VULKAN_TOY_FRAMES=120` exits after that many presented frames, which is useful for a smoke test.

The bundled font is copied next to the executable. If it is missing, the app tries a few system TrueType files (Liberation Sans, DejaVu Sans, Arial).

## Where to experiment

`src/main.cpp` is the scene. `text.draw` takes a top-left position in framebuffer pixels, an em size, and a linear color. Several sizes and colors are already on screen, including a smoothed FPS and frame-time line. Present-mode preference is the `kPresentModePreference` list at the top of `src/vk_context.cpp`. The clear color sits next to it. Vertex and fragment shaders are `shaders/text.vert` and `shaders/text.frag`; editing them and rebuilding recompiles SPIR-V.

## Layout

```
CMakeLists.txt          GLFW fetch, Vulkan, shader compile, SPIR-V embed
src/main.cpp            window loop, demo text, FPS
src/vk_context.*        instance, device, swapchain, sync, render pass
src/text_renderer.*     glyph atlas and quad pipeline
shaders/text.vert       pixel positions to NDC
shaders/text.frag       R8 coverage * vertex color
tools/embed_spv.py      packs compiled SPIR-V into a header
third_party/stb/        stb_truetype v1.28 (public domain)
assets/fonts/           Roboto Regular and its Apache-2.0 license
```

Roboto Regular is Copyright 2015 Google Inc. and distributed under the Apache License 2.0. See `assets/fonts/LICENSE.txt`.
