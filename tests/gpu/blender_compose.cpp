#include "gpu/live.h"
#include "gpu/snapshot.h"
#include "engine/plane_access.h"
#include "blender_layer_test.h"
#include "replay_fixture.h"
#include <blender_layer.h>
#include <sdl_screen.h>
#include <blitter.h>
#include <closure.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <algorithm>
using namespace freej_gpu;
using freej_gpu_test::require;
using freej_engine::FrameAccess;
namespace {
struct Source:BlenderLayer {
  using BlenderLayer::BlenderLayer;
  void move(int x,int y){set_position(x,y);deferred_calls->do_jobs();}
};
struct Raster:Layer {
  std::vector<std::uint32_t> pixels;
  Raster(unsigned w,unsigned h):pixels(w*h){geo.init(w,h,32);opened=true;}
  void *feed() override{return pixels.data();}
  void publish(){publish_frame(pixels.data());}
  void move(int x,int y){set_position(x,y);deferred_calls->do_jobs();}
};
struct CounterFilter:Filter {
  unsigned calls=0;
  CounterFilter(){set_name("Blender tick counter");}
  int type() override{return 0;}
  void init_parameters(Linklist<Parameter>&) override{}
  FilterInstance* new_instance() override{return new Instance(*this);}
  struct Instance:FilterInstance {
    CounterFilter& owner;
    Instance(CounterFilter& o):FilterInstance(&o),owner(o){}
    std::uint32_t* process(float,std::uint32_t* p) override{++owner.calls;p[0]=0xff00ff00;return p;}
  };
};
void dump(const std::filesystem::path& path,const std::vector<std::uint32_t>& p,unsigned w,unsigned h){
  std::ofstream out(path,std::ios::binary);out<<"P6\n"<<w<<' '<<h<<"\n255\n";
  for(auto v:p){const char rgb[]={char(v>>16),char(v>>8),char(v)};out.write(rgb,3);}require(bool(out),"capture write");
}
void generations(BlenderLayer& layer){
  auto lease=FrameAccess::raw_layer(layer);require(bool(lease),"initial publication");
  for(int n=0;n<12;++n){BlenderLayerTestAccess::tick(layer);require(FrameAccess::raw_layer(layer)==lease,"held Blender generation changed");}
  CounterFilter filter;
  auto* instance=filter.apply(&layer);require(instance,"filter init");
  for(int n=0;n<12;++n)BlenderLayerTestAccess::tick(layer);
  require(filter.calls==12,"stateful filter tick count");require(FrameAccess::raw_layer(layer)->pixels[0]==0xff00ff00,"filter output");
  instance->rem();delete instance;BlenderLayerTestAccess::tick(layer);
  require(FrameAccess::raw_layer(layer)->pixels==lease->pixels,"filter removal restores source");
  lease=FrameAccess::raw_layer(layer);BlenderLayerTestAccess::tick(layer);
  require(FrameAccess::raw_layer(layer)==lease,"unfiltered generation after filter removal");
}
}
int main(int argc,char** argv)try{
  require(argc==4,"usage: blender-compose fixture output generation|capture|display|loss|pressure");
  std::string mode=argv[3];const bool generation=mode=="generation";
  if(!generation){if(mode=="loss")enable_auto_live_for_test();else enable_live();}
  SdlScreen screen(generation);require(screen.init(400,300,32),"screen init");
  auto layer=std::make_unique<Source>(BlenderLayer::Clock::now,true);
  require(layer->init(64,64)&&layer->open(argv[1])&&layer->seek(0),"real Blender source");
  if(generation){generations(*layer);std::cout<<"PASS held generation/filter contract\n";return 0;}
  require(layer->cameras().size()==1&&layer->selectCamera(layer->cameras()[0].node)&&layer->seek(0),"authored camera");
  require(layer->clips().size()==1&&layer->selectClip(layer->clips()[0].id)&&layer->seek(0),"selected animation clip");
  std::cout<<"Backend "<<layer->rendererName()<<'\n';
  const std::filesystem::path dest=argv[2];std::filesystem::create_directories(dest);
  Raster bg(400,300);
  for(unsigned y=0;y<300;++y)for(unsigned x=0;x<400;++x)bg.pixels[y*400+x]=0xff000000|(((x/20+y/20)%2)?0x234567:0x9abcde);
  require(screen.add_layer(&bg)&&screen.add_layer(layer.get()),"live attach");
  require(bg.set_blit("SDL")&&layer->set_blit("SRCALPHA"),"live modes");bg.publish();
  layer->move(30,40);
  const auto initial=FrameAccess::raw_layer(*layer);require(bool(initial),"lease");
  unsigned partial=0,upper=0,lower=0;
  for(unsigned y=0;y<64;++y)for(unsigned x=0;x<64;++x){auto p=initial->pixels[y*64+x];partial+=p>>24>0&&p>>24<255;if(p>>24)(y<32?upper:lower)++;}
  require(partial>40&&upper>lower,"triangle alpha and top-row orientation");
  SdlScreen cpu(true);require(cpu.init(400,300,32),"independent CPU screen");
  Raster cbg(400,300),fg(64,64);cbg.pixels=bg.pixels;cbg.publish();
  require(cpu.add_layer(&cbg)&&cpu.add_layer(&fg)&&cbg.set_blit("SDL")&&fg.set_blit("SRCALPHA"),"CPU attach");
  std::ofstream metrics(dest/"metrics.jsonl");
  std::uint64_t previous_upload=0,hold_upload=0;
  std::uint64_t hold_backend_reads=0;
  for(unsigned tick=0;tick<18;++tick){
    if(tick==5){layer->move(107,83);require(layer->geo.x==107&&layer->geo.y==83,"move applied");}
    if(tick==8){
      auto part=layer->parts().at(0).id;freej::blender::PartControls controls;controls.position[0]=.35;
      require(layer->setControls(part,controls)&&layer->seek(.25),"changed source controls/seek");
      require(FrameAccess::raw_layer(*layer)->pixels!=initial->pixels,"discriminating scene change");
    }
    if(tick==10)require(layer->resize(96,64),"source resize");
    if(tick==16){screen.rem_layer(layer.get());layer.reset();}
    if(tick==14&&mode=="loss")fault_live_for_test(screen,LiveFault::loss);
    if(tick==14&&mode=="pressure")fault_live_for_test(screen,LiveFault::pressure);
    if(layer)BlenderLayerTestAccess::tick(*layer);
    auto lease=layer?FrameAccess::raw_layer(*layer):freej_engine::FrameLease{};
    if(lease){
      fg.geo.init(lease->layout.width,lease->layout.height,32);fg.need_crop=true;fg.move(layer->geo.x,layer->geo.y);
      fg.pixels=lease->pixels;fg.publish();fg.active=true;
      require(layer->frameInfo().seconds==(tick>=8?.25:0.),"scene clock preserved through hold/move/resize/fallback");
    }else fg.active=false;
    cpu.clear();cpu.blit_layers();
    auto* raw=static_cast<std::uint32_t*>(cpu.get_surface());std::vector<std::uint32_t> expected(raw,raw+400*300);
    const auto before=live_stats(screen);screen.clear();screen.blit_layers();screen.show();const auto after=live_stats(screen);
    if(tick<14||mode=="capture"||mode=="display")require(!after.cpu_device&&after.costs.gpu_draws==before.costs.gpu_draws+(layer?2:1),"real compositor draws");
    if(tick==14&&mode=="loss")require(after.cpu_device&&!after.reason.empty(),"device loss CPU fallback reason");
    if(tick==14&&mode=="pressure")require(after.costs.cpu_commits>before.costs.cpu_commits,"pressure CPU region fallback");
    if(mode=="display"){
      require(after.costs.download_bytes==before.costs.download_bytes,"display-only compositor downloaded");
      require(after.presents==before.presents+1,"actual live present");
    }else{
      auto actual=capture_live(screen);require(actual&&actual->pixels.size()==expected.size(),"capture extent");
      dump(dest/(std::to_string(tick)+"-cpu.ppm"),expected,400,300);dump(dest/(std::to_string(tick)+"-gpu.ppm"),actual->pixels,400,300);
      if(actual->pixels!=expected){auto n=std::mismatch(actual->pixels.begin(),actual->pixels.end(),expected.begin()).first-actual->pixels.begin();std::cerr<<"mismatch tick="<<tick<<" x="<<n%400<<" y="<<n/400<<" actual="<<std::hex<<actual->pixels[n]<<" expected="<<expected[n]<<std::dec<<'\n';}
      require(actual->pixels==expected,"CPU/GPU exact composition mismatch");
    }
    const auto uploaded=after.costs.upload_bytes-previous_upload;previous_upload=after.costs.upload_bytes;
    if(tick==1){hold_upload=after.costs.upload_bytes;hold_backend_reads=BlenderLayerTestAccess::costs(*layer).reads;}
    if(tick>=2&&tick<=7){
      require(after.costs.upload_bytes==hold_upload,"held/moved source uploaded again");
      require(BlenderLayerTestAccess::costs(*layer).reads==hold_backend_reads,"held/moved source rendered/read again");
    }
    if(tick==8)require(uploaded==64*64*4,"changed generation upload size");
    if(tick==10)require(uploaded==96*64*4,"resized generation upload size");
    metrics<<"{\"tick\":"<<tick<<",\"uploadBytes\":"<<uploaded<<",\"downloadBytes\":"<<after.costs.download_bytes-before.costs.download_bytes
      <<",\"gpuDraws\":"<<after.costs.gpu_draws-before.costs.gpu_draws<<",\"cpu\":"<<after.cpu_device
      <<",\"uploadRecordNs\":"<<(after.upload_record_ns>=before.upload_record_ns?after.upload_record_ns-before.upload_record_ns:0)
      <<",\"uploadCalls\":"<<(after.upload_calls>=before.upload_calls?after.upload_calls-before.upload_calls:0);
    if(layer){auto f=layer->frameInfo();auto c=BlenderLayerTestAccess::costs(*layer);metrics<<",\"request\":"<<f.request<<",\"seconds\":"<<f.seconds<<",\"renderAndPoseMs\":"<<c.render_and_pose_ms<<",\"backendReadMs\":"<<c.read_ms<<",\"backendReads\":"<<c.reads<<",\"backendBytes\":"<<c.bytes;}
    metrics<<"}\n";
  }
  require(initial->pixels.size()==4096,"retained Blender lease survives destroy");
  auto resources=live_resources_for_test(screen,true);require(resources.bytes<=resources.limit&&resources.peak_inflight<=3,"bounded compositor resources");
  cpu.rem_layer(&fg);cpu.rem_layer(&cbg);screen.rem_layer(&bg);
  std::cout<<"PASS 18 Blender live ticks; backend=EGL; mode="<<mode<<" boundedBytes="<<resources.peak_bytes<<"\n";
  return 0;
}catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
