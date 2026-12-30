#include <context.h>
#include <frei0r_freej.h>
#include <frei0r/bundle.h>
#include <frei0r-inventory.h>
#include "filter_chain.h"
#include "frei0r_effect_audit.h"
#include "portable_operations.h"
#include "../../src/windows/mix.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

struct PluggerTestAccess {
  static bool bind(Context &env, const f0r_plugin_descriptor_t *d) {
    return env.plugger.register_builtin(&env, d);
  }
};

namespace {
using Pixels = std::vector<std::uint32_t>;
using Effect = Freior::StillEffect;
unsigned cases = 0;
void require(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
void pass(const std::string &name) { ++cases; std::printf("PASS %s\n", name.c_str()); }
std::shared_ptr<Filter> lookup(Context &env, const char *id) {
  for (auto &row : env.plugger.catalog()) if (row.first == id) return row.second;
  throw std::runtime_error(std::string("missing registration: ") + id);
}
std::shared_ptr<FilterInstance> instance(const std::shared_ptr<Filter> &prototype) {
  return std::shared_ptr<FilterInstance>(prototype->new_instance());
}

// Independent scalar oracle in canonical byte lanes. Alpha is never weighted
// into the gradient; hidden RGB participates even when alpha is zero.
Pixels expected(const Pixels &in, int width, int height, bool invert) {
  Pixels out = in;
  if (invert) { for (auto &p : out) p ^= 0x00ffffffu; return out; }
  constexpr int horizontal[3][3] = {{-1,0,1},{-2,0,2},{-1,0,1}};
  constexpr int vertical[3][3] = {{1,2,1},{0,0,0},{-1,-2,-1}};
  for (int y=1; y<height-1; ++y) for (int x=1; x<width-1; ++x) {
    std::uint32_t p = in[y*width+x] & 0xff000000u;
    for (unsigned lane=0; lane<3; ++lane) {
      int gx=0, gy=0;
      for (int j=-1; j<=1; ++j) for (int i=-1; i<=1; ++i) {
        const auto v = (in[(y+j)*width+x+i] >> (lane*8)) & 255;
        gx += int(v)*horizontal[j+1][i+1]; gy += int(v)*vertical[j+1][i+1];
      }
      p |= unsigned(std::min(255,std::abs(gx)+std::abs(gy))) << (lane*8);
    }
    out[y*width+x] = p;
  }
  return out;
}

Pixels fixture(int w, int h, int kind) {
  Pixels in(std::size_t(w)*h);
  constexpr unsigned alpha[] = {0,1,127,254,255};
  for (int y=0;y<h;++y) for(int x=0;x<w;++x) {
    if(kind==5) {
      in[y*w+x] = x==0 && y==h-2 ? 0x005f0177u : x==w-1 && y==0 ? 0x7ffa1025u : 0;
    } else {
      const unsigned r = kind==0 ? 37 : kind==2 ? ((x+y)%2)*255 : (x*7+y*3)%256;
      const unsigned g = kind==0 ? 91 : kind==2 ? (x%2)*239 : (x*2+y*11)%256;
      const unsigned b = kind==0 ? 149 : kind==2 ? (y%2)*197 : (x*13+y*5)%256;
      const unsigned a = kind==3 ? 0 : kind==4 ? alpha[(x+y)%5] : 255;
      in[y*w+x] = (a<<24)|(r<<16)|(g<<8)|b;
    }
  }
  return in;
}

void pixels() {
  Context env;
  const char *names[] = {"constant","ramp","checker","hidden-rgb","alpha","border-impulses"};
  for (const char *id : {"sobel","invert0r"}) {
    const bool invert = std::string(id)=="invert0r";
    const auto prototype=lookup(env,id);
    require(static_cast<Freior *>(prototype.get())->info.num_params==0,"audited effect parameters changed");
    for (const auto size : {std::pair{8,8},std::pair{16,24},std::pair{2048,8},std::pair{8,2048}}) {
      const auto [w,h]=size;
      auto effect=instance(prototype);
      freej_engine::FilterChain chain; chain.add(effect);
      for (int kind=0;kind<int(std::size(names));++kind) {
        const auto in=fixture(w,h,kind), oracle=expected(in,w,h,invert);
        require(in!=oracle,"fixture cannot distinguish skipped effect");
        Pixels scalar(in.size());
        freej_ops::exact_filter_pixels(invert ? freej_ops::Operation::invert : freej_ops::Operation::sobel,
            in.data(),scalar.data(),unsigned(w),unsigned(h));
        require(scalar==oracle,"portable operation differs from independent plugin oracle");
        // Pitched rows plus a deliberately unaligned start; poison all padding.
        const int stride=w+5;
        Pixels padded(std::size_t(stride)*h+1,0xdeadc0de);
        require(reinterpret_cast<std::uintptr_t>(padded.data()+1)%16!=0,
                "caller alignment negative control was not injected");
        for(int y=0;y<h;++y) std::copy_n(in.data()+y*w,w,padded.data()+1+y*stride);
        const auto saved=padded;
        for (double t : {0.0,0.125,12345.75}) {
          auto frame=chain.process({padded.data()+1,w,h,stride*4},t);
          require(frame.width==w && frame.height==h && frame.pitch==w*4,"output geometry changed");
          require(std::equal(oracle.begin(),oracle.end(),static_cast<const std::uint32_t *>(frame.pixels)),
                  "effect differs from independent oracle across time, alpha or copied borders");
          require(padded==saved,"caller pixels or padding changed");
        }
        auto wrong=oracle; wrong[w+1]^=1;
        const auto actual=chain.process({padded.data()+1,w,h,stride*4},0.125);
        require(!std::equal(wrong.begin(),wrong.end(),static_cast<const std::uint32_t *>(actual.pixels)),
                "corrupted-channel negative control failed");
        if(kind==3) {
          auto weighted=in; for(auto &p:weighted) p=0;
          require(expected(weighted,w,h,invert)!=oracle,"hidden RGB control is not discriminating");
        }
        pass(std::string(id)+"/"+names[kind]+"/"+std::to_string(w)+"x"+std::to_string(h)+"/3-times");
      }
    }
  }
}

struct Clock { unsigned w,h,calls=0; };
unsigned clock_calls=0;
const char *clock_name="Sobel";
int init() { return 1; }
void deinit() {}
void info(f0r_plugin_info_t *p) {
  *p={clock_name,"FreeJ tests",F0R_PLUGIN_TYPE_FILTER,F0R_COLOR_MODEL_RGBA8888,1,0,1,0,"zero-parameter temporal control"};
}
void param(f0r_param_info_t *,int) {}
f0r_instance_t construct(unsigned w,unsigned h) { return new Clock{w,h}; }
void destruct(f0r_instance_t p) { delete static_cast<Clock *>(p); }
void set(f0r_instance_t,f0r_param_t,int) {}
void get(f0r_instance_t,f0r_param_t,int) {}
void update(f0r_instance_t p,double time,const uint32_t *in,uint32_t *out) {
  auto &fx=*static_cast<Clock *>(p); ++fx.calls; ++clock_calls;
  require(reinterpret_cast<std::uintptr_t>(in)%16==0 && reinterpret_cast<std::uintptr_t>(out)%16==0,
          "plugin buffers lost ABI alignment");
  const unsigned value=(unsigned(time*31)+fx.calls)&255;
  for(unsigned i=0;i<fx.w*fx.h;++i) out[i]=(in[i]&0xff000000u)|value*0x010101u;
}
const f0r_plugin_descriptor_t temporal={F0R_PLUGIN_DESCRIPTOR_SIZE,F0R_PLUGIN_DESCRIPTOR_VERSION,
  "audit-clock",init,deinit,info,param,construct,destruct,set,get,update,nullptr};

// Keep this decision independent of the production helper. The exact audited
// artifact must exercise its hard positive; every other artifact takes only
// the exclusion path, without requiring any particular shipping plugin.
bool audited_archive() {
  return std::string(FREEJ_INVENTORY_ARCHIVE_SHA256)==
    "c4f562d09f9fce1877981eeb52820b02ec47d306615b79af8d9055ed8bce82f3";
}

using Catalog=std::vector<std::pair<std::string,std::shared_ptr<Filter>>>;
bool all_excluded(const Catalog &registrations) {
  return !registrations.empty() && std::all_of(registrations.begin(),registrations.end(),[](const auto &row) {
    return static_cast<Freior *>(row.second.get())->audited_still_effect()==Effect::none;
  });
}

void unaudited_inventory(bool restricted, const std::shared_ptr<Filter> &eligible_control={}) {
  Context env;
  auto other=temporal; other.id="audit-clock-invert";
  require(PluggerTestAccess::bind(env,&temporal),"unaudited temporal registration");
  clock_name="Invert0r";
  require(PluggerTestAccess::bind(env,&other),"unaudited name-collision registration");
  clock_name="Sobel";
  auto first=lookup(env,temporal.id), second=lookup(env,other.id);
  // The local control feeds the same fallback verifier only synthetic
  // registrations. Neither Sobel nor delay0r is present in this inventory.
  const Catalog registrations=restricted ? Catalog{{temporal.id,first},{other.id,second}} : env.plugger.catalog();
  require(all_excluded(registrations),"unaudited inventory admitted an effect");
  pass(restricted ? "unaudited-control/restricted-inventory-excluded" : "unaudited/all-available-registrations-excluded");
  require(!all_excluded({}),"empty exclusion inventory accepted vacuously");
  pass("unaudited/empty-inventory-negative");
  if(eligible_control) {
    auto contaminated=registrations;
    contaminated.emplace_back("eligible-negative-control",eligible_control);
    require(!all_excluded(contaminated),"exclusion verifier failed to detect an eligible registration");
    pass("unaudited-control/eligible-registration-negative");
  }
  require(std::string(first->name)=="Sobel" && std::string(second->name)=="Invert0r" &&
          static_cast<Freior *>(first.get())->info.num_params==0 &&
          static_cast<Freior *>(second.get())->info.num_params==0,
          "zero-parameter display-name controls missing");
  pass("unaudited/zero-parameter-display-name-providers-excluded");
  auto effect=instance(first);
  freej_engine::FilterChain chain; chain.add(effect);
  auto input=fixture(8,8,4);
  const auto saved=input;
  auto before=clock_calls;
  std::uint32_t previous=0;
  for(int n=0;n<3;++n) {
    auto frame=chain.process({input.data(),8,8,32},0.25);
    auto value=*static_cast<std::uint32_t *>(frame.pixels);
    require((n==0 || value!=previous) && input==saved,"unaudited temporal history was suppressed");
    previous=value;
  }
  require(clock_calls==before+3,"unaudited temporal callback count");
  effect->active=false;
  chain.process({input.data(),8,8,32},0.25);
  require(clock_calls==before+3,"unaudited inactive filter dispatched");
  effect->active=true;
  pass("unaudited/temporal-3-calls-inactive-negative");
  freej_windows::MixControls controls;
  controls.add_filter(freej_windows::MixLayer::base,effect);
  require(controls.opacity(freej_windows::MixLayer::base,0),"unaudited zero opacity rejected");
  before=clock_calls;
  for(int n=0;n<3;++n) {
    auto draw=controls.draw(freej_windows::MixLayer::base,{{input.data(),8,8,32},{0,0,8,8}},n*0.25);
    require(draw.opacity==0,"unaudited opacity changed");
  }
  require(clock_calls==before+3,"unaudited zero opacity suppressed temporal calls");
  pass("unaudited/zero-opacity-3-temporal-calls");
}

void identities() {
  // Independent expected identity: turning the production allowlist off must
  // fail the positive case on this artifact, rather than weakening the test.
  const bool audited=audited_archive();
  require(freej_engine::audited_still_archive(FREEJ_INVENTORY_ARCHIVE_SHA256)==audited,
          "audited archive positive control failed");
  require(!freej_engine::audited_still_archive("") && !freej_engine::audited_still_archive("unknown"),
          "unknown archive admitted");
  std::string corrupt=FREEJ_INVENTORY_ARCHIVE_SHA256; corrupt[0]=corrupt[0]=='0'?'1':'0';
  require(!freej_engine::audited_still_archive(corrupt),"changed archive admitted");
  pass("archive/unknown-missing-changed-excluded");
  auto classify = [](std::string_view digest, const void *selected, const f0r_plugin_info_t &info) {
    return freej_engine::audit_effect(freej_engine::Frei0rBundle::native, digest, selected, info);
  };
  for (const char *id : {"invert0r", "sobel"}) {
    const auto *selected = f0r_bundle_plugin_by_id(id);
    require(selected, "audit registry entry missing");
    f0r_plugin_info_t info{};
    selected->get_plugin_info(&info);
    require(std::string_view(classify(corrupt, selected, info).status) == "unverified-archive",
            "changed archive with canonical descriptor admitted");
    const auto duplicate = *selected;
    require(std::string_view(classify(FREEJ_INVENTORY_ARCHIVE_SHA256, &duplicate, info).status) ==
            "unverified-provider", "substituted descriptor with the same ID admitted");
    const auto known = [&](const f0r_plugin_info_t &advertised) {
      return classify(FREEJ_INVENTORY_ARCHIVE_SHA256, selected, advertised);
    };
    require(known(info).filter != freej_engine::AuditedFilter::none, "known provider excluded");
    const auto rejects = [&](f0r_plugin_info_t bad) {
      require(std::string_view(known(bad).status) == "provider-contract",
              "changed controls, channel order or version admitted");
    };
    auto bad = info;
    bad.num_params = 1;
    rejects(bad);
    bad = info;
    bad.color_model = F0R_COLOR_MODEL_BGRA8888;
    rejects(bad);
    bad = info;
    ++bad.minor_version;
    rejects(bad);
    pass(std::string("identity/") + id + "/archive-duplicate-controls-layout-version");
  }
  Freior unopened;
  require(unopened.audited_still_effect()==Effect::none,"unopened provider admitted");
  std::shared_ptr<FilterInstance> retained;
  for (int reload=0;reload<3;++reload) {
    Context env;
    for (auto &row:env.plugger.catalog()) {
      const bool eligible=audited && (row.first=="sobel" || row.first=="invert0r");
      require((static_cast<Freior *>(row.second.get())->audited_still_effect()!=Effect::none)==eligible,
              "an unaudited built-in was admitted or an audited built-in was excluded");
    }
    for(const char *id:{"sobel","invert0r","delay0r"}) {
      auto p=lookup(env,id); auto *f=static_cast<Freior *>(p.get());
      const auto wanted=!audited || std::string(id)=="delay0r" ? Effect::none :
                        std::string(id)=="sobel" ? Effect::sobel : Effect::invert0r;
      require(f->audited_still_effect()==wanted,"canonical provider audit changed across reload");
      require(env.plugger.refresh(&env)==0 && f->audited_still_effect()==wanted,"refresh changed identity");
      if(std::string(id)=="sobel") retained=instance(p);
    }
    // Same callbacks and metadata, copied ID under a different registration.
    auto alias=*f0r_bundle_plugin_by_id("sobel"); alias.id="audit-sobel-copy";
    require(PluggerTestAccess::bind(env,&alias),"copied descriptor fixture registration");
    require(static_cast<Freior *>(lookup(env,alias.id).get())->audited_still_effect()==Effect::none,
            "copied canonical descriptor admitted");
    require(PluggerTestAccess::bind(env,&temporal),"temporal registration");
    auto external=lookup(env,temporal.id);
    require(std::string(external->name)=="Sobel" &&
            static_cast<Freior *>(external.get())->info.num_params==0 &&
            static_cast<Freior *>(external.get())->audited_still_effect()==Effect::none,
            "same display name or zero parameters admitted temporal provider");
    auto other=temporal; other.id="audit-clock-invert"; clock_name="Invert0r";
    require(PluggerTestAccess::bind(env,&other),"second display-name provider registration");
    clock_name="Sobel";
    auto other_provider=lookup(env,other.id);
    require(std::string(other_provider->name)=="Invert0r" &&
            static_cast<Freior *>(other_provider.get())->audited_still_effect()==Effect::none,
            "invert display-name alias admitted");
    pass("identity/reload-"+std::to_string(reload)+"/canonical-copy-temporal");
  }
  require(retained && retained->prepare_frame(8,8),"retired provider lost lifetime");
  require(static_cast<Freior *>(retained->proto)->audited_still_effect()==
          (audited ? Effect::sobel : Effect::none),"retired provider lost audited identity");
  auto input=fixture(8,8,1); Frei0rFrame frame{input.data(),8,8};
  auto *out=retained->process_frames_at(7,&frame,1);
  const auto oracle=expected(input,8,8,false);
  require(out && std::equal(oracle.begin(),oracle.end(),out),"retired provider frame changed");
  pass("identity/retained-instance-after-context-teardown");
}

void chains() {
  Context env;
  require(PluggerTestAccess::bind(env,&temporal),"temporal chain registration");
  auto clock=instance(lookup(env,temporal.id));
  auto reverse_clock=instance(lookup(env,temporal.id));
  auto sobel=instance(lookup(env,"sobel"));
  const auto in=fixture(16,16,1);
  freej_engine::FilterChain first; first.add(sobel); first.add(clock);
  freej_engine::FilterChain reversed; reversed.add(reverse_clock); reversed.add(sobel);
  const auto before=clock_calls;
  const auto a=first.process({const_cast<uint32_t *>(in.data()),16,16,64},0.0);
  const Pixels saved(static_cast<uint32_t *>(a.pixels),static_cast<uint32_t *>(a.pixels)+in.size());
  const auto b=reversed.process({const_cast<uint32_t *>(in.data()),16,16,64},0.0);
  require(clock_calls==before+2 && !std::equal(saved.begin(),saved.end(),static_cast<uint32_t *>(b.pixels)),
          "reordered temporal chain was skipped or reused");
  clock->active=false;
  const auto c=first.process({const_cast<uint32_t *>(in.data()),16,16,64},1);
  const auto oracle=expected(in,16,16,false);
  require(clock_calls==before+2 && std::equal(oracle.begin(),oracle.end(),static_cast<uint32_t *>(c.pixels)),
          "inactive filter dispatched or changed chain result");
  clock->active=true;
  first.process({const_cast<uint32_t *>(in.data()),16,16,64},1.5);
  require(clock_calls==before+3,"reactivated temporal filter skipped");
  pass("chains/reordered-inactive-reactivated");

  freej_windows::MixControls controls;
  controls.add_filter(freej_windows::MixLayer::base,clock);
  require(controls.opacity(freej_windows::MixLayer::base,0),"zero opacity rejected");
  auto target=freej_mixer::Surface(SDL_CreateSurface(16,16,freej_mixer::pixel_format()),SDL_DestroySurface);
  require(bool(target),"mixer target allocation");
  freej_mixer::Renderer mixer;
  const auto at_zero=clock_calls;
  std::uint32_t previous=0;
  for(int n=0;n<3;++n) {
    SDL_FillSurfaceRect(target.get(),nullptr,0xff123456);
    auto draw=controls.draw(freej_windows::MixLayer::base,
      {{const_cast<uint32_t *>(in.data()),16,16,64},{0,0,16,16}},n*0.25);
    const auto pixel=*static_cast<uint32_t *>(draw.frame.pixels);
    require(draw.opacity==0 && (n==0 || pixel!=previous),"zero-opacity temporal result reused");
    previous=pixel;
    require(!mixer.render(target.get(),std::span(&draw,1)),"zero opacity mixer failure");
    require(*static_cast<uint32_t *>(target->pixels)==0xff123456,"zero opacity changed canvas");
  }
  require(clock_calls==at_zero+3,"zero opacity suppressed temporal callbacks");
  controls.visible(freej_windows::MixLayer::base,false);
  controls.draw(freej_windows::MixLayer::base,
    {{const_cast<uint32_t *>(in.data()),16,16,64},{0,0,16,16}},2);
  require(clock_calls==at_zero+4,"hidden MixControls layer suppressed temporal callback");
  pass("mix-controls/zero-opacity-3-calls-hidden-1-call");
}

struct Input : Layer { void *feed() override { return nullptr; } };
void legacy() {
  Context env;
  for(const char *id:{"sobel","invert0r"}) {
    auto prototype=lookup(env,id);
    Input layer; require(layer.init(16,16,32),"legacy layer init");
    std::unique_ptr<FilterInstance> filter(prototype->apply(&layer));
    require(bool(filter),"legacy filter apply");
    auto in=fixture(16,16,4); const auto saved=in;
    const auto oracle=expected(in,16,16,std::string(id)=="invert0r");
    for(int t:{0,37,240}) {
      layer.fps.set(t);
      const auto *out=static_cast<uint32_t *>(layer.do_filters(in.data()));
      require(std::equal(oracle.begin(),oracle.end(),out) && in==saved,
              "legacy filter differs from canonical oracle or mutates input");
    }
    filter->active=false;
    require(layer.do_filters(in.data())==in.data(),"legacy inactive filter was dispatched");
    pass(std::string("legacy/")+id+"/3-times-inactive");
  }
}
}

int main() {
  try {
    require(freej_engine::audited_still_archive(FREEJ_INVENTORY_ARCHIVE_SHA256)==audited_archive(),
            "archive audit differs from independent identity");
    if(audited_archive()) {
      pixels(); identities(); chains(); legacy();
      Context env;
      unaudited_inventory(true,lookup(env,"sobel"));
    } else {
      // Minimal and third-party bundles need neither the audited effects nor
      // their pixel semantics. Every registration must remain ineligible.
      unaudited_inventory(false);
    }
    std::printf("executed=%u failed=0 skipped=0\n",cases); return 0;
  }
  catch(const std::exception &error) { std::fprintf(stderr,"FAIL %s\n",error.what()); return 1; }
}
