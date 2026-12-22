#version 450
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 pixel;
layout(set = 2, binding = 0) uniform sampler2D image;
layout(std140, set = 3, binding = 0) uniform Scale {
    ivec4 step;
} scale;
void main() {
    // Match SDL's nearest surface scaler, including truncated fixed-point
    // steps at odd scale ratios. Never blend the composed alpha a second time.
    ivec2 source = (scale.step.xy / 2 + ivec2(gl_FragCoord.xy) * scale.step.xy) >> 16;
    pixel = texelFetch(image, source, 0);
}
