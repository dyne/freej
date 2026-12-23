#version 450
layout(location=0) in vec2 uv;
layout(location=0) out vec4 pixel;
layout(set=2,binding=0) uniform sampler2D planes;
layout(std140,set=3,binding=0) uniform Metadata {ivec4 height_left_top_flags;} metadata;
int sample_byte(ivec2 p) {return int(round(texelFetch(planes,p,0).r*255.0));}
int channel(int n) {return clamp((max(n,0)+8192)/16384,0,255);}
void main() {
  ivec4 m=metadata.height_left_top_flags;
  ivec2 p=ivec2(gl_FragCoord.xy)+m.yz;
  bool full=(m.w&1)!=0,bt709=(m.w&2)!=0;
  int y=(sample_byte(p)-(full?0:16))*(full?16384:19077);
  ivec2 c=ivec2((p.x/2)*2,m.x+p.y/2);
  int u=sample_byte(c)-128,v=sample_byte(c+ivec2(1,0))-128;
  int rv=full?(bt709?25802:22970):(bt709?29372:26149);
  int gu=full?(bt709?3069:5638):(bt709?3494:6419);
  int gv=full?(bt709?7669:11700):(bt709?8731:13320);
  int bu=full?(bt709?30402:29032):(bt709?34610:33050);
  pixel=vec4(channel(y+rv*v),channel(y-gu*u-gv*v),channel(y+bu*u),255)/255.0;
}
