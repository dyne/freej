#pragma once
#include "frame_storage.h"
#include "frame_diagnostics.h"
#include <cstring>
#include <mutex>
#include <new>

namespace freej_engine {
struct StillCacheTestAccess;
// Private CPU result storage. The payload never escapes: publication copies it
// into the normal FrameStore generation while the budget lock remains held.
class StillFilterCache {
public:
  struct Key {
    const void *source=nullptr, *instance=nullptr, *prototype=nullptr, *core=nullptr, *output=nullptr;
    std::uint64_t source_revision=0, filter_revision=0;
    unsigned width=0,height=0,format=0;
    std::size_t pitch=0,chain_length=0,parameters=0;
    bool enabled=false;
    unsigned publication_format=0;
    bool operator==(const Key &) const = default;
  };
private:
  struct Budget {
    std::mutex mutex;
    std::size_t limit=64*1024*1024,used=0;
    StillFilterCache *first=nullptr,*last=nullptr;
    bool fail_next_allocation=false;
  };
  static Budget *budget() {
    // Process lifetime, including scripted std::exit and surviving embeddings.
    static Budget *const value=new(std::nothrow) Budget;
    return value;
  }
  Key key_{};
  std::unique_ptr<std::uint32_t[]> pixels_;
  std::size_t bytes_=0;
  StillFilterCache *previous_=nullptr,*next_=nullptr;
  void unlink(Budget &b) {
    if(previous_)previous_->next_=next_; else if(b.first==this)b.first=next_;
    if(next_)next_->previous_=previous_; else if(b.last==this)b.last=previous_;
    previous_=next_=nullptr;
  }
  void clear(Budget &b) {
    unlink(b); b.used-=bytes_; bytes_=0; pixels_.reset(); key_={};
  }
  void touch(Budget &b) {
    unlink(b); previous_=b.last;
    if(b.last)b.last->next_=this; else b.first=this;
    b.last=this;
  }
  friend struct StillCacheTestAccess;
public:
  ~StillFilterCache() { invalidate(); }
  void invalidate() {
    if(auto *b=budget()) { std::lock_guard lock(b->mutex); clear(*b); }
  }
  template<class Compute>
  std::shared_ptr<Frame> prepare(Key key, FrameLayout layout, FrameStore &frames, Compute compute) {
    auto *b=budget(); if(!b)return {};
    std::lock_guard lock(b->mutex);
    try {
      if(!pixels_ || !(key_==key)) {
        clear(*b);
        if(key.width<8 || key.height<8 || key.width>2048 || key.height>2048 ||
           key.width%8 || key.height%8 || key.pitch<key.width*4)return {};
        const auto bytes=std::size_t(key.width)*key.height*4;
        if(!bytes || bytes>b->limit)return {};
        while(b->used>b->limit-bytes && b->first)b->first->clear(*b);
        if(b->fail_next_allocation) {b->fail_next_allocation=false;return {};}
        pixels_.reset(new(std::nothrow) std::uint32_t[bytes/4]);
        if(!pixels_)return {};
        bytes_=bytes; b->used+=bytes;
        auto *output=compute();
        if(!output) {clear(*b);return {};}
        {
          observation::Phase copying(observation::Stage::pack);
          copying.count(observation::Counter::allocations,1);
          copying.count(observation::Counter::bytes,bytes);
          std::memcpy(pixels_.get(),output,bytes);
        }
        key_=key;
      }
      touch(*b);
      auto frame=frames.prepare(pixels_.get(),layout);
      if(!frame)clear(*b);
      return frame;
    } catch(...) {clear(*b);throw;}
  }
};
}
