#version 450
layout(location=0) in vec2 uv;
layout(location=0) out vec4 pixel;
layout(set=2,binding=0) uniform sampler2D source;
layout(set=2,binding=1) uniform sampler2D halo;
layout(std140,set=3,binding=0) uniform Blur {ivec4 axis_radius_size;ivec4 weights[3];} operation;
ivec4 sampleBytes(ivec2 position,ivec2 size) {
    return ivec4(round(texelFetch(source,clamp(position,ivec2(0),size-1),0)*255.0));
}
void main() {
    ivec2 at=ivec2(gl_FragCoord.xy);
    ivec4 p=operation.axis_radius_size;
    if(p.x==5 || p.x==6) {
        ivec4 value=sampleBytes(at,p.zw);
        if(p.x==5) value.rgb=255-value.rgb;
        else if(all(greaterThan(at,ivec2(0))) && all(lessThan(at,p.zw-1))) {
            ivec3 tl=sampleBytes(at+ivec2(-1,-1),p.zw).rgb;
            ivec3 tr=sampleBytes(at+ivec2(1,-1),p.zw).rgb;
            ivec3 bl=sampleBytes(at+ivec2(-1,1),p.zw).rgb;
            ivec3 br=sampleBytes(at+ivec2(1,1),p.zw).rgb;
            ivec3 gx=tr+br-tl-bl+2*(sampleBytes(at+ivec2(1,0),p.zw).rgb-sampleBytes(at+ivec2(-1,0),p.zw).rgb);
            ivec3 gy=tl+tr-bl-br+2*(sampleBytes(at+ivec2(0,-1),p.zw).rgb-sampleBytes(at+ivec2(0,1),p.zw).rgb);
            value.rgb=min(ivec3(255),abs(gx)+abs(gy));
        }
        pixel=vec4(value)/255.0;
        return;
    }
    if(p.x==3) {
        ivec4 value=sampleBytes(at,p.zw);
        int peak=max(value.r,max(value.g,value.b));
        int threshold=operation.weights[0].x,spread=operation.weights[0].y;
        int mask=0;
        if(peak>=threshold) mask=value.a;
        else if(peak+spread>threshold) mask=(value.a*(peak+spread-threshold)+spread/2)/spread;
        pixel=vec4(0,0,0,float(mask)/255.0);
        return;
    }
    if(p.x==4) {
        ivec4 original=sampleBytes(at,p.zw);
        ivec4 control=operation.weights[0];
        int a=original.a;
        int strength=(int(round(texelFetch(halo,at,0).a*255.0))*control.x+127)/255;
        if(strength==0 || a==255) pixel=vec4(original)/255.0;
        else if(a==0) pixel=vec4(ivec4(control.yzw,strength))/255.0;
        else {
            int foreground=a*255,background=strength*(255-a),alpha=foreground+background;
            ivec3 rgb=(original.rgb*foreground+control.yzw*background+alpha/2)/alpha;
            pixel=vec4(ivec4(rgb,(alpha+127)/255))/255.0;
        }
        return;
    }
    if(p.x==2) {
        ivec3 rgb=ivec3(operation.weights[2][1]);
        for(int i=0;i<9;++i) {
            ivec2 delta=ivec2(i%3-1,i/3-1);
            rgb+=sampleBytes(at+delta,p.zw).rgb*operation.weights[i/4][i%4];
        }
        rgb=min(ivec3(255),(max(rgb,ivec3(0))+128)/256);
        pixel=vec4(ivec4(rgb,sampleBytes(at,p.zw).a))/255.0;
        return;
    }
    ivec4 sum=ivec4(0);
    for(int d=-p.y;d<=p.y;++d) {
        ivec2 delta=p.x==0?ivec2(d,0):ivec2(0,d);
        int i=abs(d),weight=operation.weights[i/4][i%4];
        sum+=sampleBytes(at+delta,p.zw)*weight;
    }
    pixel=vec4((sum+8192)/16384)/255.0;
}
