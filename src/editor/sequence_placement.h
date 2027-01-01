#pragma once

// Private editor placement contract. Continuous canvas sampling and rounded
// fitted-box sampling intentionally retain their different edge tie rules.
#include "project.h"
#include <layout_fit.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace freej_edit {
struct SequencePlacement {
  int crop_x=0,crop_y=0,crop_width=0,crop_height=0,rotation=0;
  bool fitted=false,lanczos=false;
  SDL_Rect stage{},source{},destination{};
  double left=0,top=0,width=0,height=0;
  int first_x=0,end_x=0,first_y=0,end_y=0;

  // Returns coordinates in the decoded RGB source, before any canvas paint.
  bool sample(int x,int y,int &sx,int &sy) const {
    if(x<first_x || x>=end_x || y<first_y || y>=end_y) return false;
    if(fitted) {
      const int ox=source.x+std::clamp(int((x+0.5-left)*source.w/width),0,source.w-1);
      const int oy=source.y+std::clamp(int((y+0.5-top)*source.h/height),0,source.h-1);
      sx=ox;sy=oy;
      if(rotation==90) {sx=crop_width-1-oy;sy=ox;}
      if(rotation==180) {sx=crop_width-1-ox;sy=crop_height-1-oy;}
      if(rotation==270) {sx=oy;sy=crop_height-1-ox;}
    } else {
      const double u=(x+0.5-left)/width,v=(y+0.5-top)/height;
      if(u<0 || 1<=u || v<0 || 1<=v) return false;
      double a=u,b=v;
      if(rotation==90) {a=1-v;b=u;}
      if(rotation==180) {a=1-u;b=1-v;}
      if(rotation==270) {a=v;b=1-u;}
      sx=std::min(crop_width-1,int(a*crop_width));
      sy=std::min(crop_height-1,int(b*crop_height));
    }
    sx+=crop_x;sy+=crop_y;return true;
  }
};

inline SequencePlacement resolve_sequence_placement(const SequenceClip &c,const SequenceLayout &layout,
    const VideoPlacement &placement,Rational time) {
  SequencePlacement p;
  p.crop_x=c.crop_x;p.crop_y=c.crop_y;p.crop_width=c.crop_width;p.crop_height=c.crop_height;p.rotation=c.rotation;
  p.lanczos=placement.lanczos.value_or(c.lanczos);p.fitted=bool(placement.box) || p.lanczos;
  const bool rotated=c.rotation==90 || c.rotation==270;
  const double keyed_scale=clip_control(c,"scale",time,1);
  const double offset_x=clip_control(c,"x",time,0),offset_y=clip_control(c,"y",time,0);
  if(p.fitted) {
    const auto &box=placement.box;
    p.stage=box ? round_layout_edges(box->x,box->y,box->width,box->height) : SDL_Rect{0,0,layout.width,layout.height};
    p.destination=p.stage;
    p.source={0,0,rotated ? c.crop_height:c.crop_width,rotated ? c.crop_width:c.crop_height};
    const auto unit_x=rotated ? c.aspect.den:c.aspect.num,unit_y=rotated ? c.aspect.num:c.aspect.den;
    if(c.fit=="fit") contain_layout_rect(p.destination,p.source.w*unit_x,p.source.h*unit_y);
    else {
      const auto w=std::clamp(p.source.h*unit_y*p.destination.w/(p.destination.h*unit_x),std::int64_t(1),std::int64_t(p.source.w));
      const auto h=std::clamp(p.source.w*unit_x*p.destination.h/(p.destination.w*unit_y),std::int64_t(1),std::int64_t(p.source.h));
      p.source={(p.source.w-int(w))/2,(p.source.h-int(h))/2,int(w),int(h)};
    }
    p.width=p.destination.w*keyed_scale;p.height=p.destination.h*keyed_scale;
    p.left=p.destination.x+(p.destination.w-p.width)/2+offset_x;
    p.top=p.destination.y+(p.destination.h-p.height)/2+offset_y;
    p.first_x=std::max(p.stage.x,int(std::ceil(p.left-0.5)));
    p.end_x=std::min(p.stage.x+p.stage.w,int(std::ceil(p.left+p.width-0.5)));
    p.first_y=std::max(p.stage.y,int(std::ceil(p.top-0.5)));
    p.end_y=std::min(p.stage.y+p.stage.h,int(std::ceil(p.top+p.height-0.5)));
  } else {
    const double w=rotated ? c.crop_height:c.crop_width*(double(c.aspect.num)/c.aspect.den);
    const double h=rotated ? c.crop_width*(double(c.aspect.num)/c.aspect.den):c.crop_height;
    const double scale=(c.fit=="fit" ? std::min(layout.width/w,layout.height/h):std::max(layout.width/w,layout.height/h))*keyed_scale;
    p.width=scale*w;p.height=scale*h;
    p.left=(layout.width-w*scale)/2+offset_x;p.top=(layout.height-h*scale)/2+offset_y;
    p.end_x=layout.width;p.end_y=layout.height;
  }
  return p;
}

struct SequenceDraw {
  std::size_t clip;
  Rational source_time,alpha;
  bool handle;
  SequencePlacement placement;
  bool cpu_raster=false;
};

// Draw order and geometry are immutable for this rational request. Preparation
// remains lazy at the original cancellation/decoder boundary and commits only
// after success. No borrowed frame or decoder pointers enter the description.
class SequenceDrawRequest {
public:
  explicit SequenceDrawRequest(std::vector<SequenceDraw> draws,std::size_t clips)
    :draws(std::move(draws)),prepared_(clips,false),slots_(clips,std::numeric_limits<std::size_t>::max()) {
    for(std::size_t i=0;i<this->draws.size();++i) slots_.at(this->draws[i].clip)=i;
  }
  const std::vector<SequenceDraw> draws;
  const SequenceDraw &draw(std::size_t clip) const {return draws.at(slots_.at(clip));}
  template<class Prepare> void prepare_once(std::size_t clip,Prepare prepare) {
    (void)draw(clip);
    if(!prepared_.at(clip)) {prepare();prepared_[clip]=true;}
  }
private:
  std::vector<bool> prepared_;
  std::vector<std::size_t> slots_;
};
}
