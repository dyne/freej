#version 450
layout(location=0) in vec2 uv;
layout(location=0) out vec4 pixel;
layout(std140,set=3,binding=0) uniform Generate {uvec4 phase_seed;} operation;
void main() {
    uvec2 at=uvec2(gl_FragCoord.xy);
    uint phase=operation.phase_seed.x,seed=operation.phase_seed.y;
    uint r=(at.x+phase+(seed&255u))&255u;
    uint g=(at.y+phase+((seed>>8)&255u))&255u;
    uint b=((at.x/8+at.y/8+phase+((seed>>16)&255u))&1u)*255u;
    pixel=vec4(r,g,b,seed>>24)/255.0;
}
