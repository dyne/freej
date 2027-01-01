#version 450
layout(set=2,binding=0) uniform sampler2D source_image;
layout(set=2,binding=1) uniform sampler2D previous_image;
layout(set=2,binding=2) uniform sampler2D coordinates;
layout(std140,set=3,binding=0) uniform Editor {
    uvec4 alpha; // little-endian 64-bit numerator, denominator
    uvec4 geometry; // exchange axes, normalize hidden RGB, fade completed picture, reserved
} operation;
layout(location=0) out vec4 result;

// CPU blending uses __int128. Three uint limbs retain the same exact positive
// weights for any nonnegative int64 rational; no shader int64 feature needed.
uvec3 add96(uvec3 a,uvec3 b) {
    uint lo=a.x+b.x,c=uint(lo<a.x),mid=a.y+b.y,c2=uint(mid<a.y);
    uint next=mid+c;c2+=uint(next<mid);
    return uvec3(lo,next,a.z+b.z+c2);
}
uvec3 mul96(uvec3 a,uint b) {
    uint hi0,lo0,hi1,lo1,hi2,lo2;
    umulExtended(a.x,b,hi0,lo0);umulExtended(a.y,b,hi1,lo1);umulExtended(a.z,b,hi2,lo2);
    uint mid=lo1+hi0;return uvec3(lo0,mid,lo2+hi1+uint(mid<lo1));
}
uvec3 half96(uvec3 a) {return uvec3((a.x>>1)|(a.y<<31),(a.y>>1)|(a.z<<31),a.z>>1);}
bool lessEqual(uvec3 a,uvec3 b) {return a.z!=b.z ? a.z<b.z:a.y!=b.y ? a.y<b.y:a.x<=b.x;}
uint roundedByte(uvec3 value,uvec3 weight) {
    uvec3 rounded=add96(value,half96(weight));uint answer=0u;
    for(uint bit=128u;bit>0u;bit>>=1u) {
        uint trial=answer|bit;if(lessEqual(mul96(weight,trial),rounded))answer=trial;
    }
    return answer;
}
uvec4 bytes(sampler2D image,ivec2 p) {return uvec4(round(texelFetch(image,p,0)*255.0));}
void publish(uvec4 value) {
    if(operation.geometry.y!=0u && value.a==0u)value=uvec4(0u);
    result=vec4(value)/255.0;
}
void main() {
    ivec2 pixel=ivec2(gl_FragCoord.xy);
    uvec4 old=bytes(previous_image,pixel);
    uvec3 n=uvec3(operation.alpha.xy,0u),d=uvec3(operation.alpha.zw,0u);
    if(operation.geometry.z!=0u) {
        for(int channel=0;channel<3;++channel)
            old[channel]=roundedByte(mul96(n,old[channel]),d);
        publish(old);return;
    }
    uvec4 mx=bytes(coordinates,ivec2(pixel.x,0)),my=bytes(coordinates,ivec2(pixel.y,1));
    if(mx.b==0u || my.b==0u || all(equal(operation.alpha.xy,uvec2(0)))) {publish(old);return;}
    ivec2 pos=ivec2(mx.r+256u*mx.g,my.r+256u*my.g);if(operation.geometry.x!=0u)pos=pos.yx;
    uvec4 src=bytes(source_image,pos);
    uvec2 rest=operation.alpha.zw-operation.alpha.xy;
    if(operation.alpha.z<operation.alpha.x)rest.y-=1u;
    if(all(equal(operation.alpha.xy,operation.alpha.zw))) {publish(uvec4(src.rgb,255u));return;}
    uvec3 sourceWeight=mul96(n,255u),destinationWeight=mul96(uvec3(rest,0u),old.a),weight=add96(sourceWeight,destinationWeight);
    uint a=roundedByte(weight,d);uvec3 rgb;
    if(old.a==0u)rgb=src.rgb;
    else for(int channel=0;channel<3;++channel)
        rgb[channel]=roundedByte(add96(mul96(sourceWeight,src[channel]),mul96(destinationWeight,old[channel])),weight);
    publish(uvec4(rgb,a));
}
