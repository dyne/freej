// Direct tests of the Windows drawing converter, including Cairo row padding.
#include "windows/artwork.h"
#include "engine/frame_diagnostics.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <new>
#include <stdexcept>

namespace {
std::size_t fail_bytes = 0;
std::size_t last_allocation = 0;
bool record_allocation = false;
void require(bool ok, const char *message) { if (!ok) throw std::runtime_error(message); }
using namespace freej_windows;
using namespace freej_engine::observation;
struct Capture {
  std::uint64_t clock = 0;
  Ledger ledger{256, 8, {[](void *p) noexcept { return ++*static_cast<std::uint64_t *>(p); }, &clock}};
  Capture() { active = &ledger; }
  ~Capture() { active = nullptr; }
  std::array<std::uint64_t,3> counts() {
    std::array<std::uint64_t,3> result{};
    for (const auto &span : ledger.spans()) if (span.stage == Stage::conversion) {
      ++result[0]; result[1] += span.counts[unsigned(Counter::bytes)].value;
      result[2] += span.counts[unsigned(Counter::allocations)].value;
    }
    return result;
  }
};
// Independent rational rounding witness; do not call the production converter.
std::uint32_t expected(std::uint32_t p) {
  const unsigned a = p >> 24;
  if (!a) return 0;
  std::uint32_t out = a << 24;
  for (unsigned shift : {0u,8u,16u})
    out |= std::uint32_t(std::lround(double((p >> shift) & 255) * 255 / a)) << shift;
  return out;
}
struct Padded {
  int width, height, stride;
  std::vector<unsigned char> data;
  std::vector<std::uint32_t> oracle;
  Padded(int w, int h) : width(w), height(h), stride(w*4+28), data(std::size_t(stride)*h,0xa5) {
    constexpr unsigned alphas[]{0,1,127,254,255};
    for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
      const unsigned a=alphas[y%5], seed=x+y*37;
      const unsigned r=a ? seed%(a+1) : 73, g=a ? (seed*53)%(a+1) : 119, b=a ? (seed*197)%(a+1) : 251;
      const std::uint32_t p=(a<<24)|(r<<16)|(g<<8)|b;
      std::memcpy(data.data()+std::size_t(y)*stride+x*4,&p,4);
      oracle.push_back(expected(p));
    }
  }
  CairoSurface surface() {
    CairoSurface s(cairo_image_surface_create_for_data(data.data(),CAIRO_FORMAT_ARGB32,width,height,stride),cairo_surface_destroy);
    require(cairo_surface_status(s.get())==CAIRO_STATUS_SUCCESS,"padded surface setup");
    return s;
  }
  void check(freej_mixer::Frame frame) const {
    require(frame.width==width && frame.height==height && frame.pitch==width*4,"tight output layout");
    require(std::equal(oracle.begin(),oracle.end(),static_cast<const std::uint32_t *>(frame.pixels)),"straight pixels differ");
  }
};
void alpha(bool padded) {
  Padded source(padded?13:257,padded?11:5);
  const auto original=source.data;
  Drawing drawing(1,1);
  drawing.publish(source.surface());
  Capture capture;
  source.check(drawing.frame());
  source.check(drawing.frame());
  require(source.data==original,"converter modified source or padding");
  require(capture.counts()==std::array<std::uint64_t,3>{1,std::uint64_t(source.width*source.height*4),1},"conversion reuse counts");
  if(padded) {
    std::uint32_t wrong;
    std::memcpy(&wrong,source.data.data()+source.width*4,4);
    require(expected(wrong)!=source.oracle[source.width],"padding negative control not discriminating");
  }
  std::cout << "PASS pixels=" << source.oracle.size() << " stride=" << source.stride << " conversions=1 allocations=1\n";
}
void dirty() {
  Drawing drawing(13,11);
  Capture capture;
  const auto frame=drawing.frame();
  drawing.frame();
  drawing.publish(CairoSurface(nullptr,cairo_surface_destroy));
  require(drawing.frame().pixels==frame.pixels,"empty publish changed storage");
  require(capture.counts()==std::array<std::uint64_t,3>{1,572,1},"unchanged frame converted");
  drawing.changed(); // Immediate style setters historically mark the drawing dirty.
  require(drawing.paint().apply({VectorOp::color,{double(0xff0000ffu)},1}),"immediate style");
  drawing.frame();
  require(capture.counts()==std::array<std::uint64_t,3>{2,1144,1},"dirty frame not converted exactly once");
  auto scratch=drawing.prepare(true);
  VectorPainter painter(scratch.get());
  require(painter.apply({VectorOp::clear,{double(0x7137e57fu)},1}),"clear scratch");
  drawing.publish(std::move(scratch));
  drawing.frame(); drawing.frame();
  require(capture.counts()==std::array<std::uint64_t,3>{3,1716,1},"publish conversion/capacity reuse");
  std::cout << "PASS conversions=3 bytes=1716 straight_allocations=1\n";
}
void allocation() {
  Drawing drawing(13,11);
  auto *original=drawing.surface();
  fail_bytes=572;
  bool caught=false;
  try { drawing.frame(); } catch(const std::bad_alloc &) { caught=true; }
  fail_bytes=0;
  require(caught && drawing.surface()==original,"conversion allocation failure changed drawing");
  const auto frame=drawing.frame();
  const auto *pixels=static_cast<const std::uint32_t *>(frame.pixels);
  require(std::all_of(pixels,pixels+143,[](auto p){return p==0;}),"failed conversion did not recover");
  std::cout << "PASS one injected straight-buffer allocation failure and retry\n";
}
void reload() {
  Padded first(13,11),large(29,17),small(7,5),medium(19,29);
  Drawing drawing(1,1);
  Capture capture;
  drawing.publish(first.surface());first.check(drawing.frame());
  const auto *p=static_cast<const std::uint32_t *>(drawing.frame().pixels);
  const std::vector<std::uint32_t> snapshot(p,p+143);
  drawing.publish(large.surface());large.check(drawing.frame());
  require(snapshot==first.oracle,"owned snapshot changed on replacement");
  require(capture.counts()==std::array<std::uint64_t,3>{2,2544,2},"initial growth accounting");
  drawing.publish(medium.surface());
  record_allocation=true;const auto frame=drawing.frame();record_allocation=false;
  medium.check(frame);
  require(last_allocation>=medium.oracle.size()*4 && last_allocation<=large.oracle.size()*8,"straight capacity growth bound");
  drawing.publish(small.surface());small.check(drawing.frame());
  require(capture.counts()==std::array<std::uint64_t,3>{4,4888,3},"second growth accounting");
#ifdef WITH_LUNASVG
  SvgArtwork svg(7,5);
  require(svg.load_svg("<svg xmlns='http://www.w3.org/2000/svg' width='7' height='5'><rect width='7' height='5' fill='#ff0000'/></svg>"),"SVG first load");
  require(static_cast<const std::uint32_t *>(svg.frame().pixels)[0]==0xffff0000u,"SVG red");
  require(svg.load_svg("<svg xmlns='http://www.w3.org/2000/svg' width='7' height='5'><rect width='7' height='5' fill='#0000ff'/></svg>"),"SVG reload");
  require(static_cast<const std::uint32_t *>(svg.frame().pixels)[0]==0xff0000ffu,"SVG stale reload");
  svg.close();require(!svg.frame().pixels,"SVG close retained pixels");
  constexpr auto svg_coverage="reload/close";
#else
  constexpr auto svg_coverage="disabled";
#endif
  std::cout << "PASS replacements=4 straight_allocations=3 second_growth_bytes=" << last_allocation
            << " logical_bytes=2204 owned_snapshot=unchanged SVG=" << svg_coverage << '\n';
}
}
extern "C" void *__real__Znwm(std::size_t);
extern "C" void *__wrap__Znwm(std::size_t bytes) {
  if (fail_bytes && bytes==fail_bytes) { fail_bytes=0; throw std::bad_alloc(); }
  if (record_allocation)last_allocation=bytes;
  return __real__Znwm(bytes);
}
int main(int argc,char **argv) {
  try {
    require(argc==2,"expected named conversion case");
    const std::string name=argv[1];
    if(name=="alpha")alpha(false);else if(name=="padded")alpha(true);else if(name=="dirty")dirty();
    else if(name=="allocation")allocation();else if(name=="reload")reload();else require(false,"unknown case");
    return 0;
  } catch(const std::exception &e) { std::cerr << "FAIL " << e.what() << '\n';return 1; }
}
