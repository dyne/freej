#version 450
layout(location = 0) out vec2 uv;
layout(std140, set = 1, binding = 0) uniform Transform {
    vec4 scale_offset;
} transform;
void main() {
    const vec2 corners[6] = vec2[6](vec2(0,0),vec2(1,0),vec2(1,1),
                                   vec2(0,0),vec2(1,1),vec2(0,1));
    uv = corners[gl_VertexIndex];
    gl_Position = vec4(uv * transform.scale_offset.xy + transform.scale_offset.zw,0,1);
}
