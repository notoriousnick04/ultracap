#version 450

layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;

layout(push_constant) uniform Constants {
    vec4 rect; // x, y, width, height inside the output framebuffer
    float time;
};

void main() {
    vec2 local = (uv - rect.xy) / rect.zw;
    if (local.x < 0.0 || local.x > 1.0 || local.y < 0.0 || local.y > 1.0) {
        color = vec4(0.02, 0.025, 0.035, 1.0);
        return;
    }

    float bar = floor(local.x * 8.0);
    vec3 base = 0.42 + 0.40 * cos(6.2831853 * (vec3(0.0, 0.33, 0.67) + bar / 8.0));

    float sweepPosition = fract(local.x - time * 0.12);
    float sweep = exp(-pow((sweepPosition - 0.5) * 10.0, 2.0)) * 0.28;

    vec2 grid = fract(local * vec2(16.0, 9.0));
    float gridLine = max(smoothstep(0.47, 0.5, grid.x), smoothstep(0.47, 0.5, grid.y));
    base *= 1.0 - gridLine * 0.20;

    float scan = 0.94 + 0.06 * sin(local.y * 900.0 + time * 2.0);
    vec3 result = clamp(base * scan + sweep, 0.0, 1.0);
    color = vec4(result, 1.0);
}
