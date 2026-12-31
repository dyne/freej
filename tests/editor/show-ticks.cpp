// SPDX-License-Identifier: GPL-3.0-or-later
#include "editor/show.h"
#ifndef FREEJ_WINDOWS_SHOW_HOST
#include "editor/sequence_preview.h"
#include "editor/sequence_show_pixels.h"
#else
#include <js/Initialization.h>
#endif
#include <iostream>
#include <string_view>
#include <thread>

namespace {
void require(bool condition,const char *detail) {
  if (!condition) throw std::runtime_error(detail);
}

std::uint32_t color(const freej_engine::FrameLease &picture) {
  require(picture && picture->layout.width==16 && picture->layout.height==16 &&
          picture->layout.stride_bytes==64,"invalid show snapshot layout");
  return picture->pixels.at(0)&0xffffffu;
}

void timelines(const char *file,const char *reload,const char *early_exit) {
  using freej_edit::TimelineShow;
  constexpr freej_show::Ratio cadence{25,1},end{4,25};
  auto first=std::make_unique<TimelineShow>(file,16,16,cadence,end);
  TimelineShow other(file,16,16,cadence,end);
  auto held=first->frame(2,{});
  require(color(held)==0x302010,"forward seek omitted script ticks");
  auto independent=other.frame(0,{});
  require(color(independent)==0x102010,"overlap shared the other clip's realm or cursor");
  const auto earlier=first->frame(1,{});
  require(color(earlier)==0x202010 && earlier==first->frame(1,{}),"backward seek or cached tick failed");
  require(color(other.frame(1,{}))==0x202010,"restarting one clip affected the other");
  first.reset();
  std::filesystem::rename(reload,file);
  first=std::make_unique<TimelineShow>(file,16,16,cadence,end);
  require(color(first->frame(0,{}))==0x408020,"reloaded clip inherited stale state");
  require(color(held)==0x302010 && color(independent)==0x102010,"held leases changed after reset/reload");
  TimelineShow stopped(early_exit,16,16,cadence,end);
  require(color(stopped.frame(0,{}))==0x102010,"early-stop fixture did not publish its first frame");
  bool ended=false;
  try { stopped.frame(1,{}); }
  catch (const freej_edit::Error &error) { ended=error.code=="script_error"; }
  require(ended,"quit published an extra frame");
}

void blocked(const char *file) {
  freej_edit::TimelineShow show(file,16,16,{25,1},{4,25});
  std::stop_source stop;
  std::jthread request([&] {
    std::string line;
    std::getline(std::cin,line);
    stop.request_stop();
  });
  bool cancelled=false;
  try { show.frame(0,{},stop.get_token()); }
  catch (const freej_engine::CompositionFailure &error) {
    cancelled=error.code==freej_engine::CompositionError::cancelled;
  }
  require(cancelled,"blocked script did not settle with cancellation");
}

#ifndef FREEJ_WINDOWS_SHOW_HOST
void copies(const char *nearest,const char *lanczos) {
  auto sample=[](const char *file) {
    auto project=freej_edit::load_project(file);
    project.allow_scripts=true;
    project.select_layout(std::nullopt);
    auto source=std::dynamic_pointer_cast<freej_edit::SequencePreviewSource>(
        freej_edit::sequence_source(project,project.layout(),false,false));
    require(bool(source),"missing real sequence source");
    const auto first=project.request(0),second=project.request(1);
    auto a=source->prepare(first,source->resolve(first));
    auto b=source->prepare(second,source->resolve(second));
    require(color(a)==0x102010 && color(b)==0x202010,"sequence show pixels changed");
    return source->preview_stats();
  };
  const auto matching=sample(nearest),converted=sample(lanczos);
  require(matching.show_leases==2 && !matching.show_rgb24_copies && !matching.show_rgb24_bytes,
      "matching show viewport used RGB24 repacking");
  require(!converted.show_leases && converted.show_rgb24_copies==2 &&
      converted.show_rgb24_bytes==2*16*16*3,"Lanczos input bypassed RGB24 conversion");

  freej_engine::Frame padded;
  padded.layout={2,2,12,freej_engine::FrameFormat::bgra32};
  padded.pixels={0x10112233,0x20445566,0xffdddddd,0x30778899,0x40aabbcc,0xffdddddd};
  freej_edit::VideoPicture rgb;
  require(!freej_edit::packed_show_pixels(padded),"padded input admitted as a packed lease");
  freej_edit::show_rgb24(padded,rgb,{});
  require(rgb.rgb==std::vector<std::uint8_t>{0x11,0x22,0x33,0x44,0x55,0x66,
      0x77,0x88,0x99,0xaa,0xbb,0xcc},"RGB24 conversion read padding or associated alpha");
  padded.layout={1,1,4,freej_engine::FrameFormat::rgba32};
  padded.pixels.resize(1);
  auto *bytes=reinterpret_cast<std::uint8_t *>(padded.pixels.data());
  bytes[0]=0x27; bytes[1]=0x52; bytes[2]=0x81; bytes[3]=0x10;
  require(!freej_edit::packed_show_pixels(padded),"RGBA erroneously admitted as a packed BGRA lease");
  freej_edit::show_rgb24(padded,rgb,{});
  require(rgb.rgb==std::vector<std::uint8_t>{0x27,0x52,0x81},"RGBA conversion changed channels");
  std::cout << "SHOW_COPIES " << matching.show_leases << ' ' << matching.show_rgb24_bytes
            << ' ' << converted.show_rgb24_copies << ' ' << converted.show_rgb24_bytes << '\n';
}
#endif
}

int show_ticks_driver(int argc,char **argv) {
  try {
#ifdef FREEJ_WINDOWS_SHOW_HOST
    require(JS_Init(),"initialize portable Windows SpiderMonkey runtime");
    struct Shutdown { ~Shutdown() { JS_ShutDown(); } } shutdown;
#endif
    const std::string_view mode=argc>1 ? argv[1] : "";
    if (mode=="--show-ticks" && argc==5) timelines(argv[2],argv[3],argv[4]);
    else if (mode=="--show-ticks-blocked" && argc==3) blocked(argv[2]);
#ifndef FREEJ_WINDOWS_SHOW_HOST
    else if (mode=="--show-ticks-copies" && argc==4) copies(argv[2],argv[3]);
#endif
    else throw std::invalid_argument("expected show tick fixture arguments");
    std::cout << "SHOW_TICKS_PASS\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}

#ifndef FREEJ_WINDOWS_SHOW_HOST
int main(int argc,char **argv) { return show_ticks_driver(argc,argv); }
#endif
