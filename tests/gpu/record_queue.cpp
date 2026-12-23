#include "gpu/record_sink.h"
#include <iostream>
#include <stdexcept>
using namespace freej_gpu;
#define check(b) do { if(!(b))throw std::runtime_error("record queue contract line " + std::to_string(__LINE__)); } while(false)
struct Backend final : RecordingBackend {
  bool supported=true,opened=false,closed=false,slow=true,fail=false,flush_slow=false;
  unsigned opens=0,writes=0,flushes=0;
  std::function<void()> writing,draining;
  std::vector<RecordedFrame> saved;
  bool preflight(const RecordingConfig&) override {return supported;}
  bool open() override {opened=true;++opens;return true;}
  RecordingProgress write(const RecordedFrame &f) override {
    ++writes;if(writing) {writing();check(f.image && !f.image->pixels.empty());}if(fail)return RecordingProgress::failed;
    if(slow)return RecordingProgress::pending;
    saved.push_back(f);return RecordingProgress::complete;
  }
  RecordingProgress drain() override {++flushes;if(draining)draining();return flush_slow?RecordingProgress::pending:RecordingProgress::complete;}
  void close() noexcept override {closed=true;opened=false;}
};
static RecordingConfig config() { RecordingConfig c;c.width=2;c.height=1;c.channels=2;c.sample_rate=48000;
  c.time_base_num=1;c.time_base_den=30000;c.capacity=2;c.byte_limit=40000;return c; }
static RecordingStamp stamp(int n) {RecordingStamp s;s.revision=7;s.epoch=3;s.frame=n;
  s.pts=n*1001;s.duration=1001;s.first_sample=(std::int64_t(n)*8008+4)/5;s.end_sample=(std::int64_t(n+1)*8008+4)/5;return s;}
int main() {
  int captures=0;std::weak_ptr<const freej_engine::Frame> weak;
  auto capture=[&] {++captures;auto f=std::make_shared<freej_engine::Frame>();
    f->layout={2,1,8,freej_engine::FrameFormat::rgba32};f->pixels={0xff0000ff,0xffff0000};weak=f;return f;};
  // ceil(n * 1001/30000 * 48000): adjacent rational sample boundaries,
  // alternating 1601/1602 samples without accumulated truncation drift.
  auto sound=[](int n){auto s=stamp(n);return std::vector<float>(2*(s.end_sample-s.first_sample),0.25f);};
  auto audio=sound(0);
  { RecordingSink off;check(off.submit(stamp(0),audio,capture)==RecordingSubmit::inactive);check(captures==0); }
  { auto b=std::make_shared<Backend>();b->supported=false;RecordingSink s;
    check(!s.start(config(),b));check(b->opens==0 && captures==0); }
  auto b=std::make_shared<Backend>();RecordingSink s;check(s.start(config(),b));
  check(s.submit(stamp(0),audio,capture)==RecordingSubmit::queued);
  check(s.submit(stamp(1),sound(1),capture)==RecordingSubmit::queued);
  check(s.submit(stamp(2),sound(2),capture)==RecordingSubmit::backpressure && captures==2);
  check(s.poll()==RecordingProgress::pending && s.size()==2);
  b->slow=false;check(s.poll()==RecordingProgress::pending && s.size()==1);
  check(s.submit(stamp(2),sound(2),capture)==RecordingSubmit::queued);
  b->flush_slow=true;check(s.finish()==RecordingProgress::pending);
  check(s.submit(stamp(3),audio,capture)==RecordingSubmit::inactive);
  check(s.finish()==RecordingProgress::pending);check(s.finish()==RecordingProgress::pending);
  b->flush_slow=false;check(s.finish()==RecordingProgress::complete && b->closed && s.bytes()==0);
  check(b->saved.size()==3 && b->opens==1);
  for(unsigned i=0;i<3;++i) {const auto &f=b->saved[i];check(f.id==i+1 && f.stamp.pts==i*1001);
    check(f.stamp.first_sample==stamp(i).first_sample && f.stamp.end_sample==stamp(i).end_sample && f.audio==sound(i));
    check(f.image->pixels[0]==0xff0000ff);}
  b->saved.clear();check(weak.expired());
  { auto live=std::make_shared<Backend>();RecordingSink q;auto c=config();c.live=true;check(q.start(c,live));
    check(q.submit(stamp(0),audio,capture)==RecordingSubmit::queued);
    check(q.submit(stamp(1),sound(1),capture)==RecordingSubmit::queued);int before=captures;
    check(q.submit(stamp(2),sound(2),capture)==RecordingSubmit::dropped && captures==before && q.dropped()==1);
    live->slow=false;q.poll();check(q.submit(stamp(3),sound(3),capture)==RecordingSubmit::queued);
    while(q.finish()==RecordingProgress::pending){}check(live->saved.back().id==4); }
  { auto broken=std::make_shared<Backend>();RecordingSink q;check(q.start(config(),broken));
    check(q.submit(stamp(0),audio,capture)==RecordingSubmit::queued);broken->fail=true;
    check(q.poll()==RecordingProgress::failed && q.size()==0 && q.bytes()==0 && broken->closed);
    check(!q.start(config(),broken)); }
  { auto cancel=std::make_shared<Backend>();RecordingSink q;check(q.start(config(),cancel));
    q.submit(stamp(0),audio,capture);q.cancel();check(q.size()==0 && cancel->closed && weak.expired()); }
  { auto bad=std::make_shared<Backend>();RecordingSink q;check(q.start(config(),bad));
    check(q.submit(stamp(0),audio,[]()->freej_engine::FrameLease {throw std::runtime_error("mid frame");})==RecordingSubmit::failed);
    check(q.size()==0 && q.bytes()==0 && bad->closed); }
  { auto bad=std::make_shared<Backend>();RecordingSink q;check(q.start(config(),bad));
    auto invalid=stamp(0);invalid.duration=0;int before=captures;
    check(q.submit(invalid,audio,capture)==RecordingSubmit::rejected && captures==before);
    q.submit(stamp(0),audio,capture);check(q.submit(stamp(0),audio,capture)==RecordingSubmit::rejected);
    q.cancel(); }
  { auto small=std::make_shared<Backend>();RecordingSink q;auto c=config();c.byte_limit=20000;
    check(q.start(c,small));check(q.submit(stamp(0),audio,capture)==RecordingSubmit::queued);
    int before=captures;check(q.submit(stamp(1),sound(1),capture)==RecordingSubmit::backpressure);
    check(captures==before && q.size()==1 && q.bytes()<=c.byte_limit);q.cancel(); }
  { auto longrun=std::make_shared<Backend>();longrun->slow=false;RecordingSink q;check(q.start(config(),longrun));
    for(int n=0;n<300;++n) {check(q.submit(stamp(n),sound(n),capture)==RecordingSubmit::queued);q.poll();}
    check(q.finish()==RecordingProgress::complete);
    check(longrun->saved.back().stamp.end_sample==480480);
    check(longrun->saved.back().stamp.pts+longrun->saved.back().stamp.duration==300300); }
  { auto cancelled=std::make_shared<Backend>();RecordingSink q;check(q.start(config(),cancelled));
    check(q.submit(stamp(0),audio,[&]{auto f=capture();q.cancel();return f;})==RecordingSubmit::failed);
    check(q.size()==0 && q.bytes()==0 && weak.expired() && cancelled->closed); }
  { auto cancelled=std::make_shared<Backend>();RecordingSink q;check(q.start(config(),cancelled));
    q.submit(stamp(0),audio,capture);cancelled->writing=[&]{q.cancel();check(q.poll()==RecordingProgress::pending);};
    check(q.poll()==RecordingProgress::failed && q.size()==0 && q.bytes()==0 && weak.expired() && cancelled->closed); }
  { auto cancelled=std::make_shared<Backend>();RecordingSink q;check(q.start(config(),cancelled));
    cancelled->draining=[&]{q.cancel();};check(q.finish()==RecordingProgress::failed && cancelled->closed); }
  std::cout<<"record queue: slow consumer, file retry, live drop, rational PTS/audio, drain, cancellation, retained output, inactive, failure PASS\n";
}
