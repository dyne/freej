#pragma once
#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>
class Layer;
namespace freej_media {
// Owned CPU planes; FFmpeg references are held while copying these bytes.
// Chroma is reconstructed by 2x2 replication, for left or centered SDR samples.
struct Nv12 {
  enum class Chroma { left, center };
  unsigned width=0,height=0,left=0,top=0,right=0,bottom=0;
  bool bt709=false,full=false;
  Chroma chroma=Chroma::left;
  std::vector<std::uint8_t> y,uv;
  __attribute__((visibility("hidden"))) unsigned visible_width()const{return width-left-right;}
  __attribute__((visibility("hidden"))) unsigned visible_height()const{return height-top-bottom;}
  __attribute__((visibility("hidden"))) unsigned pitch()const{return ((width+1)/2)*2;}
  __attribute__((visibility("hidden"))) std::uint64_t upload_bytes()const{return std::uint64_t(pitch())*(height+(height+1)/2);}
  __attribute__((visibility("hidden"))) bool valid()const {
    return width && height && width<=8192 && height<=8192 &&
      left<width && right<width-left && top<height && bottom<height-top &&
      y.size()==std::size_t(width)*height && uv.size()==std::size_t(pitch())*((height+1)/2) &&
      upload_bytes()+std::uint64_t(visible_width())*visible_height()*4<=64*1024*1024;
  }
  template<class Output>
  __attribute__((visibility("hidden"))) void each_rgb(Output write)const {
    const int scale=full?16384:19077;
    const int rv=full?(bt709?25802:22970):(bt709?29372:26149);
    const int gu=full?(bt709?3069:5638):(bt709?3494:6419);
    const int gv=full?(bt709?7669:11700):(bt709?8731:13320);
    const int bu=full?(bt709?30402:29032):(bt709?34610:33050);
    auto channel=[](int n){return unsigned(std::clamp((std::max(n,0)+8192)/16384,0,255));};
    for(unsigned row=0;row<visible_height();++row)for(unsigned col=0;col<visible_width();++col) {
      const auto x=col+left,z=row+top;
      const auto chroma=std::size_t(z/2)*pitch()+(x/2)*2;
      const int luma=(int(y[std::size_t(z)*width+x])-(full?0:16))*scale;
      const int u=int(uv[chroma])-128,v=int(uv[chroma+1])-128;
      write(std::size_t(row)*visible_width()+col,
          channel(luma+rv*v),channel(luma-gu*u-gv*v),channel(luma+bu*u));
    }
  }
  __attribute__((visibility("hidden"))) std::vector<std::uint32_t> rgb()const {
    if(!valid())return {};
    std::vector<std::uint32_t> pixels(std::size_t(visible_width())*visible_height());
    each_rgb([&](auto offset,auto r,auto g,auto b) {pixels[offset]=0xff000000u|(r<<16)|(g<<8)|b;});
    return pixels;
  }
};
// Only the internal worker may request a plane-only feed. Direct feed() remains RGBA.
struct __attribute__((visibility("hidden"))) PlanePublication {
  const Layer *layer;
  std::shared_ptr<const Nv12> planes;
  PlanePublication *previous;
  static inline thread_local PlanePublication *current=nullptr;
  explicit PlanePublication(const Layer *value):layer(value),previous(current){current=this;}
  ~PlanePublication(){current=previous;}
  static PlanePublication *for_layer(const Layer *value){return current && current->layer==value?current:nullptr;}
};
}
