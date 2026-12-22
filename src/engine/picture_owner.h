#pragma once
#include "frame_storage.h"
#include <atomic>
#include <limits>
#include <mutex>
#include <stdexcept>
class ViewPort;
namespace freej_engine {
#if defined(__GNUC__)
#define FREEJ_PICTURE_PRIVATE __attribute__((visibility("hidden")))
#else
#define FREEJ_PICTURE_PRIVATE
#endif
struct FREEJ_PICTURE_PRIVATE PictureOwner {
  std::weak_ptr<void> execution;
  std::atomic<bool> alive{true};
  bool valid()const{return alive.load() && !execution.expired();}
};
struct FREEJ_PICTURE_PRIVATE PicturePublication {
  std::weak_ptr<PictureOwner> owner;
  FrameLease cpu;
  std::uint64_t serial=0;
  unsigned width=0,height=0;
  bool gpu=false;
  bool valid(unsigned w,unsigned h)const {
    auto active=owner.lock();
    return serial && active && active->valid() && width==w && height==h &&
      (gpu || (cpu && cpu->layout.width==w && cpu->layout.height==h && cpu->pixels.size()==std::size_t(w)*h));
  }
  bool owns(const std::shared_ptr<PictureOwner> &value)const {
    return !owner.owner_before(value) && !value.owner_before(owner);
  }
};
// One private state object is shared by the library and native output bridge.
// Weak control-block identity prevents stale GC/dispose from clearing a newer
// owner, including allocator address reuse. No JS or GPU handle is stored here.
class FREEJ_PICTURE_PRIVATE PictureScreenState {
  std::mutex mutex_;
  PicturePublication committed_,pending_;
  std::uint64_t sequence_=0;
  bool managed_=false;
public:
  struct Snapshot {PicturePublication committed,pending;bool managed=false;};
  void (*clear_legacy)(ViewPort&)=nullptr;
  std::uint64_t issue() {
    std::lock_guard lock(mutex_);
    if(sequence_==std::numeric_limits<std::uint64_t>::max())throw std::runtime_error("picture publication identity exhausted");
    return ++sequence_;
  }
  Snapshot snapshot(){std::lock_guard lock(mutex_);return {committed_,pending_,managed_};}
  bool commit(PicturePublication image) {
    std::lock_guard lock(mutex_);
    if(image.serial<committed_.serial)return false;
    committed_=std::move(image);managed_=true;
    if(pending_.serial<=committed_.serial)pending_={};return true;
  }
  void queue(PicturePublication image) {
    std::lock_guard lock(mutex_);
    if(image.serial>committed_.serial && image.serial>pending_.serial)pending_=std::move(image);
  }
  void discard(std::uint64_t serial){std::lock_guard lock(mutex_);if(pending_.serial==serial)pending_={};}
  void retire(const std::shared_ptr<PictureOwner> &owner) {
    std::lock_guard lock(mutex_);
    if(!owner || committed_.owns(owner)){committed_.cpu.reset();committed_.owner.reset();}
    if(!owner || pending_.owns(owner))pending_={};
  }
  void retire_serial(std::uint64_t serial) {
    std::lock_guard lock(mutex_);if(committed_.serial==serial){committed_.owner.reset();committed_.cpu.reset();}
  }
  void legacy() {
    std::lock_guard lock(mutex_);committed_={};pending_={};managed_=false;
    if(sequence_!=std::numeric_limits<std::uint64_t>::max())committed_.serial=++sequence_;
  }
  void observed(std::uint64_t serial,FrameLease frame) {
    std::lock_guard lock(mutex_);if(committed_.serial==serial)committed_.cpu=std::move(frame);
  }
};
#if defined(__GNUC__)
__attribute__((visibility("hidden")))
#endif
std::shared_ptr<PictureScreenState> picture_state(ViewPort&,bool create=true);
#if defined(__GNUC__)
__attribute__((visibility("hidden")))
#endif
void forget_picture_state(ViewPort&);
#if defined(__GNUC__)
__attribute__((visibility("hidden")))
#endif
FrameLease ordinary_picture(ViewPort&);
}

#undef FREEJ_PICTURE_PRIVATE
