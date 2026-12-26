#include "gpu/snapshot.h"
#include "gpu/auto_workload.h"
#include <filter_instance.h>
#include "replay_fixture.h"
#include <blitter.h>
#include <soft_screen.h>
#include <sdl_screen.h>
#include <fastmemcpy.h>
#include <cstring>
#include <iostream>

using namespace freej_gpu_test;
using freej_gpu::freeze_layers;
struct SnapshotTile : Tile {
  using Tile::Tile;
  void invalidate() { clear_frame(); }
  void settle() { deferred_calls->do_jobs(); }
};

int main(int argc, char **argv) {
  try {
    require(argc == 2, "case required");
    find_best_memcpy();
    const std::string test = argv[1];
    SoftScreen screen;
    require(screen.init(30, 20, 32), "screen init");
    auto first = std::make_unique<SnapshotTile>(1, 5, 3, true);
    require(screen.add_layer(first.get()), "attach first");
    first->publish(0);
    const auto frozen = freeze_layers(screen, 17);
    require(frozen.size() == 1 && frozen[0].cpu_reason.empty() && frozen[0].frame, "freeze first");
    require(frozen[0].frame->layout.format == freej_engine::FrameFormat::rgba32,
        "historical native format tag changed");
    const auto pixel = frozen[0].frame->pixels.front();
    require((pixel & red_bitmask) == (101u << 16) && (pixel & green_bitmask) == (23u << 8) &&
        (pixel & blue_bitmask) == 59u && (pixel & alpha_bitmask) == alpha_bitmask,
        "native channel masks changed");
    if (test == "generation-reuse") {
      Tile second(2, 5, 3, true);
      require(screen.add_layer(&second), "attach second");
      second.publish(0);
      auto next = freeze_layers(screen, 17);
      require(next.size() == 2 && next[0].image == frozen[0].image, "end-to-prev order");
      require(next[0].image.generation == next[1].image.generation &&
          next[0].image.incarnation != next[1].image.incarnation, "equal generations aliased sources");
      require(!(freeze_layers(screen, 18)[0].image == frozen[0].image), "epoch omitted");
      screen.rem_layer(&second);
    } else if (test == "detach-reattach") {
      screen.rem_layer(first.get());
      require(freeze_layers(screen, 17).empty(), "detached source retained");
      require(screen.add_layer(first.get()), "reattach first");
      first->publish(1);
      auto next = freeze_layers(screen, 17);
      require(next[0].image.incarnation == frozen[0].image.incarnation &&
          next[0].image.generation > frozen[0].image.generation, "reattach identity/generation");
    } else if (test == "deletion-before-submit") {
      screen.rem_layer(first.get());
      first.reset();
      require(frozen[0].frame->pixels.size() == 15 && frozen[0].frame->pixels.back() != 0,
          "deleted source invalidated frozen pixels");
      auto replacement = std::make_unique<Tile>(1, 5, 3, true);
      require(screen.add_layer(replacement.get()), "replacement attach");
      replacement->publish(0);
      require(freeze_layers(screen, 17)[0].image.incarnation != frozen[0].image.incarnation,
          "replacement source aliases removed source");
      screen.rem_layer(replacement.get());
    } else if (test == "params-only") {
      auto *param = new Parameter(Parameter::NUMBER);
      param->multiplier = 255;
      double value = 0.5;
      require(param->set(&value), "parameter set");
      first->current_blit->parameters.append(param);
      first->blitter->set_placement(SDL_Rect{3, 4, 17, 9}, LayoutFit::cover, 123);
      first->set_position(7, 8);
      first->set_rotate(32);
      first->set_zoom(2, 3);
      first->settle();
      first->antialias = true;
      auto next = freeze_layers(screen, 17);
      require(next[0].image == frozen[0].image, "transform invalidated content");
      require(next[0].geometry.x == 7 && next[0].geometry.y == 8 && next[0].angle == 32 &&
          next[0].zoom_x == 2 && next[0].zoom_y == 3 && next[0].antialias, "transform not copied");
      require(next[0].placement.enabled && next[0].placement.width == 17 &&
          next[0].placement.fit == int(LayoutFit::cover) && next[0].placement.opacity == 123,
          "placement not copied before crop");
      const auto &p = next[0].parameters.back();
      double stored = 0;
      require(p.value.size() == sizeof stored && p.multiplier == 255, "parameter shape");
      std::memcpy(&stored, p.value.data(), sizeof stored);
      require(stored == 127.5, "parameter internal storage changed");
      const auto owned_bytes = p.value;
      value = 1;
      param->set(&value);
      auto changed = freeze_layers(screen, 17);
      require(changed[0].image == next[0].image, "parameter invalidated image key");
      std::memcpy(&stored, changed[0].parameters.back().value.data(), sizeof stored);
      require(stored == 255 && changed[0].parameters.back().value != owned_bytes,
          "fresh snapshot missed parameter change");
      screen.rem_layer(first.get());
      first.reset();
      require(next[0].parameters.back().value == owned_bytes, "owned parameter bytes changed");
    } else if (test == "buffer-mismatch") {
      auto *saved = first->buffer;
      first->buffer = first->input.data();
      auto next = freeze_layers(screen, 17);
      require(next[0].cpu_reason == "buffer-lease-mismatch" && !next[0].frame &&
          !next[0].image.incarnation, "borrowed buffer admitted");
      auto copied=freeze_layers(screen,17,true);
      require(!copied[0].frame && copied[0].cpu_frame &&
          copied[0].cpu_frame->pixels.front()==first->input.front(),"owned CPU-only source snapshot");
      first->buffer = saved;
      first->geo.bytewidth += 4;
      require(freeze_layers(screen, 17)[0].cpu_reason == "buffer-lease-mismatch", "stride mismatch admitted");
      require(!freeze_layers(screen,17,true)[0].cpu_frame,"invalid publication stride was reread");
      first->geo.bytewidth -= 4;
      ++first->geo.w;
      require(freeze_layers(screen, 17)[0].cpu_reason == "buffer-lease-mismatch", "size mismatch admitted");
      require(!freeze_layers(screen,17,true)[0].cpu_frame,"invalid publication extent was reread");
      --first->geo.w;
      first->buffer=static_cast<std::uint32_t*>(saved)+1;
      require(!freeze_layers(screen,17,true)[0].cpu_frame,"interior publication pointer was reread");
      first->buffer=saved;
      first->invalidate();
      first->buffer = first->input.data();
      auto missing = freeze_layers(screen, 17);
      require(missing[0].cpu_reason == "missing-lease" && !missing[0].frame, "missing lease admitted");
      require(freeze_layers(screen,17,true)[0].cpu_frame!=nullptr,"missing lease CPU snapshot unavailable");
      first->active = false;
      require(freeze_layers(screen, 17).empty(), "inactive source captured");
      first->active = true;
      first->opened = false;
      require(freeze_layers(screen, 17).empty(), "closed source captured");
    } else if(test=="auto-features") {
      SdlScreen native(true);require(native.init(30,20,32),"native CPU surface");
      SnapshotTile actual(1,5,3,true);require(native.add_layer(&actual),"native owner");actual.publish(0);
      require(actual.set_blit("SDL"),"copy blit");
      actual.blitter->set_placement(SDL_Rect{0,0,10,6},LayoutFit::stretch,127);
      FilterInstance marker;actual.filters.append(&marker);
      freej_gpu::CanvasInput input;input.width=30;input.height=20;input.clear=false;
      input.draws=freeze_layers(native,17,true);marker.rem();
      require(input.draws.size()==1&&input.draws[0].filtered,"frozen filter feature");
      auto work=freej_gpu::auto_workload(input,2,true);
      const auto required=freej_gpu::auto_composite|freej_gpu::auto_alpha|freej_gpu::auto_transform|
          freej_gpu::auto_cpu_effect|freej_gpu::auto_history|freej_gpu::auto_multi_output|freej_gpu::auto_picture;
      require(work.features==std::uint64_t(required),"actual frozen workload features");
      actual.blitter->set_placement(SDL_Rect{0,0,5,3},LayoutFit::stretch,255);
      input.draws=freeze_layers(native,17,true);input.clear=true;
      work=freej_gpu::auto_workload(input,1,false);
      require(work.features==freej_gpu::auto_composite,"feature removal after new freeze");
      native.rem_layer(&actual);
    } else throw std::runtime_error("unknown case");
    if (first) screen.rem_layer(first.get());
    std::cout << "PASS " << test << '\n';
    return 0;
  } catch (const std::exception &error) {
    std::cerr << "FAIL " << error.what() << '\n';
    return 1;
  }
}
