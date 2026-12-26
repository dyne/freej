#version 450
layout(location = 0) out vec4 pixel;
layout(std140, set = 3, binding = 0) uniform Solid {
    vec4 color;
} solid;
void main() {
    pixel = solid.color;
}
