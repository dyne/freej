#include "editor/sequence_placement.h"
#include "editor/render.h"
#include <fstream>
#include <iostream>
#include <stdexcept>
using namespace freej_edit;
void require(bool condition,const char *why) {if(!condition) throw std::runtime_error(why);}

// Independent pre-refactor canvas and fitted-box pixel equations. Keep these
// here: using SequencePlacement to compute the oracle hides inverted-edge ties.
bool reference(const SequenceClip &c,const SequenceLayout &view,const VideoPlacement &placement,
    Rational time,int x,int y,int &ix,int &iy) {
  const bool rotated=c.rotation==90 || c.rotation==270;
  const double keyed=clip_control(c,"scale",time,1),dx=clip_control(c,"x",time,0),dy=clip_control(c,"y",time,0);
  if(placement.box || placement.lanczos.value_or(c.lanczos)) {
    const auto &b=placement.box;
    const SDL_Rect stage=b ? round_layout_edges(b->x,b->y,b->width,b->height):SDL_Rect{0,0,view.width,view.height};
    auto dst=stage;SDL_Rect src{0,0,rotated?c.crop_height:c.crop_width,rotated?c.crop_width:c.crop_height};
    const auto ux=rotated?c.aspect.den:c.aspect.num,uy=rotated?c.aspect.num:c.aspect.den;
    if(c.fit=="fit") contain_layout_rect(dst,src.w*ux,src.h*uy);
    else {
      auto w=std::clamp(src.h*uy*dst.w/(dst.h*ux),std::int64_t(1),std::int64_t(src.w));
      auto h=std::clamp(src.w*ux*dst.h/(dst.w*uy),std::int64_t(1),std::int64_t(src.h));
      src={(src.w-int(w))/2,(src.h-int(h))/2,int(w),int(h)};
    }
    const double w=dst.w*keyed,h=dst.h*keyed,left=dst.x+(dst.w-w)/2+dx,top=dst.y+(dst.h-h)/2+dy;
    if(x<std::max(stage.x,int(std::ceil(left-.5))) || x>=std::min(stage.x+stage.w,int(std::ceil(left+w-.5))) ||
        y<std::max(stage.y,int(std::ceil(top-.5))) || y>=std::min(stage.y+stage.h,int(std::ceil(top+h-.5)))) return false;
    int sx=src.x+std::clamp(int((x+.5-left)*src.w/w),0,src.w-1);
    int sy=src.y+std::clamp(int((y+.5-top)*src.h/h),0,src.h-1);
    ix=sx;iy=sy;
    if(c.rotation==90){ix=c.crop_width-1-sy;iy=sx;}
    if(c.rotation==180){ix=c.crop_width-1-sx;iy=c.crop_height-1-sy;}
    if(c.rotation==270){ix=sy;iy=c.crop_height-1-sx;}
  } else {
    const double w=rotated?c.crop_height:c.crop_width*(double(c.aspect.num)/c.aspect.den);
    const double h=rotated?c.crop_width*(double(c.aspect.num)/c.aspect.den):c.crop_height;
    const double scale=(c.fit=="fit"?std::min(view.width/w,view.height/h):std::max(view.width/w,view.height/h))*keyed;
    const double left=(view.width-w*scale)/2+dx,top=(view.height-h*scale)/2+dy;
    double u=(x+.5-left)/(scale*w),v=(y+.5-top)/(scale*h);
    if(u<0 || u>=1 || v<0 || v>=1) return false;
    double sx=u,sy=v;
    if(c.rotation==90){sx=1-v;sy=u;}
    if(c.rotation==180){sx=1-u;sy=1-v;}
    if(c.rotation==270){sx=v;sy=1-u;}
    ix=std::min(c.crop_width-1,int(sx*c.crop_width));iy=std::min(c.crop_height-1,int(sy*c.crop_height));
  }
  ix+=c.crop_x;iy+=c.crop_y;return true;
}
int main(int argc,char **argv) {
  try {
    if(argc==3) {
      auto project=load_project(argv[1]);
      auto source=sequence_source(project,project.layout(),false,false,true);
      freej_engine::CompositionRequest r;r.begin=Rational(1,25);r.end=Rational(2,25);r.frame=1;
      auto frame=source->prepare(r,source->resolve(r));
      std::ofstream out(argv[2],std::ios::binary);
      out.write(reinterpret_cast<const char*>(frame->pixels.data()),frame->pixels.size()*4);
      require(bool(out),"frame capture failed");return 0;
    }
    int cases=0,samples=0,negative=0;
    for(auto extent:{std::pair{9,7},std::pair{7,13},std::pair{4,4}})
    for(int rotation:{0,90,180,270}) for(bool fit:{false,true}) for(bool box:{false,true})
    for(auto aspect:{Rational(1),Rational(4,3),Rational(3,4)}) for(double offset:{0.,.5,-.5,1.25}) for(double scale:{1.,1.25,2.}) {
      SequenceClip c;c.crop_x=1;c.crop_y=3;c.crop_width=5;c.crop_height=3;c.aspect=aspect;c.rotation=rotation;c.fit=fit?"fit":"fill";
      c.controls["x"].value=offset;c.controls["y"].value=-offset;
      c.controls["scale"].value=scale;
      SequenceLayout view;view.width=extent.first;view.height=extent.second;
      VideoPlacement target;if(box) target.box=SequenceBox{"slot",.5,1.5,double(view.width-1),double(view.height-2)};
      auto resolved=resolve_sequence_placement(c,view,target,Rational(1,25));
      if(argc==2) resolved.rotation=(rotation+90)%360;
      auto wrong=resolved;wrong.rotation=(rotation+90)%360;
      for(int y=0;y<view.height;++y)for(int x=0;x<view.width;++x) {
        int ax=0,ay=0,bx=0,by=0,wx=0,wy=0;
        const bool a=resolved.sample(x,y,ax,ay),b=reference(c,view,target,Rational(1,25),x,y,bx,by);
        require(a==b && (!a || (ax==bx && ay==by)),"legacy scalar sampling mismatch");
        const bool w=wrong.sample(x,y,wx,wy);negative+=a!=w || (a && (ax!=wx || ay!=wy));++samples;
      }
      ++cases;
    }
    require(negative>0,"orientation negative control was vacuous");
    SequenceDrawRequest request({{2,Rational(3,25),Rational(1,2),false,{}},{0,Rational(4,25),Rational(1),true,{}}},4);
    require(request.draws[0].clip==2 && request.draws[1].clip==0,"interleaved order lost");
    int prepared[4]={};
    for(int pass=0;pass<3;++pass)for(const auto &draw:request.draws) request.prepare_once(draw.clip,[&]{++prepared[draw.clip];});
    require(prepared[0]==1 && prepared[2]==1 && prepared[1]==0 && prepared[3]==0,"source prepared twice or invisible source prepared");
    bool missing=false;try{request.prepare_once(1,[]{throw std::runtime_error("unexpected preparation");});}catch(const std::out_of_range&){missing=true;}
    require(missing,"missing source aliased first draw");
    SequenceDrawRequest retry({{0,{},{},false,{}}},1);int attempts=0;
    try{retry.prepare_once(0,[&]{++attempts;throw std::runtime_error("cancelled");});}catch(const std::runtime_error&){}
    retry.prepare_once(0,[&]{++attempts;});retry.prepare_once(0,[&]{++attempts;});
    require(attempts==2,"failed preparation committed or successful preparation rerun");
    std::cout<<"scalar cases="<<cases<<" samples="<<samples<<" mismatches=0 negative="<<negative<<" prepared=2 invisible=0 retry-attempts="<<attempts<<"\n";
  }catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
}
