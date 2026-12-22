#include "engine/picture_owner.h"
#include "gpu/replay.h"
#include <screen.h>
#include <sdl_screen.h>
#include <map>
namespace freej_engine {
namespace {std::mutex states_mutex;std::map<ViewPort*,std::shared_ptr<PictureScreenState>> states;}
std::shared_ptr<PictureScreenState> picture_state(ViewPort &screen,bool create) {
  std::lock_guard lock(states_mutex);
  auto found=states.find(&screen);if(found!=states.end())return found->second;
  if(!create)return {};
  auto state=std::make_shared<PictureScreenState>();state->clear_legacy=FrameAccess::clear_legacy_picture;return states.emplace(&screen,std::move(state)).first->second;
}
void forget_picture_state(ViewPort &screen){std::lock_guard lock(states_mutex);states.erase(&screen);}
FrameLease ordinary_picture(ViewPort &screen) {
  if(!dynamic_cast<SdlScreen*>(&screen))return {};
  freej_gpu::CanvasInput input;input.width=screen.geo.w;input.height=screen.geo.h;input.clear=true;
  input.draws=freej_gpu::freeze_layers(screen,0,true);return freej_gpu::replay_cpu(input,{});
}
}
