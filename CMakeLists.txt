cmake_minimum_required(VERSION 3.20)

project(vulkan_toy LANGUAGES CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Debug or Release" FORCE)
    set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS Debug Release RelWithDebInfo MinSizeRel)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Vulkan REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

find_program(VULKAN_TOY_GLSLC glslc
    HINTS "$ENV{VULKAN_SDK}/bin" "${Vulkan_GLSLC_EXECUTABLE}")
find_program(VULKAN_TOY_GLSLANG glslangValidator
    HINTS "$ENV{VULKAN_SDK}/bin" "${Vulkan_GLSLANG_VALIDATOR_EXECUTABLE}")

if(VULKAN_TOY_GLSLC)
    set(VULKAN_TOY_SHADER_COMPILER "${VULKAN_TOY_GLSLC}")
    set(VULKAN_TOY_VERT_CMD "${VULKAN_TOY_GLSLC}" "${CMAKE_SOURCE_DIR}/shaders/text.vert" -o)
    set(VULKAN_TOY_FRAG_CMD "${VULKAN_TOY_GLSLC}" "${CMAKE_SOURCE_DIR}/shaders/text.frag" -o)
elseif(VULKAN_TOY_GLSLANG)
    set(VULKAN_TOY_SHADER_COMPILER "${VULKAN_TOY_GLSLANG}")
    set(VULKAN_TOY_VERT_CMD "${VULKAN_TOY_GLSLANG}" -V "${CMAKE_SOURCE_DIR}/shaders/text.vert" -o)
    set(VULKAN_TOY_FRAG_CMD "${VULKAN_TOY_GLSLANG}" -V "${CMAKE_SOURCE_DIR}/shaders/text.frag" -o)
else()
    message(FATAL_ERROR
        "No SPIR-V compiler found. Install the Vulkan SDK (glslc) or the glslang-tools package (glslangValidator).")
endif()
message(STATUS "vulkan_toy SPIR-V compiler: ${VULKAN_TOY_SHADER_COMPILER}")

include(FetchContent)
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
# GLFW turns Wayland on when it sees the client library, then errors if
# wayland-scanner is missing. Skip Wayland unless the scanner is installed.
find_program(VULKAN_TOY_WAYLAND_SCANNER wayland-scanner)
if(UNIX AND NOT APPLE AND NOT VULKAN_TOY_WAYLAND_SCANNER)
    set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "" FORCE)
endif()
FetchContent_Declare(
    glfw
    GIT_REPOSITORY https://github.com/glfw/glfw.git
    GIT_TAG 3.4
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(glfw)

set(GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(TEXT_VERT_SPV "${GENERATED_DIR}/text.vert.spv")
set(TEXT_FRAG_SPV "${GENERATED_DIR}/text.frag.spv")
set(SHADERS_HPP "${GENERATED_DIR}/shaders.hpp")

if(NOT EXISTS "${CMAKE_SOURCE_DIR}/assets/fonts/Roboto-Regular.ttf")
    message(FATAL_ERROR "Bundled font is missing: assets/fonts/Roboto-Regular.ttf")
endif()

add_custom_command(
    OUTPUT "${TEXT_VERT_SPV}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${GENERATED_DIR}"
    COMMAND ${VULKAN_TOY_VERT_CMD} "${TEXT_VERT_SPV}"
    DEPENDS "${CMAKE_SOURCE_DIR}/shaders/text.vert"
    COMMENT "Compiling shaders/text.vert"
    VERBATIM
)
add_custom_command(
    OUTPUT "${TEXT_FRAG_SPV}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${GENERATED_DIR}"
    COMMAND ${VULKAN_TOY_FRAG_CMD} "${TEXT_FRAG_SPV}"
    DEPENDS "${CMAKE_SOURCE_DIR}/shaders/text.frag"
    COMMENT "Compiling shaders/text.frag"
    VERBATIM
)
add_custom_command(
    OUTPUT "${SHADERS_HPP}"
    COMMAND ${Python3_EXECUTABLE} "${CMAKE_SOURCE_DIR}/tools/embed_spv.py"
            "${SHADERS_HPP}"
            text_vert_spv "${TEXT_VERT_SPV}"
            text_frag_spv "${TEXT_FRAG_SPV}"
    DEPENDS "${TEXT_VERT_SPV}" "${TEXT_FRAG_SPV}" "${CMAKE_SOURCE_DIR}/tools/embed_spv.py"
    COMMENT "Embedding SPIR-V"
    VERBATIM
)
add_custom_target(vulkan_toy_shaders DEPENDS "${SHADERS_HPP}")

file(TO_CMAKE_PATH "${CMAKE_SOURCE_DIR}" VULKAN_TOY_SOURCE_DIR_FWD)

add_executable(vulkan_toy
    src/main.cpp
    src/vk_context.cpp
    src/text_renderer.cpp
    "${SHADERS_HPP}"
)
add_dependencies(vulkan_toy vulkan_toy_shaders)

target_include_directories(vulkan_toy PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${GENERATED_DIR}"
)
target_include_directories(vulkan_toy SYSTEM PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb"
)
target_compile_definitions(vulkan_toy PRIVATE
    VK_ENABLE_BETA_EXTENSIONS
    "VULKAN_TOY_SOURCE_DIR=\"${VULKAN_TOY_SOURCE_DIR_FWD}\""
)
target_link_libraries(vulkan_toy PRIVATE Vulkan::Vulkan glfw)

if(MSVC)
    target_compile_options(vulkan_toy PRIVATE /W4 /permissive-)
else()
    target_compile_options(vulkan_toy PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_custom_command(TARGET vulkan_toy POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:vulkan_toy>/assets/fonts"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_SOURCE_DIR}/assets/fonts/Roboto-Regular.ttf"
            "$<TARGET_FILE_DIR:vulkan_toy>/assets/fonts/Roboto-Regular.ttf"
    VERBATIM
)
