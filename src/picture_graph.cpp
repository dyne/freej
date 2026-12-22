#include "engine/picture_graph.h"
#include "picture_native.h"
#include <stdexcept>
namespace freej_engine {
void picture_graph_cpu(PictureGraph &graph,const char *reason) {
  std::vector<FrameLease> results;
  unsigned plugins=0,cpus=0;
  freej_edit::Json::Array steps,plan;
  for(unsigned i=0;i<graph.nodes.size();++i)plan.emplace_back(freej_edit::Json::Object{{"node",int(i)},{"id",graph.nodes[i].id},{"mode","cpu"}});
  graph.trace=freej_edit::Json::Object{{"reason",reason},{"gpuNodes",0},{"cpuNodes",0},{"pluginCalls",0},
    {"uploads",0},{"uploadBytes",0},{"downloads",0},{"downloadBytes",0},{"steps",steps}};
  auto publish=[&] {
    graph.trace=freej_edit::Json::Object{{"reason",reason},{"gpuNodes",0},{"cpuNodes",int(cpus)},
      {"pluginCalls",int(plugins)},{"uploads",0},{"uploadBytes",0},{"downloads",0},{"downloadBytes",0},{"steps",steps},{"planned",plan},{"transfersComplete",true}};
  };
  try {
    for(unsigned i=0;i<graph.nodes.size();++i) {
      const auto &node=graph.nodes[i];std::vector<FrameLease> inputs;
      for(auto index:node.inputs) {if(index>=i)throw std::runtime_error("invalid graph order");inputs.push_back(results.at(index));}
      FrameLease result=node.frame;
      if(node.kind==PictureGraphNode::plugin) {++plugins;result=graph.placements.at(i)(inputs);}
      else {++cpus;if(node.kind==PictureGraphNode::native)result=freej_picture::evaluate(node.id,node.parameters,inputs,graph.seconds);}
      if(!result || result->pixels.size()!=std::size_t(node.layout.width)*node.layout.height)throw std::runtime_error("picture graph CPU node failed");
      FrameStore store;auto frame=store.prepare(result->pixels.data(),node.layout);frame->timestamp=freej_picture::timestamp(graph.seconds);
      store.publish(std::move(frame));results.push_back(store.acquire());
      steps.emplace_back(freej_edit::Json::Object{{"node",int(i)},{"id",node.id},{"mode","cpu"}});
    }
    graph.result=results.back();publish();
  }catch(...){try{publish();}catch(...){}throw;}
}
}
