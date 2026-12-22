#version 450
layout(location=0) in vec2 uv;
layout(location=0) out vec4 pixel;
layout(set=2,binding=0) uniform sampler2D first;
layout(set=2,binding=1) uniform sampler2D second;
layout(set=2,binding=2) uniform sampler2D matte;
layout(std140,set=3,binding=0) uniform Transition {ivec4 mode_progress_size;} operation;
void main() {
    ivec2 at=ivec2(gl_FragCoord.xy);
    ivec4 a=ivec4(round(texelFetch(first,at,0)*255.0));
    ivec4 b=ivec4(round(texelFetch(second,at,0)*255.0));
    int mode=operation.mode_progress_size.x,p=operation.mode_progress_size.y;
    ivec4 result=a;
    if(p==65536)result=b;
    else if(p!=0) {
        if(mode==0)result=(a*(65536-p)+b*p+32768)>>16;
        else {
            bool chooseSecond;
            if(mode==5) {
                ivec3 m=ivec3(round(texelFetch(matte,at,0).rgb*255.0));
                int luma=(77*m.r+150*m.g+29*m.b+128)>>8;
                chooseSecond=luma*256<=p;
            } else {
                int extent=mode<3?operation.mode_progress_size.z:operation.mode_progress_size.w;
                int coordinate=mode<3?at.x:at.y;
                if(mode==2 || mode==4)coordinate=extent-1-coordinate;
                chooseSecond=coordinate*65536<p*extent;
            }
            if(chooseSecond)result=b;
        }
    }
    pixel=vec4(result)/255.0;
}
