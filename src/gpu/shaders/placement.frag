#version 450
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 pixel;
layout(set = 2, binding = 0) uniform sampler2D image;
layout(set = 2, binding = 1) uniform sampler2D previous;
layout(std140, set = 3, binding = 0) uniform Placement {
    ivec4 origin_mode_flip;
    ivec4 inverse;
    ivec4 base_size;
    ivec4 blend;
    ivec4 clip;
} placement;
// Match SDL linear placement: 16.16 pixel centers, seven fraction bits.
// Keep both interpolation products until the final byte truncation.
ivec4 linearBytes(ivec2 at) {
    ivec2 stepSize = placement.inverse.xw;
    ivec2 size = placement.base_size.zw;
    ivec2 point = clamp((stepSize + 1) / 2 - 32768 + at * stepSize,
                        ivec2(0), (size - 1) * 65536);
    ivec2 lo = point >> 16;
    ivec2 hi = min(lo + 1, size - 1);
    lo += placement.base_size.xy;
    hi += placement.base_size.xy;
    ivec2 weight = (point >> 9) & 127;
    ivec4 a = ivec4(round(texelFetch(image, lo, 0) * 255.0));
    ivec4 b = ivec4(round(texelFetch(image, ivec2(lo.x, hi.y), 0) * 255.0));
    ivec4 c = ivec4(round(texelFetch(image, ivec2(hi.x, lo.y), 0) * 255.0));
    ivec4 d = ivec4(round(texelFetch(image, hi, 0) * 255.0));
    ivec4 left = a * (128 - weight.y) + b * weight.y;
    ivec4 right = c * (128 - weight.y) + d * weight.y;
    return (left * (128 - weight.x) + right * weight.x) >> 14;
}
void main() {
    ivec2 at = ivec2(gl_FragCoord.xy) - placement.origin_mode_flip.xy;
    ivec2 source = at;
    if (placement.origin_mode_flip.z == 3) {
        ivec2 size = placement.base_size.zw;
        int flags = placement.origin_mode_flip.w;
        int turns = flags & 3;
        ivec2 oriented = (turns & 1) != 0 ? size.yx : size;
        ivec2 texel = (2 * at + 1) * oriented / (2 * placement.inverse.xy);
        source = turns == 1 ? ivec2(texel.y, size.y - 1 - texel.x) :
                 turns == 2 ? size - 1 - texel :
                 turns == 3 ? ivec2(size.x - 1 - texel.y, texel.x) : texel;
        if ((flags & 4) != 0) source.x = size.x - 1 - source.x;
        if ((flags & 8) != 0) source.y = size.y - 1 - source.y;
        ivec4 over = ivec4(round(texelFetch(image, source, 0) * 255.0));
        ivec4 under = ivec4(round(texelFetch(previous, ivec2(gl_FragCoord.xy), 0) * 255.0));
        int a = (over.a * placement.blend.z + 127) / 255;
        int b = under.a * (255 - a);
        int alpha = a * 255 + b;
        if (a == 0) pixel = vec4(under) / 255.0;
        else pixel = vec4(ivec4((over.rgb * a * 255 + under.rgb * b + alpha / 2) / alpha,
                              (alpha + 127) / 255)) / 255.0;
        return;
    }
    if (placement.origin_mode_flip.z != 0 && placement.origin_mode_flip.z != 4) {
        source = (ivec2(placement.inverse.x * at.x + placement.inverse.y * at.y,
                       placement.inverse.z * at.x + placement.inverse.w * at.y)
                       + placement.base_size.xy) >> 16;
    }
    if ((placement.origin_mode_flip.w & 1) != 0) source.x = placement.base_size.z - 1 - source.x;
    if ((placement.origin_mode_flip.w & 2) != 0) source.y = placement.base_size.w - 1 - source.y;
    // SDL copy wraps the transformed surface without an alpha mask: blank
    // rotated texels have zero RGB but copy as opaque, just like source texels.
    ivec4 sampleBytes=ivec4(0);
    if (placement.origin_mode_flip.z == 4) sampleBytes = linearBytes(at);
    else if (all(greaterThanEqual(source,ivec2(0))) && all(lessThan(source,placement.base_size.zw)))
        sampleBytes=ivec4(round(texelFetch(image,source,0)*255.0));
    if(placement.blend.x==0 && placement.blend.z==255) {
        pixel=vec4(vec3(sampleBytes.rgb)/255.0,1);return;
    }
    ivec4 before=ivec4(round(texelFetch(previous,ivec2(gl_FragCoord.xy),0)*255.0));
    ivec4 after=ivec4(sampleBytes.rgb,255);
    if(placement.blend.x>=3) {
        // Historical LINEAR functions operate on all bytes, including alpha.
        if(placement.blend.x==3) after=min(sampleBytes+before,ivec4(255));
        if(placement.blend.x==4) after=max(sampleBytes-before,ivec4(0));
        if(placement.blend.x==6) after=abs(sampleBytes-before);
        if(placement.blend.x==7) after=min(sampleBytes*before,ivec4(255));
        if(placement.blend.x==8) {
            after=before;after.r=before.r|sampleBytes.r;
            after=ivec4(greaterThanEqual(after,ivec4(placement.blend.y)))*255;
        }
    } else if(placement.blend.x!=0) {
        int alpha=placement.blend.x==1?placement.blend.y:sampleBytes.a;
        after=(after*alpha+before*(255-alpha))/255;
        if(placement.blend.x==1) {
            after.a=255;
            if(placement.blend.w==0 && alpha==128) after.rgb=(sampleBytes.rgb+before.rgb)/2;
            if(placement.blend.w==1 && alpha!=255 &&
               int(gl_FragCoord.x)-placement.clip.x>=placement.clip.y-placement.clip.y%4)
                after.rga=before.rga;
        }
    }
    after=(after*placement.blend.z+before*(255-placement.blend.z)+127)/255;
    pixel=vec4(after)/255.0;
}
