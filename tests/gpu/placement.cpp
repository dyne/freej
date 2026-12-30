#include "gpu/device_owner.h"
#include "gpu/resources.h"
#include "gpu/placement.h"
#include "replay_fixture.h"
#include <blitter.h>
#include <sdl_screen.h>
#include <fastmemcpy.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <cmath>
#include <limits>

#ifdef WITH_LUNASVG
#include "engine/frame_diagnostics.h"
#include "engine/plane_access.h"
#include "lunasvg_layer.h"
#include <context.h>
#endif

using namespace freej_gpu;
using freej_gpu_test::require;
using freej_gpu_test::Tile;
using freej_edit::Json;
namespace {
constexpr int width=31,height=23;
struct PlacementTile : Tile { using Tile::Tile; using Layer::publish_frame; };
struct Case {
  const char *name; int w,h,x,y; double zx=1,zy=1,angle=0;
  bool zoom=false,rotate=false,aa=false,box=false;
  SDL_Rect destination{};LayoutFit fit=LayoutFit::contain;
  const char *fallback=nullptr;
};
void save(const std::filesystem::path &path,const std::vector<unsigned char> &bytes) {
  std::ofstream out(path,std::ios::binary);out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());require(bool(out),"capture write");
}
#ifdef WITH_LUNASVG
void check_svg(DeviceOwner &owner, const std::filesystem::path &output) {
  using namespace freej_engine;
  constexpr std::string_view xml =
      R"(<svg width="16" height="8"><g id="ink" fill="#204060"><rect width="16" height="8"/></g></svg>)";
  Context context;
  auto *screen = new SdlScreen(true);
  require(screen->init(width, height, 32) && context.add_screen(screen), "SVG replay viewport");
  context.show_frame_output = [](ViewPort &) {};
  LunaSvgLayer layer;
  require(layer.init(16, 8, 32) && layer.load_svg(xml) && screen->add_layer(&layer) && layer.set_blit("SDL"),
          "Attach retained SVG to the production show clock");
  observation::Ledger ledger(4096, 4096);
  observation::active = &ledger;
  struct ResetObservation { ~ResetObservation() { observation::active = nullptr; } } reset;

  auto epoch = owner.generation();
  std::unique_ptr<PlacementRenderer> renderer;
  auto draw = [&](unsigned target, bool sample, std::uint32_t expected) {
    auto sources = freeze_layers(*screen, epoch, true);
    require(sources.size() == 1, "Freeze one immutable SVG");
    const unsigned w = target == 1 ? width : width + 7, h = target == 1 ? height : height + 5;
    sources.push_back(sources.front());
    sources[1].geometry.x += 16;
    require(owner.operate(epoch, [&](auto *device) {
      if (!renderer) renderer = std::make_unique<PlacementRenderer>(device);
      auto &pool = owner.resources(epoch);
      const auto a = plan_placement(sources[0], w, h), b = plan_placement(sources[1], w, h);
      require(a.supported() && b.supported(), "Both placements reach the native textured draw");
      const auto admission = pool.begin(target, w, h, sample, sources);
      require(bool(admission.token), admission.reason);
      require(pool.submit(admission.token, [&](auto *command, auto *texture, const auto &textures) {
        require(textures[0] == textures[1], "Shared placements must bind one actual GPU texture");
        renderer->encode(command, texture, w, h, {a, b}, textures);
      }) && pool.drain(), "Submit and complete the GPU draw");
      if (sample) {
        std::vector<unsigned char> pixels;
        require(pool.read(admission.token, pixels) && pixels.size() == w * h * 4, "Read validation frame");
        const auto channel = [&](unsigned shift) { return static_cast<unsigned char>(expected >> shift); };
        for (const unsigned x : {0u, 16u}) {
          const std::vector<unsigned char> want{channel(16), channel(8), channel(0), channel(24)};
          require(std::equal(want.begin(), want.end(), pixels.begin() + x * 4), "Exact sampled SVG bytes");
        }
        save(output / ("svg-" + std::to_string(epoch) + "-" + std::to_string(context.show_frame) +
                       "-" + std::to_string(target) + ".rgba"), pixels);
      }
      require(pool.release(admission.token), "Release SVG target");
    }), "Operate native Vulkan SVG draw");
  };
  auto uploaded = [&] {
    std::uint64_t result = 0;
    require(owner.operate(epoch, [&](auto *) { result = owner.resources(epoch).uploads().upload_record.calls; }),
            "Read actual upload commands");
    return result;
  };
  auto tick = [&] {
    observation::Phase phase(observation::Stage::native_callback);
    context.cafudda(0);
  };

  tick();
  auto original = FrameAccess::layer(layer);
  require(original && original->pixels[0] == 0xff204060u, "Published straight ARGB word");
  draw(1, true, original->pixels[0]);
  draw(2, true, original->pixels[0]);
  for (unsigned i = 0; i < 300; ++i) {
    tick();
    require(FrameAccess::layer(layer) == original, "Every hold reuses the originally published generation");
    draw(i % 2 + 1, false, 0);
  }
  require(uploaded() == 1, "Both outputs use one upload across 300 holds");
  const auto ink = layer.by_id("ink");
  layer.with_svg_document([&](auto &svg) { require(svg.setFill(ink, "#a02040"), "Ancestor recolor"); });
  tick();
  auto recolored = FrameAccess::layer(layer);
  require(recolored != original && original->pixels[0] == 0xff204060u, "Held snapshot survived recolor");
  draw(1, true, 0xffa02040u);
  draw(2, true, 0xffa02040u);
  require(uploaded() == 2, "One edit uploads once for both outputs");
  original.reset();
  recolored.reset();
  layer.close();
  for (int i = 0; i < 2; ++i) {
    auto replacement = std::make_unique<LunaSvgLayer>();
    replacement->set_name("svg-successive-owner");
    require(replacement->init(16, 8, 32) && replacement->load_svg(xml), "Replacement SVG instance");
    require(!replacement->set_matrix(ink, {}), "Stale handle cannot affect replacement");
    screen->rem_layer(&layer);
    require(screen->add_layer(replacement.get()) && replacement->set_blit("SDL"), "Attach replacement");
    tick();
    draw(1, false, 0);
    screen->rem_layer(replacement.get());
  }
  require(uploaded() == 4, "Destroyed and replaced assets require fresh transfers even for identical bytes");
  require(owner.operate(epoch, [&](auto *) {
    auto &pool = owner.resources(epoch);
    pool.detach(1);
    pool.detach(2);
    require(pool.drain() && pool.stats().bytes == 0, "Released SVG entries and output targets retire after fences");
  }), "Retire SVG texture cache");
  require(layer.load_svg(xml) && screen->add_layer(&layer) && layer.set_blit("SDL"), "Reopen SVG");
  tick();
  const auto reopened = FrameAccess::layer(layer);
  draw(1, true, 0xff204060u);
  require(uploaded() == 5, "Reopened SVG requires a fresh actual transfer");
  renderer.reset();
  owner.lose();
  require(!owner.operate(epoch, [](auto *) {}), "Device loss revokes the old epoch");
  require(owner.start(Mode::vulkan).generation != epoch && owner.state() == DeviceState::ready,
          "Start a fresh device epoch");
  epoch = owner.generation();
  tick();
  require(FrameAccess::layer(layer) == reopened, "Retry keeps the existing immutable CPU generation");
  draw(1, true, 0xff204060u);
  require(uploaded() == 1, "Fresh device epoch requires an actual transfer");
  renderer.reset();
  screen->rem_layer(&layer);

  ledger.finish();
  std::uint64_t rasters = 0, unpacks = 0;
  for (const auto &span : ledger.spans()) {
    const auto calls = span.counts[unsigned(observation::Counter::calls)].value;
    if (span.stage == observation::Stage::raster) rasters += calls;
    if (span.stage == observation::Stage::conversion) unpacks += calls;
  }
  require(rasters == 5 && unpacks == 5, "Native raster and unpack counters across holds, recolor and replacements");
  std::cout << "PASS gpu-svg-reuse: 300 holds, 2 output extents, 5 rasters, 5 unpacks, 6 uploads, zero retired payload bytes\n";
}

void check_svg_motion(DeviceOwner &owner, const std::filesystem::path &output) {
  Context context;
  auto *screen = new SdlScreen(true);
  require(screen->init(width, height, 32) && context.add_screen(screen), "SVG motion viewport");
  context.show_frame_output = [](ViewPort &) {};
  LunaSvgLayer layer;
  require(layer.init(8, 8, 32) && layer.load_svg(R"(<svg width="8" height="8">
      <rect width="4" height="8" fill="#204060"/><rect x="4" width="4" height="6" fill="#e06020"/>
      </svg>)") && screen->add_layer(&layer), "Attach asymmetric SVG raster for motion");
  const auto epoch = owner.generation();
  std::unique_ptr<PlacementRenderer> renderer;
  freej_engine::FrameLease original;
  constexpr std::uint32_t background = 0x60308010u;
  constexpr std::array<float, 4> clear{48 / 255.f, 128 / 255.f, 16 / 255.f, 96 / 255.f};
  // Forward-map each source texel and solve nearest center by distance.
  // Enumeration chooses the higher coordinate on a tie.
  const auto closest = [](int at, int n, int size) {
    int best = 0, distance = INT32_MAX;
    for (int i = 0; i < n; ++i) {
      const auto d = std::abs((2 * i + 1) * size - (2 * at + 1) * n);
      if (d <= distance) { best = i; distance = d; }
    }
    return best;
  };
  for (int tick = 0; tick < 40; ++tick) {
    freej_svg::Placement p{tick % 17 - 5, tick % 7 - 3, 5 + tick % 6, 6 + tick % 5,
                          tick % 3 == 0 ? 128 : 255, tick % 4, bool(tick & 4), bool(tick & 8),
                          {2, 1, 21, 17}};
    if (tick == 39) p.width = 0;
    freej_engine::FrameAccess::set_svg_placement(layer, p);
    context.cafudda(0);
    auto current = freej_engine::FrameAccess::layer(layer);
    if (!original) original = current;
    require(current && current == original, "Post-raster motion preserves the SVG generation");
    const auto sources = freeze_layers(*screen, epoch, true);
    require(sources.size() == 1, "Capture motion as a separate immutable placement");
    auto plan = plan_placement(sources.front(), width, height);
    require(plan.supported(), plan.reason);

    std::array<std::uint32_t, 64> oriented{};
    for (int y = 0; y < 8; ++y) for (int x = 0; x < 8; ++x) {
      int u = p.flipX ? 7 - x : x, v = p.flipY ? 7 - y : y;
      for (int turns = 0; turns < p.turns; ++turns) {
        const int next = 7 - v;
        v = u;
        u = next;
      }
      oriented[v * 8 + u] = x < 4 ? 0xff204060u : y < 6 ? 0xffe06020u : 0;
    }
    std::vector<unsigned char> expected(width * height * 4), cpu(expected.size()), gpu;
    auto *surface = screen->sdl_screen;
    require(SDL_FillSurfaceRect(surface, nullptr, background), "Independent CPU canvas initialization");
    screen->blit(&layer);
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
      std::uint32_t pixel = background;
      if (x >= 2 && x < 21 && y >= 1 && y < 17 && x >= p.x && x < p.x + p.width &&
          y >= p.y && y < p.y + p.height) {
        const auto src = oriented[closest(y - p.y, 8, p.height) * 8 + closest(x - p.x, 8, p.width)];
        const auto a = src ? p.opacity : 0;
        const auto b = 96 * (255 - a), den = 255 * a + b;
        pixel = ((den + 127) / 255) << 24;
        for (const int shift : {0, 8, 16}) {
          const auto channel = ((src >> shift & 255) * a * 255 + (background >> shift & 255) * b + den / 2) / den;
          pixel |= channel << shift;
        }
      }
      freej_pixels::pack_rgba(expected.data() + (y * width + x) * 4, pixel);
      const auto *pixels = static_cast<const std::uint32_t *>(surface->pixels);
      freej_pixels::pack_rgba(cpu.data() + (y * width + x) * 4, pixels[y * (surface->pitch / 4) + x]);
    }
    require(cpu == expected, "Native CPU placement against independent forward-motion oracle");
    require(owner.operate(epoch, [&](auto *device) {
      if (!renderer) renderer = std::make_unique<PlacementRenderer>(device);
      auto &pool = owner.resources(epoch);
      const auto result = pool.begin(1, width, height, true, sources, true);
      require(bool(result.token), result.reason);
      require(pool.submit_composite(result.token, [&](auto *command, auto *target, auto *scratch, const auto &textures) {
        renderer->composite(command, target, scratch, width, height, {plan}, textures, clear);
      }) && pool.drain() && pool.read(result.token, gpu) && pool.release(result.token), "Native SVG motion draw");
      require(pool.uploads().upload_record.calls == 1, "No extra actual uploads during SVG motion");
    }), "Operate SVG motion pass");
    const auto label = std::to_string(tick);
    save(output / (label + ".reference.rgba"), expected);
    save(output / (label + ".cpu.rgba"), cpu);
    save(output / (label + ".gpu.rgba"), gpu);
    require(gpu == expected, "Native GPU placement against independent forward-motion oracle");
  }
  screen->rem_layer(&layer);
  require(!freej_engine::FrameAccess::svg_placement(layer) && screen->add_layer(&layer),
          "Detaching retires placement before the SVG layer is attached again");
  context.cafudda(0);
  const auto reattached = freeze_layers(*screen, epoch, true);
  require(reattached.size() == 1 && !reattached.front().raster_placement,
          "A fresh attachment uses ordinary placement");
  screen->rem_layer(&layer);
  std::cout << "PASS gpu-svg-motion: 40 exact CPU/Vulkan pairs including singular, 4 rotations, clips, flips and edge ties; one upload\n";
}
#endif
}
int main(int argc,char **argv) {
  if(argc!=3)return 2;
  try {
    const std::filesystem::path output(argv[1]);std::filesystem::create_directories(output);
    const bool perturb=std::string(argv[2])=="shift";
    find_best_memcpy();
    DeviceOwner owner;const auto observation=owner.start(Mode::vulkan);
    if(owner.state()!=DeviceState::ready) return observation.state==ProbeState::no_device || observation.state==ProbeState::missing_loader?77:1;
    const auto epoch=observation.generation;
#ifdef WITH_LUNASVG
    if (std::string_view(argv[2]) == "svg-reuse") {
      check_svg(owner, output);
      owner.retire();
      return 0;
    }
    if (std::string_view(argv[2]) == "svg-motion") {
      check_svg_motion(owner, output);
      owner.retire();
      return 0;
    }
#endif
    Json deviceInfo;
    require(owner.operate(epoch,[&](auto *device) {
      const auto props=SDL_GetGPUDeviceProperties(device);
      deviceInfo=Json::Object{{"driver",SDL_GetGPUDeviceDriver(device)},
        {"device",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_NAME_STRING,"unknown")},
        {"driverName",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING,"unknown")},
        {"driverVersion",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING,"unknown")}};
    }),"device identity");
    const Case cases[]={
      {"odd-corners",7,5,3,4}, {"recovered-hidden",7,5,3,4}, {"one-pixel",1,1,30,22},
      {"border-row",9,1,-1,22}, {"border-column",1,9,30,-1},
      {"negative",7,5,-3,-2}, {"right-bottom",7,5,29,21}, {"offscreen",7,5,-20,2},
      {"zoom-integer",7,5,4,4,2,2,0,true},
      {"zoom-fractional",7,5,4,4,1.6,0.8,0,true},
      {"zoom-down",7,5,4,4,0.6,0.6,0,true},
      {"zoom-flip",7,5,4,4,-1.6,1.4,0,true},
      {"rotate90",7,5,4,4,1,1,90,false,true},
      {"rotate37",7,5,4,4,1,1,37,false,true},
      {"rotate37-clipped",7,5,-2,-1,1.6,0.5,37,true,true},
      {"rotate-negative",7,5,3,4,-1,1,-37,false,true},
      {"angle-zero",7,5,3,4,1.6,0.5,0,false,true},
      {"contain-exact",7,5,0,0,1,1,0,false,false,false,true,{2,3,7,9},LayoutFit::contain},
      {"transform-layout",7,5,0,0,2,2,0,true,false,false,true,{-2,3,14,10},LayoutFit::stretch},
      {"contain-resized",7,5,0,0,1,1,0,false,false,false,true,{2,3,14,18},LayoutFit::contain,"filtered-layout"},
      {"cover-resized",7,5,0,0,1,1,0,false,false,false,true,{2,3,10,10},LayoutFit::cover,"filtered-layout"},
      {"antialias-zoom",7,5,3,4,1.6,1.4,0,true,false,true,false,{},LayoutFit::contain,"filtered-transform"},
      {"antialias-rotation",7,5,3,4,1,1,37,false,true,true,false,{},LayoutFit::contain,"filtered-transform"},
      {"zero-layout",7,5,0,0,1,1,0,false,false,false,true,{0,0,0,4},LayoutFit::contain}
    };
    Json::Array results;unsigned frames=0,texturedDraws=0,fallbacks=0;
    for (const auto &test:cases) {
      SdlScreen screen(true);require(screen.init(width,height,32),"CPU viewport");
      PlacementTile tile(1,test.w,test.h,false);require(screen.add_layer(&tile),"attach CPU layer");
      tile.publish(0);
      // Labeled borders and distinct corners, with hidden RGB and alpha edges.
      for (int y=0;y<test.h;++y) for(int x=0;x<test.w;++x)
        tile.input[y*(tile.input_stride/4)+x]=((x+y)%2?0x00000000u:0x7f000000u)|
          ((x==0?239:x==test.w-1?71:31)<<16)|((y==0?211:y==test.h-1?61:17)<<8)|(x*23+y*7);
      // Publish through the real immutable frame path again, without pattern regeneration.
      tile.geo.bytewidth=tile.input_stride;tile.publish_frame(tile.input.data());
      tile.geo.bytewidth=freej_engine::FrameAccess::layer(tile)->layout.stride_bytes;
      tile.geo.x=test.x;tile.geo.y=test.y;tile.zoom_x=test.zx;tile.zoom_y=test.zy;
      tile.zooming=test.zoom;tile.rotating=test.rotate;tile.rotate=test.angle;tile.antialias=test.aa;tile.need_crop=true;
      require(tile.set_blit("SDL"),"copy operation");
      if(test.box)tile.blitter->set_placement(test.destination,test.fit,255);
      if(std::string(test.name)=="recovered-hidden") {
        tile.geo.x=-20;screen.blit(&tile);require(tile.hidden,"offscreen CPU crop precondition");
        tile.geo.x=test.x;tile.need_crop=true;
      }
      auto frozen=freeze_layers(screen,epoch);require(frozen.size()==1,"freeze before CPU mutation");
      if(std::string(test.name)=="recovered-hidden")require(frozen[0].hidden,"stale hidden snapshot precondition");
      auto plan=plan_placement(frozen[0],width,height);
      screen.clear();screen.blit(&tile);
      std::vector<unsigned char> cpu;
      const auto *pixels=static_cast<const std::uint32_t*>(screen.get_surface());
      for(int y=0;y<height;++y)for(int x=0;x<width;++x) {
        const auto word=pixels[y*(screen.sdl_screen->pitch/4)+x];
        cpu.insert(cpu.end(),{static_cast<unsigned char>(word>>16),static_cast<unsigned char>(word>>8),
          static_cast<unsigned char>(word),static_cast<unsigned char>(word>>24)});
      }
      save(output/(std::string(test.name)+".cpu"),cpu);
      if (test.fallback) {
        require(!plan.supported() && std::string(plan.reason)==test.fallback,"unsupported sampling admitted");++fallbacks;
        results.emplace_back(Json::Object{{"name",test.name},{"cpuReason",plan.reason}});
      } else {
        require(plan.supported(),plan.reason);
        if(perturb)plan.sampling[0]+=1;
        std::vector<unsigned char> gpu;
        require(owner.operate(epoch,[&](auto *device) {
          PlacementRenderer renderer(device);auto &pool=owner.resources(epoch);
          const auto admission=pool.begin(1,width,height,true,frozen);require(bool(admission.token),admission.reason);
          require(pool.submit(admission.token,[&](auto *command,auto *target,const auto &textures) {
            renderer.encode(command,target,width,height,{plan},textures);
          }),"textured draw submission");
          require(pool.drain() && pool.read(admission.token,gpu),"draw fence and validation readback");
          require(pool.release(admission.token),"draw consumer release");
        }),"native draw operation");
        save(output/(std::string(test.name)+".rgba"),gpu);
        unsigned mismatches=0,maxdiff=0,first=0;
        require(gpu.size()==cpu.size(),"capture size");
        for(unsigned i=0;i<gpu.size();++i) if(gpu[i]!=cpu[i]) {
          if(!mismatches)first=i;++mismatches;maxdiff=std::max(maxdiff,unsigned(std::abs(int(gpu[i])-cpu[i])));
        }
        results.emplace_back(Json::Object{{"name",test.name},{"mismatches",int(mismatches)},
          {"maxDifference",int(maxdiff)},{"firstX",int(first/4%width)},{"firstY",int(first/4/width)},
          {"firstChannel",int(first%4)},{"empty",plan.empty()}});
        if(mismatches && !perturb)std::cerr<<test.name<<" mismatch="<<mismatches<<" first="<<first<<"\n";
        ++frames;if(!plan.empty())++texturedDraws;
      }
      screen.rem_layer(&tile);
    }
    // Admission controls never call the driver, allocate pixels or mutate CPU state.
    FrozenDraw invalid;invalid.geometry.init(7,5,32);invalid.blit_name="SDL";invalid.blit_type=Blit::SDL;
    invalid.zooming=true;invalid.zoom_x=invalid.zoom_y=1;
    Json::Array admissionResults;
    unsigned controls=0;
    const auto check=[&](const char *name,const Placement &plan,const char *reason,bool empty=false) {
      if(std::string(plan.reason)!=reason)throw std::runtime_error(std::string(name)+": expected "+reason+", got "+plan.reason);
      require(plan.supported()==(std::string(reason)=="none") && plan.empty()==empty,"admission result");
      admissionResults.emplace_back(Json::Object{{"name",name},{"reason",plan.reason},{"supported",plan.supported()},{"empty",plan.empty()}});
      ++controls;
    };
    check("valid-transform",plan_placement(invalid,width,height),"none");
    for(double value:{std::numeric_limits<double>::quiet_NaN(),std::numeric_limits<double>::infinity(),0.,1.e300,1.e-300}) {
      invalid.zoom_x=value;
      const auto expected=std::isfinite(value)?"transform-range":"nonfinite-transform";
      check("invalid-zoom",plan_placement(invalid,width,height),expected,true);
    }
    invalid.zoom_x=invalid.zoom_y=1;invalid.zooming=false;invalid.rotating=true;invalid.angle=std::numeric_limits<double>::quiet_NaN();
    check("invalid-angle",plan_placement(invalid,width,height),"nonfinite-transform",true);
    invalid.rotating=false;invalid.geometry.init(0,5,32);
    check("zero-source",plan_placement(invalid,width,height),"none",true);
    invalid.geometry.init(7,5,32);
    check("zero-output",plan_placement(invalid,0,height),"output-extent",true);
    std::ofstream out(output/"results.json");out<<Json(Json::Object{{"cases",results},{"frames",int(frames)},
      {"texturedDraws",int(texturedDraws)},
      {"fallbacks",int(fallbacks)},{"controls",int(controls)},{"admission",admissionResults},{"device",deviceInfo}}).dump()<<'\n';
    // The device identity is recorded by the runtime wrapper; no physical GPU claim.
    require(bool(out),"results write");owner.retire();
    std::cout<<"gpu-placement: "<<frames<<" frames, "<<texturedDraws<<" textured draws, "<<fallbacks<<" CPU selections, "<<controls<<" admission controls\n";
    return 0;
  } catch(const std::exception &error) {std::cerr<<error.what()<<" ("<<SDL_GetError()<<")\n";return 1;}
}
