#version 450
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 pixel;
layout(set = 2, binding = 0) uniform sampler2D image;
layout(std140, set = 3, binding = 0) uniform Modulation {
    vec4 color;
} modulation;
void main() {
    pixel = texture(image, uv) * modulation.color;
}
