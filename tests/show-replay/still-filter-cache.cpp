#include <context.h>
#include <image_layer.h>
#include <frei0r_freej.h>
#include <frei0r/bundle.h>
#include <frei0r-inventory.h>
#include <soft_screen.h>
#include <blitter.h>
#include <mixer.h>
#include "still_filter_cache.h"
#include "../../src/sdl_pixels.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace freej_engine {
struct StillCacheTestAccess {
  static void limit(std::size_t bytes) {
    auto *b=StillFilterCache::budget();std::lock_guard lock(b->mutex);b->limit=bytes;
    while(b->used>bytes && b->first)b->first->clear(*b);
  }
  static std::size_t used() {
    auto *b=StillFilterCache::budget();std::lock_guard lock(b->mutex);return b->used;
  }
  static void fail_next() {
    auto *b=StillFilterCache::budget();std::lock_guard lock(b->mutex);b->fail_next_allocation=true;
  }
};
}
struct PluggerTestAccess {
  static bool bind(Context &env,const f0r_plugin_descriptor_t *d) {return env.plugger.register_builtin(&env,d);}
};
namespace {
using namespace freej_engine;
using Pixels=std::vector<std::uint32_t>;
unsigned cases=0;
void require(bool ok,const char *why) {if(!ok)throw std::runtime_error(why);}
void pass(const std::string &name) {++cases;std::printf("PASS %s\n",name.c_str());}
struct Observe {
  std::uint64_t time=0;
  observation::Ledger ledger{8192,128,{[](void *p) noexcept {return ++*static_cast<std::uint64_t *>(p);},&time}};
  Observe() {observation::active=&ledger;}
  ~Observe() {observation::active=nullptr;}
  unsigned calls() const {
    auto spans=ledger.spans();return std::count_if(spans.begin(),spans.end(),[](auto &s) {return s.stage==observation::Stage::filter;});
  }
};
Pixels input(int w=16,int h=16,unsigned salt=0) {
  Pixels p(std::size_t(w)*h);
  for(int y=0;y<h;++y)for(int x=0;x<w;++x)
    p[y*w+x]=((unsigned(x+y)%5==0?0u:255u)<<24)|((x*13+y+salt)%256<<16)|((x+y*17+salt)%256<<8)|((x*3+y*7+salt)%256);
  return p;
}
Pixels oracle(Pixels p,int w,int h,bool invert) {
  if(invert) {for(auto &v:p)v^=0x00ffffff;return p;}
  auto out=p;
  constexpr int gx[3][3]={{-1,0,1},{-2,0,2},{-1,0,1}},gy[3][3]={{-1,-2,-1},{0,0,0},{1,2,1}};
  for(int y=1;y<h-1;++y)for(int x=1;x<w-1;++x)for(unsigned c=0;c<3;++c) {
    int a=0,b=0;
    for(int j=-1;j<=1;++j)for(int i=-1;i<=1;++i) {
      auto v=(p[(y+j)*w+x+i]>>(c*8))&255;a+=int(v)*gx[j+1][i+1];b+=int(v)*gy[j+1][i+1];
    }
    out[y*w+x]=(out[y*w+x]&~(255u<<(c*8)))|(unsigned(std::min(255,std::abs(a)+std::abs(b)))<<(c*8));
  }
  return out;
}
std::shared_ptr<Filter> lookup(Context &env,const char *id) {
  for(auto &row:env.plugger.catalog())if(row.first==id)return row.second;
  throw std::runtime_error(std::string("missing required audited effect ")+id);
}
struct Host {
  Context env;
  ImageLayer image;
  std::unique_ptr<FilterInstance> effect;
  SoftScreen *screen=nullptr;
  Pixels source;
  explicit Host(const char *id=nullptr) {
    auto owner=std::make_unique<SoftScreen>();require(owner->init(32,32,32),"screen init");
    require(env.add_screen(owner.get()),"screen attachment");screen=owner.release();
    replace(input());require(screen->add_layer(&image),"image attachment");image.active=true;
    env.show_frame_output=[](ViewPort &) {};
    if(id)apply(lookup(env,id));
  }
  void replace(Pixels p,int w=16,int h=16) {
    auto surface=freej_mixer::Surface(SDL_CreateSurface(w,h,freej_pixel_format()),SDL_DestroySurface);
    require(bool(surface),"source allocation");
    for(int y=0;y<h;++y)std::memcpy(static_cast<char *>(surface->pixels)+y*surface->pitch,p.data()+y*w,w*4);
    require(image.set_surface(surface.get(),"synthetic-private-still"),"source replacement");
    SDL_FillSurfaceRect(surface.get(),nullptr,0); // producer input must be an owned copy.
    source=std::move(p);image.active=true;
  }
  void apply(const std::shared_ptr<Filter> &prototype) {
    effect.reset(prototype->apply(&image));require(bool(effect),"filter application");
  }
  FrameLease tick() {env.cafudda(0);auto frame=FrameAccess::layer(image);require(bool(frame),"frame publication");return frame;}
};

void mechanism() {
  StillCacheTestAccess::limit(0);StillCacheTestAccess::limit(64*1024*1024);
  StillFilterCache cache;
  FrameStore frames;
  std::array<std::uint32_t,1024> output{};unsigned computed=0;
  auto compute=[&] {output.fill(++computed);return output.data();};
  StillFilterCache::Key key{output.data(),&cache,&frames,&output,&computed,1,1,8,8,1,32,1,0,true};
  FrameLayout layout{8,8,32,FrameFormat::rgba32};
  auto first=cache.prepare(key,layout,frames,compute),same=cache.prepare(key,layout,frames,compute);
  require(first && same && computed==1 && first->pixels==same->pixels,"cache hit missing");
  same->pixels[0]=99;
  require(cache.prepare(key,layout,frames,compute)->pixels[0]==1 && first->pixels[0]==1,"publication aliased private cache");
  pass("mechanism/owned-result-no-publication-alias");
  std::vector<std::pair<std::string,StillFilterCache::Key>> changed;
  auto add=[&](const char *name,auto mutate) {auto next=key;mutate(next);changed.emplace_back(name,next);};
  add("source",[](auto &k){k.source=nullptr;});
  add("source-revision",[](auto &k){++k.source_revision;});
  add("instance",[](auto &k){k.instance=nullptr;});
  add("filter-revision",[](auto &k){++k.filter_revision;});
  add("prototype",[](auto &k){k.prototype=nullptr;});
  add("core",[](auto &k){k.core=nullptr;});add("output",[](auto &k){k.output=nullptr;});
  add("width",[](auto &k){k.width=16;k.pitch=64;});add("height",[](auto &k){k.height=16;});
  add("pitch",[](auto &k){k.pitch=48;});add("format",[](auto &k){++k.format;});
  add("publication-format",[](auto &k){++k.publication_format;});
  add("chain",[](auto &k){++k.chain_length;});add("parameters",[](auto &k){++k.parameters;});
  add("enabled",[](auto &k){k.enabled=false;});
  for(auto &[name,next]:changed) {
    cache.invalidate();auto a=cache.prepare(key,layout,frames,compute);auto before=computed;
    auto b=cache.prepare(next,layout,frames,compute);auto c=cache.prepare(next,layout,frames,compute);
    require(a && b && c && computed==before+1 && b->pixels==c->pixels,"key mutation reused stale result");
    pass("key/"+name);
  }
  cache.invalidate();StillCacheTestAccess::fail_next();auto before=computed;
  require(!cache.prepare(key,layout,frames,compute) && computed==before && StillCacheTestAccess::used()==0,
          "allocation failure computed or retained cache");
  require(bool(cache.prepare(key,layout,frames,compute)),"allocation failure did not recover");
  pass("mechanism/allocation-failure-before-dispatch");
  cache.invalidate();
  bool threw=false;
  try {cache.prepare(key,layout,frames,[]() -> std::uint32_t * {throw std::runtime_error("injected computation error");});}
  catch(const std::runtime_error &) {threw=true;}
  require(threw && StillCacheTestAccess::used()==0,"exception retained cache payload");
  before=computed;cache.prepare(key,layout,frames,compute);require(computed==before+1,"error left a false hit");
  cache.invalidate();
  require(!cache.prepare(key,layout,frames,[]() -> std::uint32_t * {return nullptr;}) && StillCacheTestAccess::used()==0,
          "failed computation retained result");
  pass("mechanism/error-and-null-result-invalidate");
  StillCacheTestAccess::limit(256);
  StillFilterCache second;
  cache.prepare(key,layout,frames,compute);before=computed;
  second.prepare(key,layout,frames,compute);cache.prepare(key,layout,frames,compute);
  require(computed==before+2 && StillCacheTestAccess::used()==256,"LRU eviction or byte cap failed");
  cache.invalidate();second.invalidate();
  StillCacheTestAccess::limit(255);before=computed;
  require(!cache.prepare(key,layout,frames,compute) && computed==before && StillCacheTestAccess::used()==0,
          "oversize result exceeded budget");
  StillCacheTestAccess::limit(64*1024*1024);
  pass("mechanism/LRU-eviction-and-oversize-fallback");
}

void real_still(const char *id) {
  Host host(id);Observe observed;
  const bool invert=std::string(id)=="invert0r";
  auto expected=oracle(host.source,16,16,invert);
  const auto initial=observed.calls();
  auto held=host.tick();require(held->pixels==expected,"first real effect pixels differ");
  for(int n=0;n<4;++n) {
    host.image.set_position(n,n+1);
    host.image.blitter->set_placement(SDL_Rect{n,n,16,16},LayoutFit::contain,n==0?0:128);
    require(host.tick()->pixels==expected,"placement or opacity changed source-space result");
  }
  require(observed.calls()==initial+1,"immutable still did not compute exactly once");
  require(StillCacheTestAccess::used()==16*16*4,"result payload accounting");
  static_cast<std::uint32_t *>(host.image.buffer)[0]^=123;
  require(host.tick()->pixels==expected && held->pixels==expected,"public frame alias poisoned private result");
  pass(std::string(id)+"/real-dispatch-once-placement-opacity-owned-pixels");
  auto before=observed.calls();host.effect->active=false;
  require(host.tick()->pixels==host.source && observed.calls()==before,"disabled filter used stale result");
  require(StillCacheTestAccess::used()==0,"disabled filter retained result");
  host.effect->active=true;require(host.tick()->pixels==expected && observed.calls()==before+1,"reactivation failed");
  require(host.effect->reset_frame(),"reset filter");host.tick();
  require(observed.calls()==before+2,"reset did not invalidate");
  pass(std::string(id)+"/enabled-state-and-reset-revision");
  host.replace(input(16,16,43));expected=oracle(host.source,16,16,invert);
  before=observed.calls();require(host.tick()->pixels==expected && observed.calls()==before+1,"replacement false hit");
  require(held->pixels==oracle(input(),16,16,invert),"replacement changed held publication");
  before=observed.calls();host.screen->rem_layer(&host.image);
  require(StillCacheTestAccess::used()==0,"detach retained result");
  require(host.screen->add_layer(&host.image),"reattach still");host.image.active=true;
  require(host.tick()->pixels==expected && observed.calls()==before+1,"reattach reused invalidated cache");
  pass(std::string(id)+"/source-replacement-detach-and-held-generations");
  before=observed.calls();auto *saved_output=host.effect->outframe;host.effect->outframe=nullptr;
  host.env.cafudda(0);require(StillCacheTestAccess::used()==0,"error retained result");
  host.effect->outframe=saved_output;
  require(host.tick()->pixels==expected && observed.calls()==before+2,"error reused stale cache");
  pass(std::string(id)+"/dispatch-error-invalidates");
  host.image.close();require(StillCacheTestAccess::used()==0,"close retained payload");
  host.replace(input(8,16,7),8,16);require(host.effect->prepare_frame(8,16),"resize filter");
  before=observed.calls();require(host.tick()->pixels==oracle(host.source,8,16,invert) && observed.calls()==before+1,
                                  "layout/source generation false hit");
  pass(std::string(id)+"/close-reload-resize");
  host.image.close();host.replace(input());require(host.effect->prepare_frame(16,16),"restore geometry");
  StillCacheTestAccess::fail_next();before=observed.calls();
  require(host.tick()->pixels==oracle(host.source,16,16,invert) && observed.calls()==before+1 && StillCacheTestAccess::used()==0,
          "real allocation failure did not dispatch ordinary effect exactly once");
  host.tick();host.tick();require(observed.calls()==before+2,"real allocation recovery failed to cache");
  pass(std::string(id)+"/allocation-failure-ordinary-once-recovery");
  StillCacheTestAccess::limit(1024);
  before=observed.calls();
  {
    Host competing(id);
    // Both instances exist before the following check. The recomputation must
    // discriminate LRU pressure, independently of instance lifetime controls.
    host.tick();before=observed.calls();
    require(competing.tick()->pixels==oracle(competing.source,16,16,invert),"competing still pixels");
    require(host.tick()->pixels==oracle(host.source,16,16,invert) && observed.calls()==before+2 &&
            StillCacheTestAccess::used()==1024,"real still eviction failed or exceeded budget");
  }
  require(held->pixels==oracle(input(),16,16,invert),"eviction changed a held generation");
  pass(std::string(id)+"/real-LRU-eviction-and-held-generation");
  StillCacheTestAccess::limit(0);before=observed.calls();
  require(host.tick()->pixels==oracle(host.source,16,16,invert) &&
          host.tick()->pixels==oracle(host.source,16,16,invert) && observed.calls()==before+2 &&
          StillCacheTestAccess::used()==0,"budget refusal did not execute ordinary path once per frame");
  StillCacheTestAccess::limit(64*1024*1024);
  host.tick();host.tick();require(observed.calls()==before+3,"budget recovery failed");
  pass(std::string(id)+"/real-budget-refusal-and-recovery");
  auto *escaped=static_cast<std::uint32_t *>(host.image.feed());escaped[0]^=0x00112233;host.source[0]^=0x00112233;
  expected=oracle(host.source,16,16,invert);before=observed.calls();
  require(host.tick()->pixels==expected && host.tick()->pixels==expected && observed.calls()==before+2,
          "writable native feed was cached or mutation was lost");
  require(StillCacheTestAccess::used()==0,"exposed source retained result");
  pass(std::string(id)+"/mutable-alias-revokes-immutability");
  host.replace(input());before=observed.calls();host.tick();host.tick();
  require(observed.calls()==before+1,"new private generation did not regain eligibility");
  auto prototype=lookup(host.env,id);host.effect.reset();host.apply(prototype);
  before=observed.calls();host.tick();require(observed.calls()==before+1,"replacement instance false hit");
  auto second=std::unique_ptr<FilterInstance>(prototype->apply(&host.image));require(bool(second),"second chain effect");
  before=observed.calls();host.tick();host.tick();
  require(observed.calls()==before+4 && StillCacheTestAccess::used()==0,"mixed chain was reused");
  host.effect->rem();host.image.filters.append(host.effect.get());host.tick();
  require(observed.calls()==before+6,"reordered mixed chain suppressed calls");
  second.reset();
  pass(std::string(id)+"/new-generation-instance-and-mixed-chain-exclusion");
  host.effect->parameters.append(new Parameter(Parameter::NUMBER));
  before=observed.calls();host.tick();host.tick();
  require(observed.calls()==before+2 && StillCacheTestAccess::used()==0,"unproven parameters were cached");
  pass(std::string(id)+"/unexpected-parameter-state-excluded");
}

void peer_isolation(const char *id) {
  Host primary(id),peer(id);Observe observed;
  const bool invert=std::string(id)=="invert0r";
  auto expected=oracle(primary.source,16,16,invert);
  auto held=primary.tick();peer.tick();
  auto *prototype=static_cast<Freior *>(primary.effect->proto);
  const auto generation=prototype->still_revision(primary.effect.get());
  require(generation && StillCacheTestAccess::used()==2048,"two private stills did not retain both results");
  auto unchanged=[&] {
    const auto before=observed.calls();
    require(primary.tick()->pixels==expected && observed.calls()==before &&
            prototype->still_revision(primary.effect.get())==generation && held->pixels==expected,
            "peer lifecycle or error invalidated unchanged still");
  };
  for(int n=0;n<3;++n) {
    peer.replace(input(16,16,31+n));peer.tick();unchanged();
    require(peer.effect->reset_frame(),"peer reset failed");peer.tick();unchanged();
    peer.effect.reset();unchanged();
    peer.apply(lookup(peer.env,id));peer.tick();unchanged();
    auto *output=peer.effect->outframe;peer.effect->outframe=nullptr;
    peer.env.cafudda(0);peer.effect->outframe=output;unchanged();peer.tick();unchanged();
    peer.replace(input(8,16,n),8,16);require(peer.effect->prepare_frame(8,16),"peer resize failed");
    peer.tick();unchanged();
    peer.replace(input());require(peer.effect->prepare_frame(16,16),"peer restore failed");peer.tick();unchanged();
    {Host temporary(id);temporary.tick();unchanged();}
    unchanged();
  }
  pass(std::string(id)+"/unchanged-still-hits-through-3-peer-lifecycle-error-mutation-rounds");
}

void address_reuse(const char *id) {
  Host host;auto owner=lookup(host.env,id);auto *prototype=static_cast<Freior *>(owner.get());
  alignas(FilterInstance) std::array<std::byte,sizeof(FilterInstance)> storage;
  auto make=[&] {
    return std::unique_ptr<FilterInstance,void (*)(FilterInstance *)>(
      std::construct_at(reinterpret_cast<FilterInstance *>(storage.data()),owner.get()),
      [](FilterInstance *p) {std::destroy_at(p);});
  };
  Observe observed;
  auto first=make();require(first->apply(&host.image),"placed first instance");
  const auto address=first.get();
  const auto old_revision=prototype->still_revision(first.get());
  auto held=host.tick();const auto pixels=held->pixels;first.reset();
  require(prototype->still_revision(address)==0,"destroyed instance retained revision record");
  auto second=make();require(second.get()==address && second->apply(&host.image),"same-address replacement instance");
  require(prototype->still_revision(second.get()) && prototype->still_revision(second.get())!=old_revision,
          "instance address reuse retained the old epoch");
  const auto before=observed.calls();require(host.tick()->pixels==pixels && observed.calls()==before+1 && held->pixels==pixels,
                                           "same-address replacement used stale result");
  second.reset();require(prototype->still_revision(address)==0,"replacement teardown leaked revision");
  pass(std::string(id)+"/same-address-instance-reuse-and-record-teardown");
}

struct Temporal {unsigned width,height,calls=0;};
unsigned temporal_calls=0;
int init() {return 1;}void deinit() {}
void info(f0r_plugin_info_t *p) {*p={"Sobel","FreeJ tests",0,F0R_COLOR_MODEL_RGBA8888,1,0,1,0,"temporal exclusion"};}
void parameter(f0r_param_info_t *,int) {}void set(f0r_instance_t,f0r_param_t,int) {}void get(f0r_instance_t,f0r_param_t,int) {}
f0r_instance_t construct(unsigned w,unsigned h) {return new Temporal{w,h};}
void destruct(f0r_instance_t p) {delete static_cast<Temporal *>(p);}
void update(f0r_instance_t p,double time,const uint32_t *in,uint32_t *out) {
  auto &fx=*static_cast<Temporal *>(p);++fx.calls;++temporal_calls;
  for(unsigned i=0;i<fx.width*fx.height;++i)out[i]=(in[i]&0xff000000)|((fx.calls+unsigned(time*30))&255)*0x010101;
}
const f0r_plugin_descriptor_t temporal{F0R_PLUGIN_DESCRIPTOR_SIZE,F0R_PLUGIN_DESCRIPTOR_VERSION,
  "cache-temporal",init,deinit,info,parameter,construct,destruct,set,get,update,nullptr};
void excluded_temporal() {
  Host host;require(PluggerTestAccess::bind(host.env,&temporal),"temporal registration");
  host.apply(lookup(host.env,temporal.id));Observe observed;
  auto before=temporal_calls;host.image.blitter->set_placement(SDL_Rect{0,0,16,16},LayoutFit::contain,0);
  auto a=host.tick(),b=host.tick(),c=host.tick();
  require(temporal_calls==before+3 && observed.calls()==3 && a->pixels!=b->pixels && b->pixels!=c->pixels &&
          StillCacheTestAccess::used()==0,"temporal display-name alias was suppressed at zero opacity");
  pass("exclusions/real-temporal-3-calls-zero-opacity-name-collision");
}
}
int main() {
  try {
    mechanism();excluded_temporal();
    const bool audited=std::string(FREEJ_INVENTORY_ARCHIVE_SHA256)==
      "c4f562d09f9fce1877981eeb52820b02ec47d306615b79af8d9055ed8bce82f3";
    if(audited) {
      real_still("sobel");real_still("invert0r");
      peer_isolation("sobel");peer_isolation("invert0r");
      address_reuse("sobel");address_reuse("invert0r");
    }
    else {Context env;for(auto &row:env.plugger.catalog())
      require(static_cast<Freior *>(row.second.get())->audited_still_effect()==Freior::StillEffect::none,"unaudited artifact admitted");
      pass("exclusions/unaudited-all-available-registrations");}
    require(StillCacheTestAccess::used()==0,"teardown leaked cache payload");
    std::printf("executed=%u failed=0 skipped=0\n",cases);return 0;
  } catch(const std::exception &error) {std::fprintf(stderr,"FAIL %s\n",error.what());return 1;}
}
