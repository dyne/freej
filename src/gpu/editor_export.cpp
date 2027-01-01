// SPDX-License-Identifier: GPL-3.0-or-later
#include "editor_export.h"
#include "../engine/frame_diagnostics.h"

namespace freej_gpu {
EditorExport::EditorExport(std::uint64_t budget,unsigned depth,bool prefer_nv12)
    :owner_(budget),slots_count_(depth),prefer_nv12_(prefer_nv12),depth_(depth) {
  if (!depth || depth>max_in_flight) throw std::invalid_argument("invalid Vulkan export depth");
  const auto probe=owner_.start(Mode::vulkan);
  if (owner_.state()!=DeviceState::ready)
    throw freej_edit::Error("unavailable_capability","/gpu",
                           "Vulkan composition unavailable: "+probe.stage+" "+probe.error);
  epoch_=owner_.generation();
}

EditorExport::~EditorExport() {
  close();
}

void EditorExport::close() noexcept {
  stopped_=true;
  if (owner_.generation()==epoch_) {
    if (size_) owner_.operate(epoch_,[&](auto *) { owner_.resources(epoch_).detach(output); });
    owner_.retire();
  }
  slots_={};
  size_=0;
}

std::optional<EditorExport::Stats> EditorExport::stats() const {
  const auto resources=owner_.resource_stats();
  return Stats{resources.peak_bytes,resources.limit,resources.peak_inflight,completion_stalls_,admission_stalls_,
               resources.download_logical_bytes,resources.download_bytes,resources.nv12_downloads,copied_bytes_,
               owner_.editor_source_upload_bytes()};
}

bool EditorExport::submit(const freej_engine::CompositionLease &tick) try {
  if (stopped_ || !tick || owner_.generation()!=epoch_ || owner_.state()!=DeviceState::ready)
    throw freej_edit::Error("output_error","/gpu","Vulkan export owner unavailable");
  if (!can_submit()) return false;
  const auto &request=tick->request;
  if (last_submitted_) {
    const auto &last=*last_submitted_;
    if (request.epoch!=last.epoch || request.revision!=last.revision ||
        request.frame<=0 || request.frame-1!=last.frame ||
        request.begin!=last.end || request.first_sample!=last.end_sample)
      throw freej_edit::Error("output_error","/gpu","stale or discontinuous Vulkan export request");
  }

  namespace observation=freej_engine::observation;
  observation::Phase phase(observation::Stage::cpu_submit,{std::uint64_t(tick->request.frame),{}});
  const auto before=submitted_draws();
  const auto prepared=prepared_editor_picture(tick);
  const bool cpu=prepared && prepared->cpu_frame;
  const auto admitted=cpu ? FrameAdmission{} : submit_editor_picture(owner_,output,tick,true,slots_count_,prefer_nv12_);
  if (!cpu && !admitted.token) {
    const std::string_view reason=admitted.reason;
    if (size_ && (reason=="byte-budget" || reason=="byte-budget-pending" || reason=="source-limit")) {
      depth_=size_;
      ++admission_stalls_;
      return false;
    }
    throw freej_edit::Error("output_error","/gpu",admitted.reason);
  }
  slots_[(head_+size_)%slots_.size()]={tick,admitted.token};
  ++size_;
  last_submitted_=request;
  phase.count(observation::Counter::calls,submitted_draws()-before);
  return true;
} catch (...) {
  stopped_=true;
  throw;
}

freej_engine::CompositionLease EditorExport::receive(Picture &picture,bool wait,
                                                     const std::function<bool()> &cancelled) try {
  if (!size_) return {};
  if (stopped_) throw freej_edit::Error("output_error","/gpu","Vulkan export already stopped");
  auto &slot=slots_[head_];
  namespace observation=freej_engine::observation;
  const observation::FrameWork work{std::uint64_t(slot.tick->request.frame),{}};
  if (!slot.token) {
    if (cancelled && cancelled())
      throw freej_edit::Error("interrupted","/output","render interrupted; previous destination preserved");
    picture.cpu_pixels=prepared_editor_picture(slot.tick)->cpu_frame;
    picture.bytes.clear();
    picture.nv12_stride=0;
    auto tick=std::move(slot.tick);
    head_=(head_+1)%slots_.size();
    --size_;
    return tick;
  }
  std::optional<observation::Phase> stall;
  for (;;) {
    if (cancelled && cancelled())
      throw freej_edit::Error("interrupted","/output","render interrupted; previous destination preserved");
    auto status=ResourcePool::Completion::failed;
    owner_.operate(epoch_,[&](auto *) { status=owner_.resources(epoch_).completion(slot.token); });
    if (status==ResourcePool::Completion::failed)
      throw freej_edit::Error("output_error","/gpu","Vulkan picture completion failed");
    if (status==ResourcePool::Completion::ready) break;
    if (!wait) return {};
    if (!stall) {
      ++completion_stalls_;
      stall.emplace(observation::Stage::queue_wait,work);
    }
    // SDL's blocking fence wait has no timeout. Poll the head on the native
    // owner so a stop request can still end consumption between checks.
    SDL_Delay(1);
  }
  stall.reset();
  if (cancelled && cancelled())
    throw freej_edit::Error("interrupted","/output","render interrupted; previous destination preserved");
  bool read=false;
  owner_.operate(epoch_,[&](auto *) {
    auto &pool=owner_.resources(epoch_);
    observation::Phase transfer(observation::Stage::transfer,work);
    read=pool.read(slot.token,picture.bytes,&picture.nv12_stride) && pool.release(slot.token);
    if (read) transfer.payload(picture.bytes.size());
  });
  if (!read) throw freej_edit::Error("output_error","/gpu","incomplete Vulkan picture");
  picture.cpu_pixels.reset();
  copied_bytes_+=picture.bytes.size();
  auto tick=std::move(slot.tick);
  slot.token={};
  head_=(head_+1)%slots_.size();
  --size_;
  return tick;
} catch (...) {
  stopped_=true;
  throw;
}

std::unique_ptr<freej_edit::ExportGpu> create_editor_export(bool prefer_nv12) {
  return std::make_unique<EditorExport>(configured_editor_budget(),EditorExport::max_in_flight,prefer_nv12);
}
}
