#pragma once
#include "mixer.h"
#include "../engine/filter_chain.h"
#include <array>
#include <cmath>

namespace freej_windows {
enum class MixLayer : std::size_t { base, second, overlay };
enum class MixEffect { none, negative };

// Event-loop-owned state, reusable by the show host. Frames remain borrowed;
// every operator, alpha and rounding decision stays in the shared CPU mixer.
class MixControls {
public:
  MixControls() { state_[1].opacity = 128; }
  bool opacity(MixLayer layer, double value) {
    if (!std::isfinite(value) || value < 0 || value > 1) return false;
    state_[std::size_t(layer)].opacity = Uint8(std::lround(value*255));
    return true;
  }
  void visible(MixLayer layer, bool value) { state_[std::size_t(layer)].visible = value; }
  void effect(MixLayer layer, MixEffect value) { state_[std::size_t(layer)].effect = value; }
  void add_filter(MixLayer layer, std::shared_ptr<FilterInstance> filter) {
    state_[std::size_t(layer)].filters.add(std::move(filter));
  }
  bool plain_base() const {
    const auto &base=state_[std::size_t(MixLayer::base)];
    return base.visible && base.opacity==255 && base.effect==MixEffect::none && base.filters.empty();
  }
  freej_mixer::Draw draw(MixLayer layer, freej_mixer::Draw frame, double seconds = 0) {
    auto &state = state_[std::size_t(layer)];
    frame.frame = state.filters.process(frame.frame, seconds);
    frame.opacity = state.visible ? state.opacity : 0;
    if (state.effect == MixEffect::negative) frame.operation = freej_mixer::Operation::negative;
    return frame;
  }
private:
  struct State { Uint8 opacity = 255; bool visible = true; MixEffect effect = MixEffect::none;
    freej_engine::FilterChain filters; };
  std::array<State, 3> state_{};
};
}
