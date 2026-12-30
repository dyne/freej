#include "picture_render.h"
#include "fusion_gpu.h"
#include "picture_operation.h"
#include "../engine/portable_graph.h"
#include "../picture_native.h"
#include <cstdlib>
#include <string_view>

namespace freej_gpu {
FrameToken execute_picture_graph(DeviceOwner &owner,std::uint64_t output,freej_engine::PictureGraph &graph,const std::function<bool()> &reserve_output,bool fail_after_plugin,bool fail_admission,bool fail_trace) {
  using namespace freej_engine;
  if(!DeviceOwner::is_native_thread() || owner.state()!=DeviceState::ready) {
    picture_graph_cpu(graph,"cpu-owner");return {};
  }
  const auto count=graph.nodes.size(),epoch=owner.generation();
  constexpr freej_ops::GraphCapacity capacity{256};
  if(!count)throw std::runtime_error("invalid graph size");
  if(count>capacity.nodes){picture_graph_cpu(graph,"gpu-graph-node-limit");return {};}
  std::vector<freej_ops::GraphNode> nodes;
  nodes.reserve(count);
  for(unsigned i=0;i<count;++i) {
    const auto &node=graph.nodes[i];
    using Kind=freej_ops::GraphKind;
    auto kind=Kind::cpu;
    if(node.kind==PictureGraphNode::native)
      kind=FREEJ_NATIVE_GPU_EFFECTS || std::holds_alternative<TransitionPlan>(node.plan)
          ? Kind::supported : Kind::unsupported;
    else if(FREEJ_NATIVE_GPU_EFFECTS && !graph.prepare_audited.empty() && graph.prepare_audited[i])
      kind=Kind::supported;
    std::uint64_t bytes=0;
    if(!freej_ops::image_bytes(node.layout.width,node.layout.height,UINT64_MAX,bytes))
      throw std::runtime_error("invalid graph extent");
    const auto *spatial=std::get_if<SpatialPlan>(&node.plan);
    nodes.push_back({node.inputs,bytes,kind,freej_ops::Observation::none,spatial && spatial->needs_scratch()});
  }
  const auto schedule=freej_ops::plan_graph(nodes,graph.render,capacity);
  using Status=freej_ops::GraphStatus;
  if(schedule.status!=Status::gpu) {
    const char *reason=nullptr;
    switch(schedule.status) {
      case Status::no_native: reason="cpu-only-graph";break;
      case Status::unsupported: reason="gpu-effects-disabled";break;
      case Status::next_consumer_cpu: reason="cpu-next-consumer";break;
      case Status::capacity:
      case Status::size_overflow: reason="graph-upload-budget";break;
      default: throw std::runtime_error("invalid graph order");
    }
    picture_graph_cpu(graph,reason);return {};
  }
  const auto &scheduled=schedule.steps;
  const auto *force_unfused=std::getenv("FREEJ_GPU_DISABLE_FUSION");
  const bool fuse=!(force_unfused && std::string_view(force_unfused)=="1");
  std::vector<unsigned> color_runs(count,1);
  const auto eligible=[&](unsigned i) {
    const auto &node=graph.nodes[i];
    const auto *color=std::get_if<ColorPlan>(&node.plan);
    return scheduled[i].gpu && node.inputs.size()==1 && color && color_run_eligible(color->input.kind);
  };
  if(fuse)for(unsigned first=0;first<count;) {
    unsigned length=1;
    if(eligible(first)) {
      // Only consecutive nodes can join, so submission never crosses another
      // operation or changes when an observable output becomes available.
      while(length<color_run_limit && first+length<count) {
        const auto previous=first+length-1,next=previous+1;
        if(scheduled[previous].materialize || scheduled[previous].uses!=1 ||
           !eligible(next) || graph.nodes[next].inputs.front()!=previous)break;
        ++length;
      }
      color_runs[first]=length;
    }
    first+=length;
  }
  struct Target {
    unsigned width,height,last_use;
    bool scratch,download;
    FrameToken token{};
    bool submitted=false;
  };
  std::vector<Target> targets;
  std::vector<unsigned> target_for(count);
  std::uint64_t target_bytes=0;
  for(unsigned first=0;first<count;first+=color_runs[first])if(scheduled[first].gpu) {
    const auto last=first+color_runs[first]-1;
    const auto &layout=graph.nodes[last].layout;
    const bool scratch=nodes[last].scratch,download=scheduled[last].materialize;
    unsigned target=0;
    for(;target<targets.size();++target) {
      const auto &available=targets[target];
      if(available.last_use<first && available.width==layout.width && available.height==layout.height &&
         available.scratch==scratch && available.download==download)break;
    }
    if(target==targets.size()) {
      targets.push_back({layout.width,layout.height,scheduled[last].last_use,scratch,download});
      target_bytes+=nodes[last].bytes*(1+scratch+download);
    }else targets[target].last_use=scheduled[last].last_use;
    target_for[last]=target;
  }
  std::vector<FrameToken> tokens(count);
  std::vector<FrozenDraw> immutable_sources(count);
  bool prepared_uploads=false;
  auto upload_bytes=schedule.upload_bytes*capacity.upload_copies;
  auto uploads=schedule.uploads;
  for(unsigned i=0;i<count;++i)if(scheduled[i].upload && graph.nodes[i].kind==PictureGraphNode::source) {
    const auto &frame=graph.nodes[i].frame;
    if(!frame || !frame->source_incarnation || !frame->generation || frame->planes ||
       frame->layout.format!=FrameFormat::bgra32)continue;
    immutable_sources[i].frame=frame;
    immutable_sources[i].image={frame->source_incarnation,epoch,frame->generation,frame->layout};
    upload_bytes-=nodes[i].bytes*capacity.upload_copies;
    --uploads;
  }
  const auto cleanup=[&](bool keep_root) {
    picture_operation(owner,epoch,[&](auto*){
      auto &pool=owner.resources(epoch);
      for(unsigned i=0;i<targets.size();++i)if(targets[i].token && !(keep_root && i==target_for.back())) {
        if(!pool.cancel(targets[i].token))pool.release(targets[i].token);
      }
      if(prepared_uploads)pool.release_graph_uploads(output);
    });
  };
  struct Cleanup {
    decltype(cleanup) &work;bool keep=false;
    ~Cleanup(){try{work(keep);}catch(...){}}
  } guard{cleanup};
  const char *admission="none";
  std::uint64_t before_upload=0,before_download=0,before_upload_bytes=0,before_download_bytes=0;
  {
    if(graph.render && scheduled.back().gpu && reserve_output && !reserve_output()) {
      picture_graph_cpu(graph,"output-busy");return {};
    }
    picture_operation(owner,epoch,[&](auto*) {
      auto &pool=owner.resources(epoch);
      before_upload=pool.uploads().upload_record.calls;before_upload_bytes=pool.uploads().upload_bytes;
      before_download=pool.stats().downloads;before_download_bytes=pool.stats().download_bytes;
      pool.trim_graph(output,targets.size());
      for(auto &target:targets) {
        auto result=pool.begin(output,target.width,target.height,target.download,{},target.scratch,512);
        target.token=result.token;if(!result.token){admission=result.reason;break;}
      }
      if(fail_admission)throw std::runtime_error("injected graph admission exception");
      if(std::string(admission)=="none") {
        prepared_uploads=pool.prepare_graph_uploads(output,immutable_sources,upload_bytes,uploads);
        if(!prepared_uploads)admission="graph-upload-budget";
      }
    });
  }
  if(std::string(admission)!="none") {
    cleanup(false);for(auto &target:targets)target.token={};picture_operation(owner,epoch,[&](auto*){owner.resources(epoch).trim_graph(output,0);});
    picture_graph_cpu(graph,admission);return {};
  }
  std::vector<FrameLease> frames(count);unsigned plugins=0,natives=0,cpus=0,draws=0;
  freej_edit::Json::Array steps,plan;
  unsigned current=0;
  for(unsigned i=0;i<count;++i)plan.emplace_back(freej_edit::Json::Object{{"node",int(i)},{"id",graph.nodes[i].id},{"mode",scheduled[i].gpu?"gpu":"cpu"}});
  auto trace=[&](const char *reason) {
    std::uint64_t up=0,down=0,ub=0,db=0,resident=0,peak=0;
    const bool observed=picture_operation(owner,epoch,[&](auto*){const auto &pool=owner.resources(epoch);
      up=pool.uploads().upload_record.calls-before_upload;ub=pool.uploads().upload_bytes-before_upload_bytes;
      down=pool.stats().downloads-before_download;db=pool.stats().download_bytes-before_download_bytes;
      resident=pool.stats().bytes;peak=pool.stats().peak_bytes;
    });
    graph.trace=freej_edit::Json::Object{{"reason",reason},{"gpuNodes",int(natives)},{"cpuNodes",int(cpus)},
      {"pluginCalls",int(plugins)},{"draws",int(draws)},{"targetSlots",int(targets.size())},{"targetBytes",std::int64_t(target_bytes)},
      {"uploads",std::int64_t(up)},{"uploadBytes",std::int64_t(ub)},
      {"downloads",std::int64_t(down)},{"downloadBytes",std::int64_t(db)},{"planned",plan},{"steps",steps}};
    auto &record=std::get<freej_edit::Json::Object>(graph.trace.value);
    record["transfersComplete"]=observed;
    record["residentBytes"]=observed?freej_edit::Json(std::int64_t(resident)):freej_edit::Json(nullptr);
    record["peakResidentBytes"]=observed?freej_edit::Json(std::int64_t(peak)):freej_edit::Json(nullptr);
    if(!observed)for(const auto *key:{"uploads","uploadBytes","downloads","downloadBytes"})record[key]=nullptr;
    if(std::string(reason)=="failed-no-replay") {record["failedNode"]=int(current);record["failedId"]=graph.nodes.at(current).id;}
  };
  auto materialize=[&](unsigned i) {
    if(frames[i])return frames[i];
    std::vector<unsigned char> data;bool ok=false;
    picture_operation(owner,epoch,[&](auto*){ok=owner.resources(epoch).materialize(tokens[i],data);});
    if(!ok)throw std::runtime_error("picture graph materialization failed");
    std::vector<std::uint32_t> pixels(data.size()/4);
    for(std::size_t n=0;n<pixels.size();++n)pixels[n]=(std::uint32_t(data[n*4+3])<<24)|(std::uint32_t(data[n*4])<<16)|(std::uint32_t(data[n*4+1])<<8)|data[n*4+2];
    FrameStore store;auto frame=store.prepare(pixels.data(),graph.nodes[i].layout);frame->timestamp=freej_picture::clock(graph.seconds);
    store.publish(std::move(frame));frames[i]=store.acquire();return frames[i];
  };
  try {
    for(unsigned i=0;i<count;i+=color_runs[i]) {
      current=i;
      const auto &node=graph.nodes[i];
      if(scheduled[i].gpu) {
        if(node.kind==PictureGraphNode::plugin)graph.prepare_audited[i]();
        std::vector<GraphTextureInput> inputs;
        for(auto index:node.inputs) {
          GraphTextureInput input;if(scheduled[index].gpu)input.resident=tokens[index];
          else if(immutable_sources[index].frame)input.prepared=index+1;
          else {input.cpu.frame=frames[index];input.cpu.image={frames[index]->source_incarnation,epoch,frames[index]->generation,frames[index]->layout};}
          inputs.push_back(std::move(input));
        }
        const auto length=color_runs[i];
        const auto last=i+length-1;
        auto &target=targets[target_for[last]];
        if(target.submitted) {
          FrameToken renewed;
          picture_operation(owner,epoch,[&](auto*){renewed=owner.resources(epoch).renew_graph(target.token);});
          if(!renewed)throw std::runtime_error("picture graph target reuse failed");
          target.token=renewed;
        }
        tokens[last]=target.token;
        bool submitted=false;
        if(length>1) {
          std::vector<ColorPlan> colors;
          colors.reserve(length);
          for(unsigned j=i;j<i+length;++j)colors.push_back(std::get<ColorPlan>(graph.nodes[j].plan));
          submitted=encode_picture_color_run(owner,tokens[i+length-1],colors,inputs);
        }else {
          submitted=std::visit([&](const auto &p){
            using P=std::decay_t<decltype(p)>;
            if constexpr(std::is_same_v<P,ColorPlan>)return encode_picture_color(owner,tokens[i],p,inputs);
            else if constexpr(std::is_same_v<P,SpatialPlan>)return encode_picture_spatial(owner,tokens[i],p,inputs);
            else return encode_picture_transition(owner,tokens[i],p,inputs);
          },node.plan);
        }
        if(!submitted)throw std::runtime_error("picture graph GPU submission failed");
        target.submitted=true;
        natives+=length;const auto *spatial=std::get_if<SpatialPlan>(&node.plan);draws+=spatial?spatial->passes():1;
      } else {
        std::vector<FrameLease> inputs;for(auto index:node.inputs)inputs.push_back(materialize(index));
        FrameLease result=node.frame;
        if(node.kind==PictureGraphNode::plugin){
          ++plugins;result=graph.placements[i](inputs);
#ifdef FREEJ_GPU_TESTING
          if(fail_after_plugin){picture_operation(owner,epoch,[&](auto*){owner.resources(epoch).abort_submissions_for_test(1);});fail_after_plugin=false;}
#endif
        }
        else if(node.kind==PictureGraphNode::native)result=freej_picture::evaluate(node.id,node.parameters,inputs,graph.seconds);
        if(node.kind!=PictureGraphNode::plugin)++cpus;
        if(!result || result->pixels.size()!=std::size_t(node.layout.width)*node.layout.height)throw std::runtime_error("picture graph CPU node failed");
        FrameStore store;auto frame=store.prepare(result->pixels.data(),node.layout);frame->timestamp=freej_picture::clock(graph.seconds);
        store.publish(std::move(frame));frames[i]=store.acquire();
      }
      for(unsigned j=i;j<i+color_runs[i];++j)steps.push_back(plan[j]);
    }
    if(!graph.render || !scheduled.back().gpu)graph.result=materialize(count-1);
    if(fail_trace)throw std::runtime_error("injected graph trace exception");
    trace("gpu");const bool retain=graph.render && scheduled.back().gpu;guard.keep=retain;return retain?tokens.back():FrameToken{};
  }catch(...){try{trace("failed-no-replay");}catch(...){}throw;}
}
}
