#version 300 es
precision highp float;
precision highp int;

layout(std140) uniform CheckerInputs {
    uvec4 phaseSeed;
    ivec4 extent;
};
layout(location = 0) out uvec4 pixel;

void main() {
    uvec2 at = uvec2(int(gl_FragCoord.x), extent.y - 1 - int(gl_FragCoord.y));
    uint phase = phaseSeed.x;
    uint seed = phaseSeed.y;
    uint red = (at.x + phase + (seed & 255u)) & 255u;
    uint green = (at.y + phase + ((seed >> 8u) & 255u)) & 255u;
    uint blue = ((at.x / 8u + at.y / 8u + phase + ((seed >> 16u) & 255u)) & 1u) * 255u;
    pixel = uvec4(red, green, blue, seed >> 24u);
}
