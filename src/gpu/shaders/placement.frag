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
void main() {
    ivec2 at = ivec2(gl_FragCoord.xy) - placement.origin_mode_flip.xy;
    ivec2 source = at;
    if (placement.origin_mode_flip.z != 0) {
        source = (ivec2(placement.inverse.x * at.x + placement.inverse.y * at.y,
                       placement.inverse.z * at.x + placement.inverse.w * at.y)
                       + placement.base_size.xy) >> 16;
    }
    if ((placement.origin_mode_flip.w & 1) != 0) source.x = placement.base_size.z - 1 - source.x;
    if ((placement.origin_mode_flip.w & 2) != 0) source.y = placement.base_size.w - 1 - source.y;
    // SDL copy wraps the transformed surface without an alpha mask: blank
    // rotated texels have zero RGB but copy as opaque, just like source texels.
    ivec4 sampleBytes=ivec4(0);
    if (all(greaterThanEqual(source,ivec2(0))) && all(lessThan(source,placement.base_size.zw)))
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
