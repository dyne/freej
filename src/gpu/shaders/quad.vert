#version 450
layout(location = 0) in vec2 position;
layout(location = 1) in vec2 texcoord;
layout(location = 0) out vec2 uv;
layout(std140, set = 1, binding = 0) uniform Transform {
    vec4 scale_offset;
} transform;
void main() {
    gl_Position = vec4(position * transform.scale_offset.xy + transform.scale_offset.zw, 0.0, 1.0);
    uv = texcoord;
}
