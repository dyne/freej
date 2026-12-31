#pragma once
#include "sequence_placement.h"
#include "render.h"
#include <cstring>

namespace freej_edit {
inline void require_sequence_scripts(const Project &p) {
  if (!p.allow_scripts && std::any_of(p.clips.begin(),p.clips.end(),[](const auto &clip) { return clip.is_show(); }))
    throw Error("authorization_required","/show","use --allow-scripts to evaluate JavaScript in this project");
}

inline const char *sequence_preview_reason(const Project &p,const SequenceLayout &layout,bool delivery_color=false) {
  if(!p.sequence)return "editor-not-sequence";
  if(delivery_color)return "editor-color-policy";
  if(layout.width<=0 || layout.height<=0 || layout.width>8192 || layout.height>8192)return "editor-output-extent";
  if(!layout.titles.empty() || layout.subtitles || !p.subtitles.empty())return "editor-titles";
  if(layout.scene || !p.geometry_cues.empty())return "editor-artwork";
  if(!p.mixers.empty())return "editor-mixer";
  if(!p.effects.empty() || !p.before_titles.empty() || !p.after_titles.empty() || !p.track_effects.empty() || p.picture_fade_out.num)return "editor-effects";
  struct Event {Rational at;std::int64_t bytes;int count;};std::vector<Event> events;
  for(const auto &c:p.clips)if(c.kind=="video") {
    if(!c.effects.empty())return "editor-clip-effects";
    if(layout.placement(c).lanczos.value_or(c.lanczos))return "editor-lanczos";
    if(c.stream<0 || std::size_t(c.stream)>=c.source.streams.size())return "editor-source-stream";
    const auto &s=c.source.streams[c.stream];
    if(!s.has("width") || !s.has("height"))return "editor-source-extent";
    const auto *w=std::get_if<std::int64_t>(&s.at("width").value),*h=std::get_if<std::int64_t>(&s.at("height").value);
    if(!w || !h || *w<1 || *h<1 || *w>8192 || *h>8192)return "editor-source-extent";
    const auto bytes=(*w)*(*h)*8+std::int64_t(std::max(layout.width,layout.height))*16;
    events.push_back({c.at,bytes,1});events.push_back({c.at+(c.end-c.begin),-bytes,-1});
  }
  std::sort(events.begin(),events.end(),[](const auto &a,const auto &b){return a.at==b.at?a.count<b.count:a.at<b.at;});
  std::int64_t bytes=std::int64_t(layout.width)*layout.height*8;int count=0;
  if(bytes>64*1024*1024)return "editor-byte-budget";
  for(const auto &event:events) {
    bytes+=event.bytes;count+=event.count;
    if(count>128)return "editor-source-limit";
    if(bytes>64*1024*1024)return "editor-byte-budget";
  }
  return "none";
}
struct SequencePreviewDraw {SequenceDraw draw;freej_engine::FrameLease source,coordinates;};
struct SequencePreview {
  freej_engine::CompositionRequest request;
  unsigned width=0,height=0;
  bool transparent=false;
  std::vector<SequencePreviewDraw> draws;
  bool normalize_hidden=false;
};
#if defined(__GNUC__)
__attribute__((visibility("hidden")))
#endif
freej_engine::FrameLease materialize_sequence_preview(const SequencePreview&);
struct SequencePreviewStats {
  std::uint64_t resolutions=0,preparations=0,source_pixels=0,coordinate_pixels=0,cpu_paint_pixels=0;
  std::uint64_t cached_sources=0,cached_source_bytes=0,cached_readers=0;
  std::uint64_t show_leases=0,show_rgb24_copies=0,show_rgb24_bytes=0;
};
// Private worker boundary. No device handle; admission is pure and must precede
// preparation. Rejection lets the caller retain its complete CPU source chain.
class SequencePreviewSource : public freej_engine::CompositionSource {
public:
  virtual const char *preview_reason() const=0;
  virtual SequencePreview prepare_preview(const freej_engine::CompositionRequest&,const freej_engine::Preparation&)=0;
  virtual SequencePreviewStats preview_stats() const=0;
};
inline std::shared_ptr<freej_engine::PreparedPicture> prepare_sequence_picture(SequencePreviewSource &sequence,
    const freej_engine::CompositionRequest &r,const freej_engine::Preparation &control) {
  auto data=std::make_shared<SequencePreview>(sequence.prepare_preview(r,control));data->normalize_hidden=true;
  auto result=std::make_shared<freej_engine::PreparedPicture>();result->request=r;
  result->layout={data->width,data->height,std::size_t(data->width)*4,freej_engine::FrameFormat::rgba32};
  result->kind="freej-editor-sequence";result->payload=data;std::weak_ptr<SequencePreview> weak=data;
  result->bind_admission=[weak](const auto &tag) {
    auto data=weak.lock();if(!data)throw std::logic_error("expired sequence preparation");
    for(auto &draw:data->draws){draw.source=tag(std::move(draw.source));draw.coordinates=tag(std::move(draw.coordinates));}
  };
  result->retention=[weak] {
    auto data=weak.lock();if(!data)return freej_engine::PreparedRetention{};
    bool exclusive=data.use_count()==2;
    for(const auto &draw:data->draws)exclusive=exclusive && draw.source.use_count()==1 && draw.coordinates.use_count()==1;
    return freej_engine::PreparedRetention{data->draws.size()*2,exclusive};
  };
  return result;
}
inline std::unique_ptr<freej_engine::CompositionClock> sequence_preview_clock(const Project &project,const SequenceLayout &layout,
    freej_engine::CompositionOptions options={},bool transparent=false,bool include_audio=false,bool defer=true) {
  auto source=sequence_source(project,layout,false,include_audio,transparent);
  auto sequence=std::dynamic_pointer_cast<SequencePreviewSource>(source);
  options.prepare_picture={};
  if(defer && sequence && std::strcmp(sequence->preview_reason(),"none")==0) {
    options.retained_ticks=std::min<std::size_t>(options.retained_ticks,2);
    options.prepare_picture=[sequence](std::size_t,const auto &r,const auto &,const auto &control) {
      return prepare_sequence_picture(*sequence,r,control);
    };
  }else source=effect_source(project,title_source(project,layout,pre_title_effect_source(project,std::move(source),layout.width,layout.height),transparent),layout.width,layout.height);
  return std::make_unique<freej_engine::CompositionClock>(std::vector<std::shared_ptr<freej_engine::CompositionSource>>{std::move(source)},
      std::vector<freej_engine::CompositionView>{{unsigned(layout.width),unsigned(layout.height),{0}}},std::move(options));
}
}
