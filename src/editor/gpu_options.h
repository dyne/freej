// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../engine/composition_tick.h"
#include <functional>
#include <optional>
#include <string_view>

struct SDL_Renderer;
struct SDL_Window;

namespace freej_edit {
enum class GpuMode { off, automatic, vulkan, presentation_only };

inline std::optional<GpuMode> parse_editor_gpu(std::string_view mode) {
  if (mode=="off") return GpuMode::off;
  if (mode=="auto") return GpuMode::automatic;
  if (mode=="vulkan") return GpuMode::vulkan;
  return std::nullopt;
}

// An explicit Vulkan request may fall back on an ineligible project. A
// missing adapter for an explicit request remains a capability error.
struct GpuChoice {
  bool use_vulkan;
  bool unavailable;
  const char *reason;
};
inline GpuChoice choose_editor_gpu(GpuMode mode,bool compiled,const char *ineligible) {
  if (mode==GpuMode::off) return {false,false,"off"};
  if (mode==GpuMode::presentation_only) return {false,false,"presentation-only"};
  if (!compiled) return {false,mode==GpuMode::vulkan,"compiled-out"};
  if (ineligible) return {false,false,ineligible};
  if (mode==GpuMode::automatic) return {false,false,"qualification-unknown"};
  return {true,false,nullptr};
}

class ExportGpu {
public:
  static constexpr unsigned max_in_flight=3;
  struct Stats {
    std::uint64_t peak_bytes, budget_bytes, peak_in_flight;
    std::uint64_t completion_stalls, admission_stalls;
    std::uint64_t readback_logical_bytes, readback_bytes, nv12_frames, copied_bytes;
    std::uint64_t source_upload_bytes;
  };
  struct Picture {
    std::vector<unsigned char> bytes;
    // Zero for RGBA. For NV12 the same byte stride applies to both planes.
    unsigned nv12_stride=0;
    freej_engine::FrameLease cpu_pixels;
  };
  virtual ~ExportGpu()=default;
  virtual bool can_submit() const=0;
  // False means admission pressure. The caller retains the prepared tick
  // while it consumes an older picture, then retries without evaluating it.
  virtual bool submit(const freej_engine::CompositionLease &)=0;
  // Only the oldest picture can be taken. Nonblocking calls leave a pending
  // picture queued. The caller owns the copied bytes until encoding finishes.
  virtual freej_engine::CompositionLease receive(Picture&,bool wait=true,
                                                 const std::function<bool()> &cancelled={})=0;
  virtual std::uint64_t submitted_draws() const=0;
  virtual std::optional<Stats> stats() const { return std::nullopt; }
};
using ExportGpuFactory=std::unique_ptr<ExportGpu>(*)(bool prefer_nv12);

struct ExportGpuOptions {
  GpuMode mode=GpuMode::off;
  ExportGpuFactory factory=nullptr;
};

class ReviewGpu;
using ReviewGpuFactory=std::unique_ptr<ReviewGpu>(*)(SDL_Window *);
struct ReviewGpuOptions {
  std::optional<GpuMode> mode;
  ReviewGpuFactory factory=nullptr;
  std::function<SDL_Renderer *(SDL_Window *)> presentation;
  bool report_display=false;
};

struct EditorGpuOptions {
  ExportGpuOptions file;
  ReviewGpuOptions review;
};
}
