#version 450
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 pixel;
layout(set = 2, binding = 0) uniform sampler2D image;
layout(std140, set = 3, binding = 0) uniform Scale {
    ivec4 step;
    ivec4 bounds;
} scale;
void main() {
    if (scale.step.z != 0) {
        // SDL software review scaling: 16.16 pixel centers, seven fractional
        // bits, vertical truncation followed by horizontal truncation.
        ivec2 extent=textureSize(image,0);
        ivec2 point=ivec2(gl_FragCoord.xy)-scale.bounds.xy;
        ivec2 fixed_point=(scale.step.xy+1)/2-32768+point*scale.step.xy;
        fixed_point=clamp(fixed_point,ivec2(0),(extent-1)*65536);
        ivec2 low=fixed_point>>16, high=min(low+1,extent-1);
        uvec2 weight=uvec2((fixed_point>>9)&127);
        uvec4 a=uvec4(texelFetch(image,low,0)*255.0+0.5);
        uvec4 b=uvec4(texelFetch(image,ivec2(low.x,high.y),0)*255.0+0.5);
        uvec4 c=uvec4(texelFetch(image,ivec2(high.x,low.y),0)*255.0+0.5);
        uvec4 d=uvec4(texelFetch(image,high,0)*255.0+0.5);
        uvec4 left=(a*(128-weight.y)+b*weight.y)>>7;
        uvec4 right=(c*(128-weight.y)+d*weight.y)>>7;
        pixel=vec4((left*(128-weight.x)+right*weight.x)>>7)/255.0;
        return;
    }
    // Match SDL's nearest surface scaler, including truncated fixed-point
    // steps at odd scale ratios. Never blend the composed alpha a second time.
    ivec2 source = (scale.step.xy / 2 + ivec2(gl_FragCoord.xy) * scale.step.xy) >> 16;
    pixel = texelFetch(image, source, 0);
}
