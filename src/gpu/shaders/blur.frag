#version 450
layout(location=0) in vec2 uv;
layout(location=0) out vec4 pixel;
layout(set=2,binding=0) uniform sampler2D source;
layout(std140,set=3,binding=0) uniform Blur {ivec4 axis_radius_size;ivec4 weights[3];} operation;
void main() {
    ivec2 at=ivec2(gl_FragCoord.xy);
    ivec4 p=operation.axis_radius_size;
    ivec4 sum=ivec4(0);
    for(int d=-p.y;d<=p.y;++d) {
        ivec2 delta=p.x==0?ivec2(d,0):ivec2(0,d);
        ivec2 pos=clamp(at+delta,ivec2(0),p.zw-1);
        int i=abs(d),weight=operation.weights[i/4][i%4];
        sum+=ivec4(round(texelFetch(source,pos,0)*255.0))*weight;
    }
    pixel=vec4((sum+8192)/16384)/255.0;
}
