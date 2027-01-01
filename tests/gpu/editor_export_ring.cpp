// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpu/editor_export.h"
#include <iostream>

namespace {
using namespace freej_gpu;
using namespace freej_engine;
using freej_edit::SequencePreview;

constexpr unsigned side=32;
constexpr std::uint64_t one_picture=side*side*4*3;

void require(bool ok,const char *reason) {
  if (!ok) throw std::runtime_error(reason);
}

CompositionLease picture(int n) {
  auto tick=std::make_shared<CompletedComposition>();
  tick->request={1,1,n,n*1600,(n+1)*1600,Rational(n,30),Rational(n+1,30)};
  auto preview=std::make_shared<SequencePreview>();
  preview->request=tick->request;
  preview->width=preview->height=side;
  preview->transparent=n%2;
  auto prepared=std::make_shared<PreparedPicture>();
  prepared->request=tick->request;
  prepared->kind="freej-editor-sequence";
  prepared->payload=std::move(preview);
  tick->prepared_views.push_back(std::move(prepared));
  return tick;
}

bool settle(EditorExport &exporter,const CompositionLease &expected) {
  std::vector<unsigned char> pixels;
  const auto tick=exporter.receive(pixels);
  if (tick!=expected || pixels.size()!=side*side*4) return false;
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

void ordered(unsigned depth) {
  EditorExport exporter(one_picture*depth,depth);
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
  require(stats.inflight==depth && stats.submitted==depth && stats.peak_bytes==one_picture*depth,
          "stalled consumer did not keep a bounded set of charged submissions");
  for (unsigned i=1;i<depth;++i)
    require(completes(owner,exporter.token_for_test(i)),"later fence did not finish with oldest completion held");
  require(query(owner,exporter.token_for_test(0))==ResourcePool::Completion::pending,
          "oldest completion gate not active");
  std::vector<unsigned char> untouched{123};
  require(!exporter.receive(untouched,false) && untouched==std::vector<unsigned char>{123},
          "out-of-order completion reached the consumer");
  hold.release();
  for (const auto &tick:expected) require(settle(exporter,tick),"FIFO tick or staging pixels changed");
  require(exporter.submit(tail) && settle(exporter,tail),"one-frame tail was lost");
  require(!exporter.receive(untouched,false),"duplicate tail");
  const auto final=owner.resource_stats();
  require(final.inflight==0 && final.fences==final.fence_releases && final.peak_inflight==depth,
          "final drain retained submissions");
  require(final.drains==0,"export waited on the entire device pool");
  std::cout<<"depth="<<depth<<" submitted="<<final.submitted<<" remaining="<<final.inflight<<'\n';
}

void budget_pressure() {
  EditorExport exporter(one_picture,3);
  auto first=picture(0),next=picture(1);
  require(exporter.submit(first),"one-slot budget rejected the first picture");
  require(!exporter.submit(next) && !exporter.can_submit(),"pressure failed to reduce the queue depth");
  require(settle(exporter,first) && exporter.submit(next) && settle(exporter,next),"single-slot retry lost a tick");
  const auto stats=exporter.stats();
  require(stats && stats->peak_bytes==one_picture && stats->peak_in_flight==1 && stats->admission_stalls==1,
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

void cancellation_and_loss() {
  {
    EditorExport exporter(one_picture*3,3);
    auto head=picture(0);
    std::weak_ptr<const CompletedComposition> lease=head;
    require(exporter.submit(head),"cancellation fixture head");
    head.reset();
    HeldFrame hold(exporter.owner_for_test(),exporter.token_for_test(0));
    require(exporter.submit(picture(1)),"cancellation fixture later picture");
    int checks=0;
    std::vector<unsigned char> untouched{123};
    expect_error("interrupted",[&] { exporter.receive(untouched,true,[&] { return ++checks==3; }); });
    require(exporter.stats()->completion_stalls==1 && !exporter.can_submit() &&
            untouched==std::vector<unsigned char>{123},"cancelled head was delivered or admitted more work");
    hold.release();
    check_closed(exporter,lease);
  }
  {
    EditorExport exporter(one_picture*3,3);
    auto head=picture(0);
    std::weak_ptr<const CompletedComposition> lease=head;
    require(exporter.submit(head),"loss fixture first submission");
    head.reset();
    const auto stale=exporter.token_for_test(0);
    auto &owner=exporter.owner_for_test();
    HeldFrame hold(owner,stale);
    require(exporter.submit(picture(1)),"loss fixture later submission");
    hold.release();
    owner.operate(owner.generation(),[&](auto *) { owner.resources(owner.generation()).fail_wait_for_test(); });
    std::vector<unsigned char> untouched{123};
    expect_error("output_error",[&] { exporter.receive(untouched); });
    require(untouched==std::vector<unsigned char>{123},"lost device published a picture");
    check_closed(exporter,lease);
    owner.start(Mode::vulkan);
    require(owner.state()==DeviceState::ready && owner.generation()!=stale.epoch,"replacement epoch fixture");
    require(query(owner,stale)==ResourcePool::Completion::failed,"old device token accepted by new epoch");
    expect_error("output_error",[&] { exporter.submit(picture(0)); });
  }
  {
    EditorExport exporter(one_picture*3,3);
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
    EditorExport exporter(one_picture*3,3);
    auto first=picture(0),last=picture(1);
    std::weak_ptr<const CompletedComposition> lease=last;
    require(exporter.submit(first) && exporter.submit(last) && settle(exporter,first),"final readback fixture");
    last.reset();
    auto &owner=exporter.owner_for_test();
    owner.operate(owner.generation(),[&](auto *) { owner.resources(owner.generation()).throw_read_for_test(); });
    std::vector<unsigned char> untouched{123};
    bool caught=false;
    try { exporter.receive(untouched); }
    catch (const std::runtime_error &error) {
      caught=std::string_view(error.what())=="injected GPU readback exception";
    }
    require(caught && untouched==std::vector<unsigned char>{123},"failed final readback delivered a picture");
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
    for (unsigned depth:{1u,2u,3u}) ordered(depth);
    budget_pressure();
    for (unsigned attempt=0;attempt<2;++attempt) cancellation_and_loss();
    std::cout<<"settled twice after held-fence cancellation, device loss, stale epochs and final readback failure\n";
  } catch (const std::exception &error) {
    std::cerr<<error.what()<<'\n';
    return 1;
  }
}
