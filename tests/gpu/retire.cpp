#include "gpu/device_owner.h"
#include "gpu/resources.h"
#include "editor/json.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

using namespace freej_gpu;
using freej_edit::Json;
namespace {
void require(bool ok,const char *why) { if (!ok) throw std::runtime_error(why); }
struct Injected : std::runtime_error { Injected():std::runtime_error("injected encode exception"){} };
FrozenDraw image(std::uint64_t epoch,unsigned generation,unsigned width=17,unsigned height=9) {
  auto frame=std::make_shared<freej_engine::Frame>();
  frame->layout={width,height,std::size_t(width)*4,freej_engine::FrameFormat::rgba32};
  frame->generation=generation;frame->source_incarnation=42;
  for (unsigned y=0;y<height;++y) for (unsigned x=0;x<width;++x)
    frame->pixels.push_back(0xff000000|(((generation*17+x+y*3)&255)<<16)|(((31+x*7)&255)<<8)|((71+y*11)&255));
  FrozenDraw draw;draw.frame=frame;draw.image={42,epoch,generation,frame->layout};return draw;
}
void encode(SDL_GPUCommandBuffer *command,SDL_GPUTexture *target,const std::vector<SDL_GPUTexture*> &sources,unsigned w,unsigned h) {
  require(sources.size()==1,"source binding");
  auto *copy=SDL_BeginGPUCopyPass(command);require(copy,"copy pass");
  const SDL_GPUTextureLocation from{sources[0],0,0,0,0,0},to{target,0,0,0,0,0};
  SDL_CopyGPUTextureToTexture(copy,&from,&to,w,h,1,false);SDL_EndGPUCopyPass(copy);
}
FrameToken queue(ResourcePool &pool,std::uint64_t output,const FrozenDraw &draw,bool download=true) {
  const auto admission=pool.begin(output,draw.image.layout.width,draw.image.layout.height,download,{draw});
  require(bool(admission.token),admission.reason);
  require(pool.submit(admission.token,[&](auto *command,auto *target,const auto &sources) {
    encode(command,target,sources,draw.image.layout.width,draw.image.layout.height);
  }),"frame submit");return admission.token;
}
std::vector<unsigned char> check(ResourcePool &pool,FrameToken token,unsigned generation,unsigned w=17,unsigned h=9) {
  std::vector<unsigned char> bytes;require(pool.read(token,bytes),"completed read");
  require(bytes.size()==std::size_t(w)*h*4,"read size");
  for(unsigned y=0;y<h;++y) for(unsigned x=0;x<w;++x) {
    const unsigned char expected[]={static_cast<unsigned char>((generation*17+x+y*3)&255),
      static_cast<unsigned char>((31+x*7)&255),static_cast<unsigned char>((71+y*11)&255),255};
    for(unsigned c=0;c<4;++c) require(bytes[(y*w+x)*4+c]==expected[c],"resident generation byte mismatch");
  }
  return bytes;
}
void save(const std::filesystem::path &path,const std::vector<unsigned char> &bytes) {
  std::ofstream out(path,std::ios::binary);out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());require(bool(out),"capture write");
}
struct Hold {
  ResourcePool &pool;
  explicit Hold(ResourcePool &p):pool(p){pool.hold_completions(true);}
  ~Hold(){pool.hold_completions(false);}
};
}
int main(int argc,char **argv) {
  if(argc!=3)return 2;
  try {
    std::filesystem::path output(argv[2]);std::filesystem::create_directories(output);
    const std::string name=argv[1];DeviceOwner owner;
    auto observation=owner.start(Mode::vulkan);
    if(owner.state()!=DeviceState::ready) return observation.state==ProbeState::no_device || observation.state==ProbeState::missing_loader ? 77:1;
    auto epoch=observation.generation;
    unsigned controls=0,frames=0;
    UploadCounters uploads;
    if(name=="plateau" || name=="long") {
      std::uint64_t plateau=0;
      const unsigned total=name=="long"?10000:512;
      for(unsigned n=1;n<=total;++n) {
        require(owner.operate(epoch,[&](auto*) {
          auto &pool=owner.resources(epoch,256*1024);
          const unsigned w=name=="long"?17+n%3:17,h=name=="long"?9+n%2:9;
          const auto draw=image(epoch,n,w,h);
          const auto token=queue(pool,1,draw);
          require(pool.drain(),"loop fence wait");
          const auto bytes=check(pool,token,n,w,h);
          if(n==total) save(output/"last.rgba",bytes);
          require(pool.release(token),"loop consumer release");pool.poll();
          if(name=="long" && n%73==0) pool.detach(1);
          if(n==8)plateau=pool.stats().allocations;
          if(name=="plateau" && n>8)require(pool.stats().allocations==plateau,"changing-generation allocations did not plateau");
          uploads=pool.uploads();++frames;
        }),"cross-operation admission");
      }
      require(uploads.upload_record.calls==total,"content generations were not uploaded");++controls;
    } else {
      require(owner.operate(epoch,[&](auto*) {
        auto &pool=owner.resources(epoch,name=="budget"?16:256*1024);
        const auto draw=image(epoch,1);
        if(name=="ring") {
          Hold held(pool);
          const auto a=queue(pool,1,draw),b=queue(pool,1,draw);
          require(pool.release(a) && pool.release(b),"held release");
          require(pool.drain(),"actual held fence wait");pool.poll();
          require(pool.stats().held_signals>=2,"real completion hold precondition");
          const auto before=pool.stats().allocations;
          require(!pool.begin(1,17,9,true,{draw}).token,"pending slot recycled");
          require(pool.stats().inflight==2 && pool.stats().allocations==before,"queue-full mutation");
          pool.hold_completions(false);require(pool.drain(),"held cleanup");pool.poll();
          require(pool.stats().inflight==0,"held slots not settled");++controls;
        } else if(name=="shared") {
          const auto a=queue(pool,1,draw),a2=queue(pool,1,draw),b=queue(pool,2,draw),b2=queue(pool,2,draw);
          require(pool.stats().inflight==4,"per-output slots were limited globally");
          require(pool.drain(),"shared wait");
          require(pool.release(a),"first output release");
          const auto next=image(epoch,2);const auto c=queue(pool,1,next);
          require(pool.uploads().texture_allocations==2 && pool.uploads().transfer_allocations==2,
            "consumer-pinned source allocation recycled");
          require(pool.drain(),"new generation wait");
          save(output/"held.rgba",check(pool,b,1));save(output/"last.rgba",check(pool,c,2));
          check(pool,a2,1);check(pool,b2,1);
          require(pool.uploads().upload_record.calls==2,"shared resident upload count");
          require(pool.release(a2) && pool.release(b) && pool.release(b2) && pool.release(c),"shared releases");++controls;
        } else if(name=="mixed") {
          const auto old=image(epoch,1,1,1),fresh=image(epoch,2,1,1);
          auto prime=pool.begin(1,1,1,false,{old});require(bool(prime.token) && pool.cancel(prime.token),"prime idle image");
          require(pool.drain(),"prime source fence");
          const auto token=pool.begin(1,2,1,true,{fresh,old}).token;require(bool(token),"mixed admission");
          require(pool.uploads().texture_allocations==2,"current-frame hit recycled by earlier miss");
          require(pool.submit(token,[](auto *command,auto *target,const auto &sources) {
            auto *copy=SDL_BeginGPUCopyPass(command);require(copy,"mixed copy");
            for(unsigned x=0;x<2;++x) {
              const SDL_GPUTextureLocation from{sources[x],0,0,0,0,0},to{target,0,0,x,0,0};
              SDL_CopyGPUTextureToTexture(copy,&from,&to,1,1,1,false);
            }
            SDL_EndGPUCopyPass(copy);
          }),"mixed submit");
          require(pool.drain(),"mixed wait");std::vector<unsigned char> bytes;
          require(pool.read(token,bytes) && bytes==std::vector<unsigned char>({34,31,71,255,17,31,71,255}),"mixed image generations");
          save(output/"mixed.rgba",bytes);require(pool.release(token),"mixed release");++controls;
        } else if(name=="draw-limit") {
          const auto rejected=pool.begin(1,17,9,true,std::vector<FrozenDraw>(257,draw));
          require(!rejected.token && std::string(rejected.reason)=="draw-limit" && pool.stats().allocations==0,
            "duplicated draws escaped early bound");++controls;
        } else if(name=="source-limit") {
          std::vector<FrozenDraw> many;
          for(unsigned n=1;n<=256;++n) { auto draw=image(epoch,1,1,1);draw.image.incarnation=n;
            auto frame=std::make_shared<freej_engine::Frame>(*draw.frame);frame->source_incarnation=n;draw.frame=frame;many.push_back(std::move(draw)); }
          const auto held=pool.begin(1,1,1,true,many).token;require(bool(held),"source capacity fill");
          require(pool.submit(held,[](auto *command,auto *target,const auto &sources) {
            auto *copy=SDL_BeginGPUCopyPass(command);require(copy,"source capacity copy");
            const SDL_GPUTextureLocation from{sources.front(),0,0,0,0,0},to{target,0,0,0,0,0};
            SDL_CopyGPUTextureToTexture(copy,&from,&to,1,1,1,false);SDL_EndGPUCopyPass(copy);
          }) && pool.drain(),"source capacity submit/wait");
          auto extra=image(epoch,1,1,1);extra.image.incarnation=257;
          auto frame=std::make_shared<freej_engine::Frame>(*extra.frame);frame->source_incarnation=257;extra.frame=frame;
          const auto before=pool.stats().allocations;
          const auto rejected=pool.begin(2,1,1,true,{extra});
          require(!rejected.token && std::string(rejected.reason)=="source-limit" && pool.stats().allocations==before,
            "source metadata bound admitted partial uploads");
          check(pool,held,1,1,1);require(pool.release(held),"source capacity release");
          const auto reused=pool.begin(2,1,1,true,{extra});require(bool(reused.token) && pool.cancel(reused.token),"released source capacity unavailable");
          require(pool.uploads().texture_allocations==256,"idle source capacity not reused");++controls;
        } else if(name=="consumer") {
          const auto a=queue(pool,1,draw),b=queue(pool,1,draw);
          require(pool.drain(),"consumer wait");
          require(!pool.begin(1,17,9,true,{draw}).token,"consumer-held download recycled");
          check(pool,a,1);check(pool,b,1);
          require(pool.release(a),"consumer release");
          const auto c=pool.begin(1,17,9,true,{draw});require(bool(c.token),"released slot unavailable");
          require(pool.cancel(c.token) && pool.release(b),"consumer cleanup");++controls;
        } else if(name=="budget") {
          for(unsigned id=1;id<=40;++id) {
            const auto rejected=pool.begin(id,17,9,true,{draw});
            require(!rejected.token && std::string(rejected.reason)=="byte-budget","budget rejection");
          }
          require(pool.stats().allocations==0,"budget mutated driver");
          const auto tiny=image(epoch,1,1,1);const auto token=queue(pool,999,tiny);
          const auto allocations=pool.stats().allocations;
          const auto competing=pool.begin(1000,1,1,true,{tiny});
          require(!competing.token && std::string(competing.reason)=="byte-budget" && pool.stats().allocations==allocations,
            "different output bypassed shared budget");
          require(pool.drain(),"tiny fence");check(pool,token,1,1,1);require(pool.release(token),"tiny release");
          require(pool.stats().peak_bytes==16,"device-wide budget ledger");++controls;
        } else if(name=="allocation") {
          for(int fail=0;fail<=1;++fail) {
            pool.fail_allocation_after(fail);
            const auto rejected=pool.begin(1,17,9,true,{draw});require(!rejected.token,"allocation fault admitted");
            require(pool.stats().inflight==0,"partial allocation slot retained");
            require(pool.drain(),"partial source upload untracked");
            require(pool.stats().bytes==1224,"partial output allocation leaked");++controls;
          }
          pool.fail_allocation_after(-1);const auto token=queue(pool,1,draw);
          require(pool.drain(),"allocation recovery wait");check(pool,token,1);require(pool.release(token),"allocation recovery release");
          require(pool.uploads().upload_record.calls==1,"partial failure lost tracked upload");
        } else if(name=="callbacks") {
          for(unsigned action=0;action<4;++action) {
            auto token=pool.begin(1,17,9,true,{draw}).token;require(bool(token),"callback begin");
            FrameToken second;
            if(action==1) { second=pool.begin(1,17,9,true,{draw}).token;require(bool(second),"second recording slot"); }
            bool threw=false,submitted=false;
            try {
              submitted=pool.submit(token,[&](auto*,auto*,const auto&) {
                require(!pool.submit(token,{}),"recursive submit admitted");
                require(!pool.begin(2,17,9,true,{draw}).token,"recursive begin admitted");
                if(action==0)require(pool.cancel(token),"callback cancel");
                if(action==1)pool.detach(1);
                if(action==2)throw Injected();
                if(action==3)owner.lose();
              });
            } catch(const Injected&) { threw=true; }
            require(!submitted && (action!=2 || threw),"callback invalidation ignored");
            require(!pool.cancel(token),"callback stale token survived");++controls;
            if(action==1) {
              require(!pool.cancel(second),"detached second recording slot survived");
              const auto reused=pool.begin(1,17,9,true,{draw});
              require(bool(reused.token) && pool.cancel(reused.token),"callback detach stranded output");
            }
            if(action==3)break;
          }
        } else if(name=="detach") {
          for(unsigned n=1;n<=50;++n) {
            const auto token=queue(pool,1,image(epoch,n));
            require(pool.drain(),"detach wait");pool.detach(1);
            require(!pool.release(token),"detached token remained valid");++frames;
          }
          ++controls;
        } else if(name=="thread") {
          bool rejected=false;
          std::thread worker([&] {
            std::vector<unsigned char> bytes{17,29};
            const bool history_rejected=!pool.submit_history({}, {}, {});
            const bool materialize_rejected=!pool.materialize({},bytes);
            rejected=history_rejected && materialize_rejected && bytes==std::vector<unsigned char>{17,29} &&
              !pool.begin(1,17,9,true,{draw}).token && !pool.submit({}, {}) && !pool.release({}) && !pool.drain();
            pool.detach(1);pool.poll();
            try { pool.stats();rejected=false; } catch(const std::logic_error&) {}
          });worker.join();require(rejected && pool.stats().allocations==0,"worker accessed native resources");++controls;
        } else if(name=="submit-failure") {
          const auto token=pool.begin(1,17,9,true,{draw}).token;require(bool(token),"submit fault begin");
          pool.fail_submit_for_test();require(!pool.submit(token,[](auto*,auto*,const auto&){}),"submit failure ignored");
          require(!pool.begin(1,17,9,true,{draw}).token && !pool.release(token),"failed submission reused");++controls;
        } else if(name=="wait-failure") {
          const auto token=queue(pool,1,draw);pool.fail_wait_for_test();require(!pool.drain(),"wait failure ignored");
          require(!pool.begin(1,17,9,true,{draw}).token && !pool.release(token),"failed wait reused");++controls;
        } else if(name=="loss") {
          const auto token=queue(pool,1,draw);owner.lose();
          require(!pool.begin(1,17,9,true,{draw}).token && !pool.release(token),"lost generation accepted");++controls;
        } else throw std::runtime_error("unknown case");
        uploads=pool.uploads();
        require(!pool.held_for_test(),"completion hold not released");
      }),"owner operation");
    }
    require(owner.retire(),"retire native resources");
    const auto stats=owner.resource_stats();
    require(stats.bytes==0 && stats.inflight==0 && stats.allocations==stats.releases && stats.fences==stats.fence_releases,
      "owned handles did not retire exactly once");
    if(name=="loss" || name=="callbacks" || name=="submit-failure" || name=="wait-failure") {
      const auto stale=epoch;observation=owner.start(Mode::vulkan);epoch=observation.generation;
      require(epoch!=stale && owner.operate(epoch,[&](auto*) {
        require(!owner.resources(epoch).release({stale,1,1}),"stale epoch accepted after retry");
      }),"device retry");require(owner.retire(),"retry retire");
    }
    Json report=Json::Object{{"case",name},{"controls",int(controls)},{"frames",int(frames)},
      {"bytes",double(stats.bytes)},{"peak_bytes",double(stats.peak_bytes)},
      {"allocations",double(stats.allocations)},{"releases",double(stats.releases)},
      {"inflight",double(stats.inflight)},{"limit",double(stats.limit)},
      {"submitted",double(stats.submitted)},{"cancelled",double(stats.cancelled)},
      {"fences",double(stats.fences)},{"fence_releases",double(stats.fence_releases)},
      {"peak_inflight",double(stats.peak_inflight)},{"upload_calls",double(uploads.upload_record.calls)},
      {"held_signals",double(stats.held_signals)},{"completion_queries",double(stats.completion_queries)},
      {"upload_bytes",double(uploads.upload_bytes)},{"cache_hits",double(uploads.cache_hits)}};
    std::ofstream file(output/"result.json");file<<report.dump()<<'\n';require(bool(file),"report write");
    std::cout<<"PASS "<<name<<" controls="<<controls<<" frames="<<frames<<'\n';return 0;
  } catch(const std::exception &error) { std::cerr<<"FAIL "<<error.what()<<": "<<SDL_GetError()<<'\n';return 1; }
}
