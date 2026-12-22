#version 450
layout(location=0) in vec2 uv;
layout(location=0) out vec4 pixel;
layout(set=2,binding=0) uniform sampler2D source;
layout(std140,set=3,binding=0) uniform Fusion {ivec4 count;ivec4 operations[16];} chain;
int rounded(int n) {n+=128;return n>=0?n/256:-((-n+255)/256);}
void main() {
    ivec4 value=ivec4(round(texelFetch(source,ivec2(gl_FragCoord.xy),0)*255.0));
    for(int i=0;i<chain.count.x;++i) {
        ivec4 p=chain.operations[i*2];
        if(p.x==3) {
            ivec3 delta=abs(value.rgb-chain.operations[i*2+1].rgb);
            int distance=max(delta.r,max(delta.g,delta.b));
            int coverage=distance<=p.z?0:255;
            if(p.w>0 && distance>p.z)coverage=min(255,((distance-p.z)*255+p.w/2)/p.w);
            value.a=(value.a*coverage+127)/255;
        } else {
            int luma=(77*value.r+150*value.g+29*value.b+128)/256;
            for(int c=0;c<3;++c) {
                if(p.x==0)value[c]+=p.y;
                else if(p.x==1)value[c]=128+rounded((value[c]-128)*p.y);
                else value[c]=luma+rounded((value[c]-luma)*p.y);
            }
            value.rgb=clamp(value.rgb,ivec3(0),ivec3(255));
        }
    }
    pixel=vec4(value)/255.0;
}
