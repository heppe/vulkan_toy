#version 450

// Framebuffer pixel positions, origin at the top-left, y growing downward.
layout(location = 0) in vec2 inPosition;
layout(location = 1) in vec2 inUv;
layout(location = 2) in vec4 inColor;

layout(location = 0) out vec2 vUv;
layout(location = 1) out vec4 vColor;

layout(push_constant) uniform PushConstants {
    vec2 screen;
} pc;

void main() {
    // Vulkan NDC y=-1 is the top of the framebuffer.
    vec2 ndc = vec2(
        (inPosition.x / pc.screen.x) * 2.0 - 1.0,
        (inPosition.y / pc.screen.y) * 2.0 - 1.0);
    gl_Position = vec4(ndc, 0.0, 1.0);
    vUv = inUv;
    vColor = inColor;
}
