#pragma once
#include <filter_instance.h>
#include <mixer.h>
#include <memory>
#include <vector>

namespace freej_engine {
// Owned by the playback/event thread. Both hosts use the same canonical BGRA
// FilterInstance entry point before placement, alpha and layer opacity.
class FilterChain {
public:
  void add(std::shared_ptr<FilterInstance> instance);
  bool empty() const { return filters_.empty(); }
  freej_mixer::Frame process(freej_mixer::Frame frame, double seconds);
private:
  std::vector<std::shared_ptr<FilterInstance>> filters_;
  std::vector<std::uint32_t> packed_;
};
}
