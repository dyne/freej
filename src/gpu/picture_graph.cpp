#include "picture_render.h"
#include "picture_operation.h"
#include "../picture_native.h"
#include <numeric>
#include <set>

namespace freej_gpu {
FrameToken execute_picture_graph(DeviceOwner &owner,std::uint64_t output,freej_engine::PictureGraph &graph,const std::function<bool()> &reserve_output,bool fail_after_plugin,bool fail_admission,bool fail_trace) {
  using namespace freej_engine;
  if(!DeviceOwner::is_native_thread() || owner.state()!=DeviceState::ready) {
    picture_graph_cpu(graph,"cpu-owner");return {};
  }
  const auto count=graph.nodes.size(),epoch=owner.generation();
  if(!count)throw std::runtime_error("invalid graph size");
  if(count>256){picture_graph_cpu(graph,"gpu-graph-node-limit");return {};}
  std::vector<unsigned> groups(count),sizes(count);std::iota(groups.begin(),groups.end(),0);
  auto root=[&](unsigned n){while(groups[n]!=n)n=groups[n];return n;};
  for(unsigned i=0;i<count;++i)for(auto input:graph.nodes[i].inputs) {
    if(input>=i)throw std::runtime_error("invalid graph order");
    if(graph.nodes[i].kind==PictureGraphNode::native && graph.nodes[input].kind==PictureGraphNode::native)
      groups[root(i)]=root(input);
  }
  for(unsigned i=0;i<count;++i)if(graph.nodes[i].kind==PictureGraphNode::native)++sizes[root(i)];
  std::vector<bool> eligible(count,true),gpu(count),download(count);
  unsigned native_count=0;bool effects_disabled=false;
  for(unsigned i=0;i<count;++i)if(graph.nodes[i].kind==PictureGraphNode::native) {
    ++native_count;
    if(!FREEJ_NATIVE_GPU_EFFECTS && !std::holds_alternative<TransitionPlan>(graph.nodes[i].plan)) {
      eligible[root(i)]=false;effects_disabled=true;
    }
  }
  for(unsigned i=0;i<count;++i)gpu[i]=graph.nodes[i].kind==PictureGraphNode::native && eligible[root(i)] &&
    (sizes[root(i)]>=2 || (graph.render && root(i)==root(count-1)));
  for(unsigned i=0;i<count;++i)for(auto input:graph.nodes[i].inputs)if(gpu[input] && !gpu[i])download[input]=true;
  if(!graph.render && gpu.back())download.back()=true;
  std::uint64_t upload_budget=0;std::set<unsigned> uploads;
  unsigned planned=0;
  for(unsigned i=0;i<count;++i)if(gpu[i]) {
    ++planned;const auto &node=graph.nodes[i];
    for(auto input:node.inputs)if(!gpu[input])uploads.insert(input);
  }
  for(auto input:uploads)upload_budget+=std::uint64_t(graph.nodes[input].layout.width)*graph.nodes[input].layout.height*8;
  if(!planned){picture_graph_cpu(graph,!native_count?"cpu-only-graph":effects_disabled?"gpu-effects-disabled":"cpu-next-consumer");return {};}
  std::vector<FrameToken> tokens(count);
  const auto cleanup=[&](bool keep_root) {
    picture_operation(owner,epoch,[&](auto*){
      auto &pool=owner.resources(epoch);
      for(unsigned i=0;i<count;++i)if(tokens[i] && !(keep_root && i==count-1)) {
        if(!pool.cancel(tokens[i]))pool.release(tokens[i]);
      }
    });
  };
  struct Cleanup {
    decltype(cleanup) &work;bool keep=false;
    ~Cleanup(){try{work(keep);}catch(...){}}
  } guard{cleanup};
  const char *admission="none";
  {
    if(graph.render && gpu.back() && reserve_output && !reserve_output()) {
      picture_graph_cpu(graph,"output-busy");return {};
    }
    picture_operation(owner,epoch,[&](auto*) {
      auto &pool=owner.resources(epoch);
      pool.trim_graph(output,planned);
      for(unsigned i=0;i<count;++i)if(gpu[i]) {
        const auto &node=graph.nodes[i];auto *spatial=std::get_if<SpatialPlan>(&node.plan);
        auto result=pool.begin(output,node.layout.width,node.layout.height,download[i],{},spatial && spatial->input.radius,512);
        tokens[i]=result.token;if(!result.token){admission=result.reason;break;}
      }
      if(fail_admission)throw std::runtime_error("injected graph admission exception");
      if(std::string(admission)=="none" && !pool.graph_upload_budget(upload_budget,uploads.size()))admission="graph-upload-budget";
    });
  }
  if(std::string(admission)!="none") {
    cleanup(false);for(auto &token:tokens)token={};picture_operation(owner,epoch,[&](auto*){owner.resources(epoch).trim_graph(output,0);});
    picture_graph_cpu(graph,admission);return {};
  }
  std::uint64_t before_upload=0,before_download=0,before_upload_bytes=0,before_download_bytes=0;
  picture_operation(owner,epoch,[&](auto*){
    const auto &pool=owner.resources(epoch);before_upload=pool.uploads().upload_record.calls;
    before_upload_bytes=pool.uploads().upload_bytes;before_download=pool.stats().downloads;before_download_bytes=pool.stats().download_bytes;
  });
  std::vector<FrameLease> frames(count);unsigned plugins=0,natives=0,cpus=0,draws=0;
  freej_edit::Json::Array steps,plan;
  unsigned current=0;
  for(unsigned i=0;i<count;++i)plan.emplace_back(freej_edit::Json::Object{{"node",int(i)},{"id",graph.nodes[i].id},{"mode",gpu[i]?"gpu":"cpu"}});
  auto trace=[&](const char *reason) {
    std::uint64_t up=0,down=0,ub=0,db=0;
    const bool observed=picture_operation(owner,epoch,[&](auto*){const auto &pool=owner.resources(epoch);
      up=pool.uploads().upload_record.calls-before_upload;ub=pool.uploads().upload_bytes-before_upload_bytes;
      down=pool.stats().downloads-before_download;db=pool.stats().download_bytes-before_download_bytes;
    });
    graph.trace=freej_edit::Json::Object{{"reason",reason},{"gpuNodes",int(natives)},{"cpuNodes",int(cpus)},
      {"pluginCalls",int(plugins)},{"draws",int(draws)},{"uploads",std::int64_t(up)},{"uploadBytes",std::int64_t(ub)},
      {"downloads",std::int64_t(down)},{"downloadBytes",std::int64_t(db)},{"planned",plan},{"steps",steps}};
    auto &record=std::get<freej_edit::Json::Object>(graph.trace.value);
    record["transfersComplete"]=observed;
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
    for(unsigned i=0;i<count;++i) {
      current=i;
      const auto &node=graph.nodes[i];
      if(gpu[i]) {
        std::vector<GraphTextureInput> inputs;
        for(auto index:node.inputs) {
          GraphTextureInput input;if(gpu[index])input.resident=tokens[index];
          else {input.cpu.frame=frames[index];input.cpu.image={frames[index]->source_incarnation,epoch,frames[index]->generation,frames[index]->layout};}
          inputs.push_back(std::move(input));
        }
        bool submitted=std::visit([&](const auto &p){
          using P=std::decay_t<decltype(p)>;
          if constexpr(std::is_same_v<P,ColorPlan>)return encode_picture_color(owner,tokens[i],p,inputs);
          else if constexpr(std::is_same_v<P,SpatialPlan>)return encode_picture_spatial(owner,tokens[i],p,inputs);
          else return encode_picture_transition(owner,tokens[i],p,inputs);
        },node.plan);
        if(!submitted)throw std::runtime_error("picture graph GPU submission failed");
        ++natives;const auto *spatial=std::get_if<SpatialPlan>(&node.plan);draws+=spatial && spatial->input.radius?2:1;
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
      steps.emplace_back(freej_edit::Json::Object{{"node",int(i)},{"id",node.id},{"mode",gpu[i]?"gpu":"cpu"}});
    }
    if(!graph.render || !gpu.back())graph.result=materialize(count-1);
    if(fail_trace)throw std::runtime_error("injected graph trace exception");
    trace("gpu");const bool retain=graph.render && gpu.back();guard.keep=retain;return retain?tokens.back():FrameToken{};
  }catch(...){try{trace("failed-no-replay");}catch(...){}throw;}
}
}
