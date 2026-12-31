#pragma once

#include "snapshot.h"
#include "cpu_replay.h"
#include "resource_budget.h"
#include "../engine/portable_operations.h"
#include <SDL3/SDL.h>
#include <memory>
#include <vector>

namespace freej_gpu {

// Explicit byte encodings. native_argb_word is the historical layer convention,
// independent of host endianness and the misleading historical rgba32 tag.
using PixelEncoding = freej_ops::PixelEncoding;

struct PixelRows {
  // Extent begins at data; first_row is a byte offset to logical top-left.
  // A negative byte stride walks toward lower addresses, within this extent.
  const void *data = nullptr;
  std::size_t size = 0, first_row = 0;
  std::int64_t stride = 0;
  PixelEncoding encoding = PixelEncoding::native_argb_word;
};

struct UploadCounters {
  CpuReplay::Counter upload_record;
  std::uint64_t upload_bytes = 0, cache_hits = 0;
  std::uint64_t texture_allocations = 0, transfer_allocations = 0;
  std::uint64_t nv12_uploads = 0, nv12_conversions = 0;
};

struct UploadResult {
  SDL_GPUTexture *texture = nullptr; // Borrowed from cache, never a layer pointer.
  const char *reason = "none";
  std::shared_ptr<void> lifetime; // Pins an image through all frame consumers.
  explicit operator bool() const { return texture != nullptr; }
};

// Native-only, inside one DeviceOwner::operate callback. Input bytes are borrowed
// only during get(); the immutable image key promises identical logical pixels.
// It also promises one encoding: rgba32 permits native words or explicit RGBA
// bytes (fixed per key); bgra32/argb32 require their explicit byte encodings.
// A conflicting encoding for a cached key is rejected rather than reinterpreted.
// Every new image gets distinct storage; no in-flight transfer/texture is mapped
// or overwritten. The caller must drain its own draw/download commands before
// destroying this cache. Lifetime tokens must be released before its owner.
// ResourcePool supplies the managed budget and pins images across operations;
// only its completed, consumer-free entries may recycle physical storage.
class UploadCache final {
public:
  UploadCache(SDL_GPUDevice *device, std::uint64_t epoch, UploadCounters &counters,
              ResourceStats *budget = nullptr);
  ~UploadCache();
  UploadCache(const UploadCache &) = delete;
  UploadCache &operator=(const UploadCache &) = delete;
  enum class Retention { streaming, frozen };
  UploadResult get(const ImageKey &key, PixelRows rows, Retention=Retention::streaming);
  UploadResult get(const FrozenDraw &draw, PixelEncoding encoding=PixelEncoding::native_argb_word,
                   Retention=Retention::streaming);
  bool drain(); // Wait on actual upload fences at the operation boundary only.
  void poll();
  void abandon();
  void evict_idle();
  void evict_idle(const std::vector<FrozenDraw> &preserve);
  UploadResult lookup(const FrozenDraw &draw, PixelEncoding encoding=PixelEncoding::native_argb_word);
  struct Estimate { std::uint64_t bytes = 0; const char *reason = "none"; };
  Estimate estimate(const std::vector<FrozenDraw> &draws);
  bool capacity(unsigned additions) const {return additions<=256 && entries_.size()<=256-additions;}
#ifdef FREEJ_GPU_TESTING
  void hold_completions_for_test(bool hold) { hold_completions_=hold; }
#endif
private:
  struct Entry;
  struct Nv12Pipeline;
  using Entries=std::vector<std::shared_ptr<Entry>>;
  Entries::iterator reusable_rgba(const ImageKey&,const std::vector<Entry*> &claimed,bool allow_frozen);
  std::shared_ptr<Nv12Pipeline> nv12_pipeline_;
  UploadResult get_nv12(const FrozenDraw &draw);
  SDL_GPUDevice *device_;
  std::uint64_t epoch_;
  UploadCounters &counters_;
  ResourceStats *budget_;
  Entries entries_;
#ifdef FREEJ_GPU_TESTING
  bool hold_completions_=false;
#endif
};

}
