// SPDX-License-Identifier: GPL-3.0-or-later
#include "show.h"
#include "../show_request.h"

namespace freej_edit {

TimelineShow::TimelineShow(const std::filesystem::path &path,int width,int height,freej_show::Ratio cadence,
    freej_show::Ratio end)
  : path_(path),width_(width),height_(height),cadence_(cadence),
    count_(freej_show::frame_count(end,cadence).value_or(0)) {
  if (!count_) throw Error("invalid_request","/show","show exceeds the supported frame count or cadence");
}

TimelineShow::~TimelineShow()=default;

freej_engine::FrameLease TimelineShow::frame(std::int64_t index,const std::function<void()> &checkpoint,
    std::stop_token stop) {
  if (!freej_engine::show_tick_pending(index,count_))
    throw Error("script_error","/show","show ended before the requested frame");
  if (checkpoint) checkpoint();
  if (stop.stop_requested())
    throw freej_engine::CompositionFailure(freej_engine::CompositionError::cancelled,"composition cancelled");
  if (auto picture=frames_.snapshot(index)) return picture;
  if (frames_.rewinds(index)) {
    host_.reset();
    frames_.clear();
  }
  if (frames_.stopped()) throw Error("script_error","/show","show ended before the requested frame");
  frames_.request(index);
  try {
    if (!host_) host_=open(stop);
    auto picture=host_->advance(index,checkpoint,stop);
    if (checkpoint) checkpoint();
    if (stop.stop_requested())
      throw freej_engine::CompositionFailure(freej_engine::CompositionError::cancelled,"composition cancelled");
    if (!picture) throw Error("script_error","/show","show did not publish its viewport");
    frames_.publish(index,picture);
    return picture;
  } catch (...) {
    frames_.stop();
    host_.reset();
    throw;
  }
}

}
