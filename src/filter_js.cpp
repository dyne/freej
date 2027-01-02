#include <config.h>
#include "show_object_bindings.h"
#ifdef HAVE_WINDOWS
#include "windows/filter_bindings.inc"
#else
/*  FreeJ - New Freior based Filter class
 *
 *  Copyright (C) 2007-2010 Denis Roio <jaromil@dyne.org>
 *  Copyright (C) 2010    Andrea Guzzo <xant@xant.net>
 *
 * This source code is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Public License as published 
 * by the Free Software Foundation; either version 3 of the License,
 * or (at your option) any later version.
 *
 * This source code is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * Please refer to the GNU Public License for more details.
 *
 * You should have received a copy of the GNU Public License along with
 * this source code; if not, write to:
 * Free Software Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 *

$Id: $

 */


#include <callbacks_js.h>
#include <jsparser_data.h>
#include <filter.h>
#include <filter_instance.h>
#include <frei0r_freej.h>
#include <jsparser.h>
#include "editor/project.h"
#include "engine/frame_storage.h"
#include "engine/surface_lock.h"
#include "script_thread.h"
#include <js/JSON.h>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include "show_contract.h"
#include "picture_native.h"
#include "engine/picture_graph.h"
#include "engine/live_viewport.h"


DECLARE_CLASS("Filter", filter_class);

bool js_bind_filter(JSContext *cx, JS::HandleObject object, FilterInstance *instance) {
  return js_set_private(object, instance) && js_track_borrowed_object(cx, object, *instance);
}

freej_show::object_host::FilterReference freej_show::object_host::filter(
    JSContext *cx, JS::HandleValue value, bool receiver) {
  auto *instance = static_cast<FilterInstance *>(js_get_native(cx, value, &filter_class));
  if (!instance)
    JS_ReportErrorUTF8(cx, "%s", receiver ? "Method requires an instance of Filter"
                                         : "in function 'layer_add_filter': 'argument is not a Filter'");
  return instance;
}

namespace {
struct PicturePlacement {
  std::unique_ptr<FilterInstance> instance;
  unsigned width=0,height=0;
};
struct PictureOperation {
  std::string native_id;
  freej_edit::Json native_params;
  freej_edit::Effect effect;
  std::shared_ptr<PicturePlacement> placement=std::make_shared<PicturePlacement>();
  unsigned arity=0;
  bool disposed=false;
  std::weak_ptr<void> lifetime;
  std::shared_ptr<freej_engine::PictureOwner> owner=std::make_shared<freej_engine::PictureOwner>();
};
std::atomic<std::uint64_t> picture_finalized{0};
void picture_finalize(JS::GCContext *,JSObject *object) {
  ++picture_finalized;
  delete JS::GetMaybePtrFromReservedSlot<PictureOperation>(object,0);
}
const JSClassOps picture_ops={nullptr,nullptr,nullptr,nullptr,nullptr,nullptr,picture_finalize,nullptr,nullptr,nullptr};
const JSClass picture_class={"PictureOperation",JSCLASS_HAS_RESERVED_SLOTS(2)|JSCLASS_FOREGROUND_FINALIZE,&picture_ops};
using PictureFrame=freej_engine::Frame;
thread_local freej_edit::Json last_picture_trace=freej_edit::Json::Object{};

PictureOperation *operation(JS::Value value) {
  return value.isObject() && JS::GetClass(&value.toObject())==&picture_class ?
    JS::GetMaybePtrFromReservedSlot<PictureOperation>(&value.toObject(),0):nullptr;
}
[[noreturn]] void picture_error(const std::string &message) {
  throw freej_edit::Error("invalid_request","/picture",message);
}
template<class Work> bool picture_call(JSContext *cx,Work work) {
  try {return work();}
  catch(const std::bad_alloc &) {JS_ReportOutOfMemory(cx);return false;}
  catch(const std::exception &e) {JS_ReportErrorUTF8(cx,"%s",e.what());return false;}
}
bool picture_json(JSContext *cx,const freej_edit::Json &value,JS::MutableHandleValue result) {
  auto text=value.dump();
  JS::RootedString json(cx,js_new_utf8_string(cx,text.data(),text.size()));
  return json && JS_ParseJSON(cx,json,result);
}
void check_picture_input(JSContext *cx,JS::Value value) {
  if(auto *node=operation(value)) {
    if(node->disposed || node->lifetime.expired()) picture_error("disposed picture operation; create a new node to re-enter");
    return;
  }
  if(auto *layer=static_cast<Layer *>(js_get_native(cx,value,&layer_class))) {
    std::lock_guard<Layer> lock(*layer);
    if(!layer->screen || !layer->opened) picture_error("detached layer input");
    return;
  }
  if(auto *screen=static_cast<ViewPort *>(js_get_native(cx,value,&screen_class))) {
    if(!screen->initialized) picture_error("uninitialized screen input");
    return;
  }
  picture_error("expected a live layer, picture result or initialized screen");
}
// JS traversal stays on the owning thread. Native surface work runs on the host.
// One evaluation memoizes shared nodes so a temporal placement ticks only once.
unsigned picture_height(JSContext *cx,JS::HandleValue value,
    std::unordered_map<const void *,unsigned> &heights,unsigned depth=0) {
  check_picture_input(cx,value);
  auto *node=operation(value);if(!node)return 0;
  if(depth>=64)picture_error("picture graph exceeds 64 operations");
  if(auto found=heights.find(node);found!=heights.end()) {
    if(depth+found->second>64)picture_error("picture graph exceeds 64 operations");
    return found->second;
  }
  JS::RootedObject inputs(cx,&JS::GetReservedSlot(&value.toObject(),1).toObject());
  unsigned height=1;
  for(unsigned n=0;n<node->arity;++n) {
    JS::RootedValue input(cx);
    if(!JS_GetElement(cx,inputs,n,&input))throw std::runtime_error("cannot read picture input");
    height=std::max(height,1+picture_height(cx,input,heights,depth+1));
  }
  heights.emplace(node,height);return height;
}
std::shared_ptr<PictureFrame> picture_source(JSContext *cx,JS::HandleValue value) {
  check_picture_input(cx,value);
  if(operation(value))picture_error("expected a layer or screen source");
  auto out=std::make_shared<PictureFrame>();
  if(auto *layer=static_cast<Layer *>(js_get_native(cx,value,&layer_class))) {
    std::lock_guard<Layer> lock(*layer);
    auto frame=freej_engine::FrameAccess::layer(*layer);
    if(!frame) picture_error("layer has no published frame; start it and allow one source tick");
    *out=*frame;
    // Live layers use FreeJ's rchan/gchan/bchan/achan byte layout.
    auto *bytes=reinterpret_cast<unsigned char *>(out->pixels.data());
    for(size_t n=0;n<out->pixels.size();++n) {
      unsigned char bgra[]={bytes[n*4+bchan],bytes[n*4+gchan],bytes[n*4+rchan],bytes[n*4+achan]};
      std::memcpy(bytes+n*4,bgra,4);
    }
  } else {
    auto *screen=static_cast<ViewPort *>(js_get_native(cx,value,&screen_class));
    freej_engine::LiveSnapshotV1 ordinary;
    script_thread::on_host([&]{ordinary.frame=freej_engine::ordinary_picture(*screen);});
    if(ordinary.frame) {*out=*ordinary.frame;out->layout.format=freej_engine::FrameFormat::bgra32;return out;}
    script_thread::on_host([&] {
      screen->clear();
      {
        const freej_engine::SurfaceLock display(*screen);
        if(!display || !screen->get_surface()) picture_error("screen has no accessible CPU surface");
        // Some viewports inherit a no-op clear(). Start the ordinary stack
        // from blank pixels so an earlier Picture sample cannot feed back.
        auto *pixels=static_cast<unsigned char *>(screen->get_surface());
        for(unsigned y=0;y<screen->geo.h;++y)
          std::memset(pixels+y*screen->geo.bytewidth,0,size_t(screen->geo.w)*4);
      }
      screen->blit_layers(false);
      const freej_engine::SurfaceLock display(*screen);
      if(!display) picture_error("cannot lock screen input");
      out->layout={screen->geo.w,screen->geo.h,size_t(screen->geo.w)*4,freej_engine::FrameFormat::bgra32};
      out->pixels.resize(size_t(screen->geo.w)*screen->geo.h);
      auto *source=static_cast<unsigned char *>(screen->get_surface());
      auto *dest=reinterpret_cast<unsigned char *>(out->pixels.data());
      for(unsigned y=0;y<screen->geo.h;++y) for(unsigned x=0;x<screen->geo.w;++x) {
        auto *pixel=source+y*screen->geo.bytewidth+x*4;auto *target=dest+(y*screen->geo.w+x)*4;
        target[0]=pixel[bchan];target[1]=pixel[gchan];target[2]=pixel[rchan];target[3]=pixel[achan];
      }
    });
  }
  out->layout.format=freej_engine::FrameFormat::bgra32;
  return out;
}
// Freeze the entire graph and validate geometry before constructing/processing
// placements. All JS values remain rooted here; none enters the host packet.
unsigned picture_freeze(JSContext *cx,JS::HandleValue value,freej_engine::PictureGraph &graph,
    std::unordered_map<const void*,unsigned> &indices,std::vector<PictureOperation*> &owners,
    std::map<std::pair<unsigned,unsigned>,freej_engine::FrameLease> &shapes) {
  check_picture_input(cx,value);auto *node=operation(value);
  const void *key=node;if(!key)key=js_get_native(cx,value,&layer_class);if(!key)key=js_get_native(cx,value,&screen_class);
  if(auto found=indices.find(key);found!=indices.end())return found->second;
  freej_engine::PictureGraphNode frozen;
  if(node) {
    JS::RootedObject inputs(cx,&JS::GetReservedSlot(&value.toObject(),1).toObject());
    for(unsigned n=0;n<node->arity;++n) {
      JS::RootedValue input(cx);if(!JS_GetElement(cx,inputs,n,&input))picture_error("cannot read picture input");
      frozen.inputs.push_back(picture_freeze(cx,input,graph,indices,owners,shapes));
    }
    frozen.kind=node->native_id.empty()?freej_engine::PictureGraphNode::plugin:freej_engine::PictureGraphNode::native;
    frozen.id=node->native_id.empty()?node->effect.plugin:node->native_id;frozen.parameters=node->native_params;
    if(!node->arity) {
      frozen.layout={unsigned(freej_picture::number(node->native_params.at("width"),"width",1,8192)),
        unsigned(freej_picture::number(node->native_params.at("height"),"height",1,8192)),0,freej_engine::FrameFormat::rgba32};
    } else frozen.layout=graph.nodes.at(frozen.inputs[0]).layout;
    for(auto input:frozen.inputs) {
      const auto &layout=graph.nodes.at(input).layout;
      if(layout.width!=frozen.layout.width || layout.height!=frozen.layout.height)picture_error("picture inputs must have identical geometry");
    }
    if(frozen.kind==freej_engine::PictureGraphNode::plugin &&
       (frozen.layout.width<8 || frozen.layout.height<8 || frozen.layout.width>2048 || frozen.layout.height>2048 ||
        frozen.layout.width%8 || frozen.layout.height%8))picture_error("plugin construction failed; geometry must be 8..2048 and a multiple of 8");
  } else {
    auto frame=picture_source(cx,value);if(!frame)picture_error("picture source failed");
    frozen.frame=frame;frozen.layout=frame->layout;frozen.id="source";
  }
  frozen.layout.stride_bytes=std::size_t(frozen.layout.width)*4;frozen.layout.format=freej_engine::FrameFormat::rgba32;
  std::string native_id;
  if(frozen.kind==freej_engine::PictureGraphNode::native)native_id=frozen.id;
#if FREEJ_NATIVE_GPU_EFFECTS
  std::int64_t tick=0;
  if(frozen.kind==freej_engine::PictureGraphNode::plugin &&
     node->arity==1 && node->effect.parameters.empty() &&
     freej_ops::spatial_nanoseconds(graph.seconds,tick)) {
    const auto *selected=static_cast<const Freior *>(node->effect.prototype.get());
    switch(selected->audited_still_effect()) {
      case Freior::StillEffect::invert0r: native_id="native:invert";break;
      case Freior::StillEffect::sobel: native_id="native:sobel";break;
      case Freior::StillEffect::none: break;
    }
  }
#endif
  if(!native_id.empty()) {
    std::vector<freej_engine::FrameLease> inputs;
    for(auto input:frozen.inputs) {
      const auto &layout=graph.nodes.at(input).layout;const auto size=std::make_pair(layout.width,layout.height);
      auto &shape=shapes[size];if(!shape) {
        auto f=std::make_shared<PictureFrame>();f->layout=layout;f->pixels.resize(std::size_t(layout.width)*layout.height);
        f->source_incarnation=f->generation=1;shape=f;
      }
      inputs.push_back(shape);
    }
    frozen.plan=freej_picture::plan(native_id,frozen.kind==freej_engine::PictureGraphNode::native
        ? frozen.parameters : freej_edit::Json(freej_edit::Json::Object{}),inputs,graph.seconds);
  }
  unsigned index=graph.nodes.size();indices.emplace(key,index);graph.nodes.push_back(std::move(frozen));owners.push_back(node);return index;
}
freej_engine::PictureGraph picture_graph(JSContext *cx,JS::HandleValue value,double seconds) {
  freej_engine::PictureGraph graph;graph.seconds=seconds;
  std::unordered_map<const void*,unsigned> indices;std::vector<PictureOperation*> owners;
  std::map<std::pair<unsigned,unsigned>,freej_engine::FrameLease> shapes;
  picture_freeze(cx,value,graph,indices,owners,shapes);graph.placements.resize(graph.nodes.size());
  for(unsigned i=0;i<graph.nodes.size();++i) {
    const auto &frozen=graph.nodes[i];auto *node=owners[i];
    if(frozen.kind!=freej_engine::PictureGraphNode::plugin)continue;
    auto placement=node->placement;
    auto prepare=[placement,effect=node->effect,layout=frozen.layout] {
      if(!placement->instance || placement->width!=layout.width || placement->height!=layout.height) {
        placement->instance=freej_edit::effect_instance(effect,layout.width,layout.height);
        if(!placement->instance)throw std::runtime_error("plugin construction failed");
        placement->width=layout.width;placement->height=layout.height;
      }
      freej_edit::effect_parameters(effect,*placement->instance,{});
    };
    if(std::holds_alternative<freej_gpu::SpatialPlan>(frozen.plan)) {
      if(graph.prepare_audited.empty())graph.prepare_audited.resize(graph.nodes.size());
      graph.prepare_audited[i]=prepare;
    }
    graph.placements[i]=[placement,prepare=std::move(prepare),seconds,layout=frozen.layout](const std::vector<freej_engine::FrameLease> &inputs) {
      prepare();
      std::vector<Frei0rFrame> frames;for(const auto &frame:inputs)frames.push_back({frame->pixels.data(),frame->layout.width,frame->layout.height});
      auto *pixels=placement->instance->process_frames_at(seconds,frames.data(),frames.size());
      if(!pixels)throw std::runtime_error("picture plugin dispatch failed");
      freej_engine::FrameStore store;auto frame=store.prepare(pixels,layout);frame->timestamp=freej_picture::timestamp(seconds);
      store.publish(std::move(frame));return store.acquire();
    };
  }
  return graph;
}
}

JS(picture_catalog) {
  return picture_call(cx,[&] {return picture_json(cx,freej_edit::edit_capabilities(),rval);});
}
#if defined(__GNUC__)
__attribute__((visibility("hidden")))
#endif
JS(picture_trace) {return picture_call(cx,[&]{auto trace=last_picture_trace;std::get<freej_edit::Json::Object>(trace.value)["finalizedOperations"]=std::int64_t(picture_finalized.load());return picture_json(cx,trace,rval);});}
JS(picture_create) {
  JS_CHECK_ARGC(3);
  return picture_call(cx,[&] {
    std::string id,parameters;
    if(!js_get_string(cx,argv[0],id) || !js_get_string(cx,argv[1],parameters)) return false;
    if(!argv[2].isObject()) picture_error("expected explicit ordered inputs array");
    JS::RootedObject source(cx,&argv[2].toObject());bool array=false;uint32_t count=0;
    if(!JS::IsArrayObject(cx,source,&array) || !array || !JS::GetArrayLength(cx,source,&count))
      picture_error("expected explicit ordered inputs array");
    const bool native=argc>3 && argv[3].isBoolean() && argv[3].toBoolean();
    if(native ? count!=freej_picture::arity(id) : count<1 || count>3)
      picture_error("wrong arity for picture operation: "+id);
    auto node=std::make_unique<PictureOperation>();
    auto *execution=js_execution(cx);if(!execution) picture_error("picture requires an active show");
    node->lifetime=execution->picture_lifetime();node->owner->execution=node->lifetime;
    if(native) {node->native_id=id;node->native_params=freej_picture::parameters(id,freej_edit::Json::parse(parameters));}
    else node->effect=freej_edit::script_effect(id,freej_edit::Json::parse(parameters),count);
    node->arity=count;
    JS::RootedObject inputs(cx,JS::NewArrayObject(cx,count));
    if(!inputs) return false;
    for(uint32_t n=0;n<count;++n) {
      JS::RootedValue input(cx);
      if(!JS_GetElement(cx,source,n,&input)) return false;
      check_picture_input(cx,input);
      if(!JS_SetElement(cx,inputs,n,input)) return false;
    }
    JS::RootedObject result(cx,JS_NewObject(cx,&picture_class));
    if(!result) return false;
    JS::SetReservedSlot(result,0,JS::PrivateValue(node.release()));
    JS::SetReservedSlot(result,1,JS::ObjectValue(*inputs));
    rval.setObject(*result);return true;
  });
}
JS(picture_update) {
  JS_CHECK_ARGC(2);
  return picture_call(cx,[&] {
    auto *node=operation(argv[0]);
    if(!node) picture_error("expected picture operation");
    if(argv[1].isNull()) {
      node->placement=std::make_shared<PicturePlacement>();node->disposed=true;node->owner->alive=false;
      JS::SetReservedSlot(&argv[0].toObject(),1,JS::UndefinedValue());return true;
    }
    if(node->disposed) picture_error("disposed picture operation; create a new node to re-enter");
    if(argv[1].isUndefined()) {node->placement=std::make_shared<PicturePlacement>();return true;}
    std::string parameters;if(!js_get_string(cx,argv[1],parameters)) return false;
    if(!node->native_id.empty()) {
      node->native_params=freej_picture::parameters(node->native_id,freej_edit::Json::parse(parameters));return true;
    }
    auto old=node->effect.parameters;
    freej_edit::script_parameters(node->effect,freej_edit::Json::parse(parameters));
    // Omitted overrides return to descriptor defaults rather than stale values.
    for(const auto &[id,control]:old) if(!node->effect.parameters.count(id)) {node->placement=std::make_shared<PicturePlacement>();break;}
    return true;
  });
}
JS(picture_sample) {
  JS_CHECK_ARGC(2);
  return picture_call(cx,[&] {
    double seconds;if(!js_get_double(cx,argv[1],seconds)) return false;
    if(!std::isfinite(seconds) || seconds<0) picture_error("clock must be finite nonnegative seconds");
    std::unordered_map<const void *,unsigned> heights;picture_height(cx,argv[0],heights);
    std::shared_ptr<PictureFrame> frame;
    if(auto *node=operation(argv[0])) {
      auto graph=picture_graph(cx,argv[0],seconds);graph.owner=node->owner;
      graph.render=argc>2 && !argv[2].isUndefined();
      auto *screen=graph.render?static_cast<ViewPort*>(js_get_native(cx,argv[2],&screen_class)):js_get_owner(cx)->screens.selected();
      if(graph.render && (!screen || !screen->initialized))picture_error("expected initialized output screen");
      if(graph.render && (graph.nodes.back().layout.width!=screen->geo.w || graph.nodes.back().layout.height!=screen->geo.h))
        picture_error("output screen geometry differs from picture");
      if(graph.render){graph.output=freej_engine::picture_state(*screen);graph.publication=graph.output->issue();}
      try {script_thread::on_host([&] {
        if(graph.render && (graph.nodes.back().layout.width!=screen->geo.w || graph.nodes.back().layout.height!=screen->geo.h))
          picture_error("output screen geometry differs from picture");
        const bool handled=screen && freej_engine::live_viewport(*screen,freej_engine::LiveViewportOp::picture_graph,&graph);
        if(!handled) {
          freej_engine::picture_graph_cpu(graph,"cpu-owner");
          if(graph.render && freej_engine::live_viewport_attached(*screen)) {
            graph.output->queue({graph.owner,graph.result,graph.publication,graph.result->layout.width,graph.result->layout.height,false});graph.deferred=true;
          }
        }
      });}catch(...){last_picture_trace=std::move(graph.trace);throw;}
      last_picture_trace=std::move(graph.trace);
      if(graph.presented || graph.deferred){rval.setBoolean(true);return true;}
      if(graph.render) {
        script_thread::on_host([&]{
          if(graph.result->layout.width!=screen->geo.w || graph.result->layout.height!=screen->geo.h)
            picture_error("output screen geometry differs from picture");
          graph.output->commit({graph.owner,graph.result,graph.publication,graph.result->layout.width,graph.result->layout.height,false});
          if(graph.output->clear_legacy)graph.output->clear_legacy(*screen);
          screen->blit_layers();
        });rval.setBoolean(true);return true;
      }
      if(!graph.result)picture_error("picture graph has no CPU result");
      frame=std::make_shared<PictureFrame>(*graph.result);
    } else frame=picture_source(cx,argv[0]);
    if(!frame)return false;
    if(argc>2 && !argv[2].isUndefined()) {
      auto *screen=static_cast<ViewPort *>(js_get_native(cx,argv[2],&screen_class));
      if(!screen || !screen->initialized) picture_error("expected initialized output screen");
      auto pixels=frame->pixels;auto *bytes=reinterpret_cast<unsigned char *>(pixels.data());
      for(size_t n=0;n<pixels.size();++n) {
        unsigned char bgra[4];std::memcpy(bgra,bytes+n*4,4);
        bytes[n*4+bchan]=bgra[0];bytes[n*4+gchan]=bgra[1];bytes[n*4+rchan]=bgra[2];bytes[n*4+achan]=bgra[3];
      }
      auto *node=operation(argv[0]);
      bool ok=false;script_thread::on_host([&] {
        ok=screen->picture_frame(std::move(pixels),frame->layout.width,frame->layout.height,node,
          node ? node->lifetime:std::weak_ptr<void>{});
        if(ok) screen->blit_layers();
      });
      if(!ok) picture_error("output screen geometry differs from picture");
      rval.setBoolean(true);return true;
    }
    freej_edit::Json::Array pixels;for(auto pixel:frame->pixels) pixels.emplace_back(std::int64_t(pixel));
    return picture_json(cx,freej_edit::Json::Object{{"width",int(frame->layout.width)},
      {"height",int(frame->layout.height)},{"pixels",std::move(pixels)}},rval);
  });
}
JS(picture_clear) {
  JS_CHECK_ARGC(1);
  auto *screen=static_cast<ViewPort *>(js_get_native(cx,argv[0],&screen_class));
  if(!screen) JS_ERROR("expected initialized output screen");
  auto *node=argc>1 ? operation(argv[1]):nullptr;
  if(auto state=freej_engine::picture_state(*screen,false))state->retire(node?node->owner:nullptr);
  if(node)screen->clear_picture_frame(node);
  else screen->picture_frame({},0,0);
  return true;
}

JSFunctionSpec filter_methods[] = {
  JS_FN("activate", (js_method<filter_activate, &filter_class>), 1, 0),
  ENTRY_METHODS(filter_class)   ,
  JS_FS_END
};

JSPropertySpec filter_properties[] = {
  // ro
  JS_PSG("parameters", (js_property<&filter_class, filter_list_parameters>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  JS_PSG("description", (js_property<&filter_class, filter_get_description>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  JS_PSG("author", (js_property<&filter_class, filter_get_author>), JSPROP_ENUMERATE | JSPROP_PERMANENT),
  JS_PS_END
};

JS(filter_constructor) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  int idx;
  std::string name;
  Context *owner = js_get_owner(cx);
  if (!owner || !freej_show::read_filter_registration(cx, argc, argv, name))
    return false;

  if (name.starts_with("gpu:") || name.starts_with("native:")) {
    JS_ReportErrorASCII(cx,"this live layer host does not support gpu: or native: filters");
    return false;
  }
  const bool plugin=name.starts_with("frei0r:");
  if (plugin) name.erase(0,7);
  Filter *filter=nullptr;
  for (const auto &entry : owner->plugger.catalog()) {
    if (entry.first==name) { filter=entry.second.get(); break; }
    if (!filter && !strcasecmp(entry.first.c_str(),name.c_str())) filter=entry.second.get();
  }
  // Existing Linux shows may continue using their display-name registration.
  if (!filter) filter=owner->filters.search(name.c_str(),&idx);
  
  if (plugin && (!filter || !dynamic_cast<Freior *>(filter))) {
    JS_ReportErrorASCII(cx,"unknown frei0r filter"); return false;
  }
  if(!filter) {
    error("filter not found: %s",name.c_str());
    rval.set(JS::BooleanValue(false));
    return true;
  }

  std::unique_ptr<FilterInstance> filter_instance(filter->new_instance());
  if (!filter_instance) {
    JS_ReportErrorASCII(cx, "cannot create Filter instance");
    return false;
  }
  if (!freej_show::filter_options(cx,*filter_instance,argc,argv)) return false;
  filter_instance->jsclass = &filter_class;
  if (!js_bind_filter(cx, obj, filter_instance.get()) || !owner->js->root_filter(cx, obj))
    return false;
  filter_instance.release();

  rval.set(JS::ObjectOrNullValue(obj));
  return true;
}

JS(filter_activate) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  FilterInstance *filter_instance = (FilterInstance *) js_private(obj);
  if(!filter_instance) {
    error("%u:%s:%s :: Filter core data is NULL",
	  __LINE__,__FILE__,__FUNCTION__);
    return false;
  }
  std::lock_guard<Linklist<Parameter>> lock(filter_instance->parameters);
  rval.set(JS::BooleanValue(filter_instance->active));
  if (argc == 1) {
    bool value;
    value = JS::ToBoolean(argv[0]);
    filter_instance->active = value;
  }
  return true;
}


JSP(filter_list_parameters) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);
  JS::RootedObject arr(cx), otmp(cx);
  JSString *str;
  JS::RootedValue val(cx);

  arr = JS::NewArrayObject(cx, 0); //create void array
  if(!arr) {
    return false;
  }

  FilterInstance *filter_instance = (FilterInstance*)js_private(obj);
  if(!filter_instance) {
    error("%u:%s:%s :: Layer core data is NULL",
	  __LINE__,__FILE__,__FUNCTION__);
    return false;
  }

  // take the prototype (descriptive) and create an array
  Parameter *parm = (Parameter *)filter_instance->parameters.begin();
  int c = 0;
  while(parm) {
    otmp = js_new_wrapper(cx, &parameter_class);
    if (!otmp || !js_set_private(otmp, parm) || !js_track_borrowed_object(cx, otmp, *parm))
      return false;
    parm->jsclass = &parameter_class;
    val = JS::ObjectOrNullValue(otmp);
    if (!JS_SetElement(cx, arr, c, val))
      return false;
    c++;
    parm = (Parameter*)parm->next;
  }

  vp.set(JS::ObjectOrNullValue( arr ));
  return true;
}

JSP(filter_get_description) {
  func("%u:%s:%s",__LINE__,__FILE__,__FUNCTION__);

  JSString *str;


  FilterInstance *instance = (FilterInstance *)js_private(obj);
  if(!instance) {
    error("%u:%s:%s :: Filter core data is NULL", __LINE__, __FILE__, __FUNCTION__);
    return false;
  }

  str = JS_NewStringCopyZ(cx, instance->proto->description());
  if (!str) return false;
  vp.set(JS::StringValue(str));
  
  return true;
}

JSP(filter_get_author) {
  func("%u:%s:%s", __LINE__, __FILE__, __FUNCTION__);

  JSString *str;


  FilterInstance *instance = (FilterInstance *)js_private(obj);
  if(!instance) {
    error("%u:%s:%s :: Filter core data is NULL", __LINE__, __FILE__, __FUNCTION__);
    return false;
  }

  str = JS_NewStringCopyZ(cx, instance->proto->author());
  if (!str) return false;
  vp.set(JS::StringValue(str));
  
  return true;
}

////////////////////////////////////
/// TODO:
// see filter.h and filter.cpp
// methods to be implemented:
// set/get parameter value
// list parameters (return an array)
// description and info
// activate and deactivate filter
#endif // HAVE_WINDOWS
