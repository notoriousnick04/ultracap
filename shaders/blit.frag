#version 450

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;

layout(binding = 0) uniform sampler2D video;

layout(push_constant) uniform Constants {
    vec4 rect; // x, y, width, height inside the output framebuffer
};

void main() {
    vec2 local = (uv - rect.xy) / rect.zw;
    if (local.x < 0.0 || local.x > 1.0 || local.y < 0.0 || local.y > 1.0) {
        color = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    color = texture(video, local);
}
