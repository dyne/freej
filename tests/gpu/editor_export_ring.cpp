// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpu/editor_export.h"
#include <iostream>

namespace {
using namespace freej_gpu;
using namespace freej_engine;
using freej_edit::SequencePreview;

constexpr unsigned side=32;
constexpr std::uint64_t one_picture=side*side*4*3;
constexpr std::uint64_t one_nv12_picture=side*side*(8+3);
using Picture=freej_edit::ExportGpu::Picture;

void require(bool ok,const char *reason) {
  if (!ok) throw std::runtime_error(reason);
}

CompositionLease picture(int n,unsigned height=side) {
  auto tick=std::make_shared<CompletedComposition>();
  tick->request={1,1,n,n*1600,(n+1)*1600,Rational(n,30),Rational(n+1,30)};
  auto preview=std::make_shared<SequencePreview>();
  preview->request=tick->request;
  preview->width=side;
  preview->height=height;
  preview->transparent=n%2;
  auto prepared=std::make_shared<PreparedPicture>();
  prepared->request=tick->request;
  prepared->kind="freej-editor-sequence";
  prepared->payload=std::move(preview);
  tick->prepared_views.push_back(std::move(prepared));
  return tick;
}

bool settle(EditorExport &exporter,const CompositionLease &expected,bool nv12=false,unsigned height=side) {
  Picture result;
  const auto tick=exporter.receive(result);
  const auto &pixels=result.bytes;
  if (tick!=expected || result.nv12_stride!=(nv12 ? side : 0)) return false;
  if (nv12) {
    const auto offset=side*height;
    return pixels.size()==offset*3/2 &&
           std::all_of(pixels.cbegin(),pixels.cbegin()+offset,[](auto code){return code==16;}) &&
           std::all_of(pixels.cbegin()+offset,pixels.cend(),[](auto code){return code==128;});
  }
  if (pixels.size()!=side*height*4) return false;
  for (std::size_t i=0;i<pixels.size();++i)
    if (pixels[i]!=(i%4==3 && expected->request.frame%2==0 ? 255 : 0)) return false;
  return true;
}

ResourcePool::Completion query(DeviceOwner &owner,FrameToken token) {
  auto completion=ResourcePool::Completion::failed;
  owner.operate(owner.generation(),[&](auto *) {
    completion=owner.resources(owner.generation()).completion(token);
  });
  return completion;
}

bool completes(DeviceOwner &owner,FrameToken token) {
  const auto deadline=SDL_GetTicks()+5000;
  while (SDL_GetTicks()<deadline) {
    const auto status=query(owner,token);
    if (status!=ResourcePool::Completion::pending) return status==ResourcePool::Completion::ready;
    SDL_Delay(1);
  }
  return false;
}

class HeldFrame {
  DeviceOwner &owner_;
  FrameToken token_;
public:
  HeldFrame(DeviceOwner &owner,FrameToken token):owner_(owner),token_(token) {
    bool held=false;
    owner_.operate(token_.epoch,[&](auto *) {
      held=owner_.resources(token_.epoch).hold_frame_for_test(token_,true);
    });
    require(held,"could not hold oldest completion");
  }
  ~HeldFrame() { release(); }
  void release() {
    if (!token_) return;
    owner_.operate(token_.epoch,[&](auto *) { owner_.resources(token_.epoch).hold_frame_for_test(token_,false); });
    token_={};
  }
};

void ordered(unsigned depth,bool nv12) {
  const auto charged=nv12 ? one_nv12_picture : one_picture;
  EditorExport exporter(charged*depth,depth,nv12);
  auto &owner=exporter.owner_for_test();
  std::vector<CompositionLease> expected;
  expected.push_back(picture(0));
  require(exporter.submit(expected.front()),"could not submit first picture");
  HeldFrame hold(owner,exporter.token_for_test(0));
  for (unsigned i=1;i<depth;++i) {
    expected.push_back(picture(int(i)));
    require(exporter.submit(expected.back()),"could not overlap another submission");
  }
  auto tail=picture(int(depth));
  require(!exporter.can_submit() && !exporter.submit(tail),"slow consumer exceeded queue bound");
  const auto stats=owner.resource_stats();
  require(stats.inflight==depth && stats.submitted==depth && stats.peak_bytes==charged*depth,
          "stalled consumer did not keep a bounded set of charged submissions");
  for (unsigned i=1;i<depth;++i)
    require(completes(owner,exporter.token_for_test(i)),"later fence did not finish with oldest completion held");
  require(query(owner,exporter.token_for_test(0))==ResourcePool::Completion::pending,
          "oldest completion gate not active");
  Picture untouched{{123},4};
  require(!exporter.receive(untouched,false) && untouched.bytes==std::vector<unsigned char>{123} && untouched.nv12_stride==4,
          "out-of-order completion reached the consumer");
  hold.release();
  for (const auto &tick:expected) require(settle(exporter,tick,nv12),"FIFO tick or staging pixels changed");
  require(exporter.submit(tail) && settle(exporter,tail,nv12),"one-frame tail was lost");
  require(!exporter.receive(untouched,false),"duplicate tail");
  const auto final=owner.resource_stats();
  require(final.inflight==0 && final.fences==final.fence_releases && final.peak_inflight==depth,
          "final drain retained submissions");
  require(final.drains==0,"export waited on the entire device pool");
  const auto amount=(depth+1)*side*side*(nv12 ? 3 : 8)/2;
  require(final.nv12_downloads==(nv12 ? depth+1 : 0) && final.download_bytes==amount &&
          exporter.stats()->copied_bytes==amount,"readback accounting omitted or duplicated bytes");
  std::cout<<"nv12="<<nv12<<" depth="<<depth<<" submitted="<<final.submitted<<" remaining="<<final.inflight<<'\n';
}

void budget_pressure(bool nv12) {
  const auto charged=nv12 ? one_nv12_picture : one_picture;
  EditorExport exporter(charged,3,nv12);
  auto first=picture(0),next=picture(1);
  require(exporter.submit(first),"one-slot budget rejected the first picture");
  require(!exporter.submit(next) && !exporter.can_submit(),"pressure failed to reduce the queue depth");
  require(settle(exporter,first,nv12) && exporter.submit(next) && settle(exporter,next,nv12),"single-slot retry lost a tick");
  const auto stats=exporter.stats();
  require(stats && stats->peak_bytes==charged && stats->peak_in_flight==1 && stats->admission_stalls==1,
          "single-slot route exceeded its budget");
}

template<class Work>
void expect_error(const char *code,Work work) {
  try { work(); }
  catch (const freej_edit::Error &error) {
    require(error.code==code,"incorrect export failure");
    return;
  }
  throw std::runtime_error("expected export failure was absent");
}

void check_closed(EditorExport &exporter,std::weak_ptr<const CompletedComposition> &lease) {
  exporter.close_for_test();
  const auto stats=exporter.owner_for_test().resource_stats();
  require(!exporter.can_submit() && stats.inflight==0 && stats.bytes==0 && stats.fences==stats.fence_releases &&
          lease.expired(),"failed session retained GPU work or a composition lease");
}

void cancellation_and_loss(bool nv12) {
  {
    EditorExport exporter(one_picture*3,3,nv12);
    auto head=picture(0);
    std::weak_ptr<const CompletedComposition> lease=head;
    auto &owner=exporter.owner_for_test();
    const auto epoch=owner.generation();
    owner.operate(epoch,[&](auto *) { owner.resources(epoch).fail_submit_for_test(); });
    expect_error("output_error",[&] { exporter.submit(head); });
    head.reset();
    Picture untouched{{123},4};
    require(!exporter.receive(untouched,false) && untouched.bytes==std::vector<unsigned char>{123} &&
            untouched.nv12_stride==4 && exporter.stats()->copied_bytes==0,
            "submission without a fence reached the encoder handoff");
    check_closed(exporter,lease);
  }
  {
    EditorExport exporter(one_picture*3,3,nv12);
    auto head=picture(0);
    std::weak_ptr<const CompletedComposition> lease=head;
    require(exporter.submit(head),"cancellation fixture head");
    head.reset();
    HeldFrame hold(exporter.owner_for_test(),exporter.token_for_test(0));
    require(exporter.submit(picture(1)),"cancellation fixture later picture");
    int checks=0;
    Picture untouched{{123},0};
    expect_error("interrupted",[&] { exporter.receive(untouched,true,[&] { return ++checks==3; }); });
    require(exporter.stats()->completion_stalls==1 && !exporter.can_submit() &&
            untouched.bytes==std::vector<unsigned char>{123},"cancelled head was delivered or admitted more work");
    hold.release();
    check_closed(exporter,lease);
  }
  {
    EditorExport exporter(one_picture*3,3,nv12);
    auto first=picture(0);
    Picture published;
    require(exporter.submit(first) && exporter.receive(published)==first,"loss fixture initial handoff");
    const auto copied=std::uint64_t(side)*side*(nv12 ? 3 : 8)/2;
    require(published.bytes.size()==copied && published.nv12_stride==(nv12 ? side : 0) &&
            exporter.stats()->copied_bytes==copied,"initial handoff has incorrect transfer totals");
    const auto saved=published.bytes;
    auto head=picture(1);
    std::weak_ptr<const CompletedComposition> lease=head;
    require(exporter.submit(head),"loss fixture first submission");
    head.reset();
    const auto stale=exporter.token_for_test(0);
    auto &owner=exporter.owner_for_test();
    HeldFrame hold(owner,stale);
    require(exporter.submit(picture(2)),"loss fixture later submission");
    hold.release();
    owner.operate(owner.generation(),[&](auto *) { owner.resources(owner.generation()).fail_wait_for_test(); });
    Picture untouched{{123},4};
    expect_error("output_error",[&] { exporter.receive(untouched); });
    require(untouched.bytes==std::vector<unsigned char>{123} && untouched.nv12_stride==4 &&
            exporter.stats()->copied_bytes==copied,"lost device changed the handoff or the copy total");
    check_closed(exporter,lease);
    owner.start(Mode::vulkan);
    require(owner.state()==DeviceState::ready && owner.generation()!=stale.epoch,"replacement epoch fixture");
    require(query(owner,stale)==ResourcePool::Completion::failed,"old device token accepted by new epoch");
    expect_error("output_error",[&] { exporter.submit(picture(0)); });
    require(published.bytes==saved && published.nv12_stride==(nv12 ? side : 0),
            "device replacement changed the already delivered host picture");
    std::cout<<"reset nv12="<<nv12<<" published_bytes="<<copied
             <<" fences_remaining="<<owner.resource_stats().fences-owner.resource_stats().fence_releases<<'\n';
  }
  {
    EditorExport exporter(one_picture*3,3,nv12);
    auto head=picture(0);
    std::weak_ptr<const CompletedComposition> lease=head;
    require(exporter.submit(head),"timeline epoch fixture");
    head.reset();
    auto stale=std::make_shared<CompletedComposition>(*picture(1));
    ++stale->request.epoch;
    expect_error("output_error",[&] { exporter.submit(stale); });
    check_closed(exporter,lease);
  }
  {
    EditorExport exporter(one_picture*3,3,nv12);
    auto first=picture(0),last=picture(1);
    std::weak_ptr<const CompletedComposition> lease=last;
    require(exporter.submit(first) && exporter.submit(last) && settle(exporter,first,nv12),"final readback fixture");
    last.reset();
    auto &owner=exporter.owner_for_test();
    owner.operate(owner.generation(),[&](auto *) { owner.resources(owner.generation()).throw_read_for_test(); });
    Picture untouched{{123},0};
    bool caught=false;
    try { exporter.receive(untouched); }
    catch (const std::runtime_error &error) {
      caught=std::string_view(error.what())=="injected GPU readback exception";
    }
    require(caught && untouched.bytes==std::vector<unsigned char>{123},"failed final readback delivered a picture");
    check_closed(exporter,lease);
  }
}
}

int main() {
  try {
    {
      DeviceOwner probe;
      const auto observed=probe.start(Mode::vulkan);
      if (observed.state==ProbeState::no_device || observed.state==ProbeState::missing_loader) return 77;
      require(probe.state()==DeviceState::ready,"Vulkan export ring probe failed");
    }
    for (bool nv12:{false,true}) {
      for (unsigned depth:{1u,2u,3u}) ordered(depth,nv12);
      budget_pressure(nv12);
      cancellation_and_loss(nv12);
    }
    EditorExport small(one_picture,1,true);
    auto short_picture=picture(0,8);
    require(small.submit(short_picture) && settle(small,short_picture,false,8) && !small.stats()->nv12_frames,
            "unsupported chroma geometry did not retain RGBA readback");
    std::cout<<"RGBA and NV12 settled after held-fence cancellation, device loss, stale epochs and final readback failure\n";
  } catch (const std::exception &error) {
    std::cerr<<error.what()<<'\n';
    return 1;
  }
}
