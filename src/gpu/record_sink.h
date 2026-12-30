#pragma once
#include "../engine/frame_storage.h"
#include <deque>
#include <functional>
#include <limits>

namespace freej_gpu {
// Private, owner-thread recording boundary. No window/SDL/FFmpeg handle escapes.
// PTS and duration use the configured rational time base; audio uses sample_rate.
struct RecordingConfig {
  unsigned width=0,height=0,channels=0,sample_rate=0;
  freej_engine::FrameFormat format=freej_engine::FrameFormat::rgba32;
  std::int64_t time_base_num=0,time_base_den=0;
  std::size_t capacity=2,byte_limit=64*1024*1024;
  bool live=false;
};
struct RecordingStamp {
  std::uint64_t revision=0,epoch=0;
  std::int64_t frame=0,pts=0,duration=0,first_sample=0,end_sample=0;
};
struct RecordedFrame {
  std::uint64_t id=0;
  RecordingStamp stamp;
  freej_engine::FrameLease image;
  std::vector<float> audio;
};
enum class RecordingProgress {pending,complete,failed};
enum class RecordingSubmit {inactive,queued,backpressure,dropped,rejected,failed};
class RecordingBackend {
public:
  virtual ~RecordingBackend()=default;
  // Must validate codec/container/geometry/clock/audio before creating output.
  virtual bool preflight(const RecordingConfig&)=0;
  virtual bool open()=0;
  // pending MUST mean no part of this frame was consumed. complete transfers
  // responsibility for all video and audio to the backend. No borrowed data
  // may survive this call: an asynchronous backend must own its own bounded copy.
  virtual RecordingProgress write(const RecordedFrame&)=0;
  virtual RecordingProgress drain()=0;
  // Roll back unpublished output on failure/cancel; release codec/mux resources.
  virtual void close() noexcept=0;
};
class RecordingSink final {
public:
  RecordingSink()=default;
  ~RecordingSink() {cancel();}
  RecordingSink(const RecordingSink&)=delete;
  RecordingSink& operator=(const RecordingSink&)=delete;
  bool start(RecordingConfig c,std::shared_ptr<RecordingBackend> backend) {
    // Each episode is single use, including a failed open. Never restart an
    // encoder after accepting output; its destination may already be committed.
    if(busy_ || state_!=State::unused)return false;
    state_=State::failed;
    if(!backend || !c.width || !c.height || c.width>16384 || c.height>16384 ||
       c.channels>32 || (c.channels && !c.sample_rate) || (!c.channels && c.sample_rate) ||
       (c.format!=freej_engine::FrameFormat::rgba32 && c.format!=freej_engine::FrameFormat::bgra32 && c.format!=freej_engine::FrameFormat::argb32) ||
       c.time_base_num<=0 || c.time_base_den<=0 || !c.capacity || c.capacity>8 ||
       c.byte_limit>64*1024*1024)return false;
    const auto pixels=std::uint64_t(c.width)*c.height;
    if(pixels>c.byte_limit/4)return false;
    config_=c;image_bytes_=std::size_t(pixels)*4;backend_=std::move(backend);
    try {
      busy_=true;const auto supported=backend_->preflight(c);busy_=false;
      if(settle_cancel())return false;
      if(!supported) {fail();return false;}
      busy_=true;const auto opened=backend_->open();busy_=false;
      if(settle_cancel())return false;
      if(!opened) {fail();return false;}
    } catch(...) {busy_=false;fail();return false;}
    state_=State::active;return true;
  }
  bool accepts(const freej_engine::FrameLayout &layout) const {
    return layout.width==config_.width && layout.height==config_.height &&
      layout.stride_bytes==std::size_t(config_.width)*4 && layout.format==config_.format;
  }
  // Producer calls before advancing a file tick. Backpressure consumes neither
  // the request nor its capture callback. Poll on later owner ticks, then retry
  // the exact request. No busy waits or engine/input locks here. Live overload
  // drops the newest whole video+audio interval, keeping accepted work ordered.
  RecordingSubmit submit(RecordingStamp stamp,const std::vector<float> &audio,
                         const std::function<freej_engine::FrameLease()> &capture) {
    if(state_!=State::active)return RecordingSubmit::inactive;
    if(busy_)return RecordingSubmit::rejected;
    if(!valid(stamp,audio) || !capture || next_id_==std::numeric_limits<std::uint64_t>::max())
      return RecordingSubmit::rejected;
    const auto charge=image_bytes_+audio.size()*sizeof(float);
    if(queue_.size()>=config_.capacity || charge>config_.byte_limit-bytes_) {
      if(!config_.live)return RecordingSubmit::backpressure;
      ++next_id_;++dropped_;previous_=stamp;have_previous_=true;return RecordingSubmit::dropped;
    }
    try {
      busy_=true;auto image=capture();busy_=false;
      if(settle_cancel())return RecordingSubmit::failed;
      if(!image || image->planes || !accepts(image->layout) || image->pixels.size()!=image_bytes_/4) {
        fail();return RecordingSubmit::failed;
      }
      RecordedFrame frame{next_id_+1,stamp,std::move(image),audio};
      // Retained vector allocations, including excess producer capacity, count
      // against the ledger. Oversized captures fail the episode, never grow it.
      if(frame.image->pixels.capacity()>config_.byte_limit/4 || frame.audio.capacity()>config_.byte_limit/sizeof(float)) {
        fail();return RecordingSubmit::failed;
      }
      const auto retained=frame.image->pixels.capacity()*4+frame.audio.capacity()*sizeof(float);
      if(retained>config_.byte_limit-bytes_) {fail();return RecordingSubmit::failed;}
      queue_.push_back({std::move(frame),retained});
      bytes_+=retained;++next_id_;previous_=stamp;have_previous_=true;
      return RecordingSubmit::queued;
    } catch(...) {busy_=false;fail();return RecordingSubmit::failed;}
  }
  // At most one backend operation per call. A slow codec cannot block input by
  // draining an unbounded queue in one scheduling turn. Backend calls themselves
  // must be bounded/nonblocking; FFmpeg EAGAIN is pending, not frame loss.
  RecordingProgress poll() {
    if(busy_)return RecordingProgress::pending;
    if(state_==State::failed || state_==State::cancelled)return RecordingProgress::failed;
    if(state_==State::unused || state_==State::complete)return RecordingProgress::complete;
    try {
      if(!queue_.empty()) {
        busy_=true;const auto result=backend_->write(queue_.front().frame);busy_=false;
        if(settle_cancel())return RecordingProgress::failed;
        if(result==RecordingProgress::failed) {fail();return result;}
        if(result==RecordingProgress::complete) {
          bytes_-=queue_.front().bytes;queue_.pop_front();
        }
        return RecordingProgress::pending;
      }
      if(state_==State::draining) {
        busy_=true;const auto result=backend_->drain();busy_=false;
        if(settle_cancel())return RecordingProgress::failed;
        if(result==RecordingProgress::failed)fail();
        if(result==RecordingProgress::complete) {state_=State::complete;backend_->close();backend_.reset();}
        return result;
      }
      return RecordingProgress::pending;
    } catch(...) {busy_=false;fail();return RecordingProgress::failed;}
  }
  RecordingProgress finish() {if(busy_)return RecordingProgress::pending;if(state_==State::active)state_=State::draining;return poll();}
  void cancel() noexcept {
    if(busy_) {cancel_requested_=true;return;}
    if(state_==State::active || state_==State::draining) {state_=State::cancelled;clear();}
  }
  std::size_t size() const {return queue_.size();}
  std::size_t bytes() const {return bytes_;}
  std::uint64_t dropped() const {return dropped_;}
private:
  enum class State {unused,active,draining,complete,failed,cancelled};
  bool valid(const RecordingStamp &s,const std::vector<float> &audio) const {
    if(s.frame<0 || s.pts<0 || s.duration<=0 || s.pts>std::numeric_limits<std::int64_t>::max()-s.duration ||
       s.first_sample<0 || s.end_sample<s.first_sample)return false;
    const auto samples=std::uint64_t(s.end_sample-s.first_sample);
    // Reject a permanently oversized frame rather than reporting retryable
    // pressure forever. Check all arithmetic before multiplying or copying.
    if(samples && !config_.channels)return false;
    if(config_.channels && samples>(config_.byte_limit-image_bytes_)/sizeof(float)/config_.channels)return false;
    if(audio.size()!=samples*config_.channels)return false;
    if(have_previous_) {
      if(s.revision!=previous_.revision || s.epoch!=previous_.epoch || s.frame<=previous_.frame ||
         s.pts<previous_.pts+previous_.duration || s.first_sample<previous_.end_sample)return false;
      if(!config_.live && (s.frame!=previous_.frame+1 || s.pts!=previous_.pts+previous_.duration ||
                           s.first_sample!=previous_.end_sample))return false;
    }
    return true;
  }
  void clear() noexcept {queue_.clear();bytes_=0;auto backend=std::move(backend_);if(backend)backend->close();}
  bool settle_cancel() noexcept {
    if(!cancel_requested_)return false;
    cancel_requested_=false;state_=State::cancelled;clear();return true;
  }
  void fail() noexcept {state_=State::failed;clear();}
  State state_=State::unused;
  RecordingConfig config_;
  std::shared_ptr<RecordingBackend> backend_;
  struct Entry {RecordedFrame frame;std::size_t bytes;};
  std::deque<Entry> queue_;
  RecordingStamp previous_;
  bool have_previous_=false,busy_=false,cancel_requested_=false;
  std::size_t image_bytes_=0,bytes_=0;
  std::uint64_t next_id_=0,dropped_=0;
};
}
