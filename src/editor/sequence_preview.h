#pragma once
#include "sequence_placement.h"
#include "render.h"
#include "../engine/portable_operations.h"
#include "../gpu/resource_budget.h"
#include <cstring>

namespace freej_edit {
inline void require_sequence_scripts(const Project &p) {
  if (!p.allow_scripts && std::any_of(p.clips.begin(),p.clips.end(),[](const auto &clip) { return clip.is_show(); }))
    throw Error("authorization_required","/show","use --allow-scripts to evaluate JavaScript in this project");
}

inline bool sequence_clip_effects(const SequenceClip &clip) {
  return std::any_of(clip.effects.begin(),clip.effects.end(),[](const auto &effect) { return !effect.bypass; });
}

inline bool sequence_cpu_placement(const SequenceClip &clip,const SequenceLayout &layout) {
  return sequence_clip_effects(clip) || layout.placement(clip).lanczos.value_or(clip.lanczos);
}

inline const char *sequence_preview_reason(const Project &p,const SequenceLayout &layout,bool delivery_color=false,
    bool download=false,std::uint64_t budget=freej_gpu::configured_editor_budget(),bool plane_input=false) {
  if(!p.sequence)return "editor-not-sequence";
  if(delivery_color)return "editor-color-policy";
  if(layout.width<=0 || layout.height<=0 || layout.width>8192 || layout.height>8192)return "editor-output-extent";
  if(!p.geometry_cues.empty())return "editor-artwork";
  if(!p.mixers.empty())return "editor-mixer";
  if(!p.before_titles.empty() || !p.track_effects.empty())return "editor-effects";
  const auto plugin=[](const Effect &effect){return effect.native==freej_ops::Operation{};};
  if(std::any_of(p.after_titles.begin(),p.after_titles.end(),plugin) ||
     std::any_of(p.effects.begin(),p.effects.end(),plugin))return "editor-effects";
  const auto enabled=[](const Effect &effect){return !effect.bypass;};
  if(std::any_of(p.after_titles.begin(),p.after_titles.end(),enabled) ||
     std::any_of(p.effects.begin(),p.effects.end(),enabled)) {
    if(!editor_gpu_effects_enabled())return "editor-effects-disabled";
    if(!freej_ops::packed_extent(layout.width,layout.height))return "editor-effect-extent";
  }
  using namespace freej_gpu;
  std::uint64_t canvas=0,coordinates=0,bytes=0;
  if (!rgba_resource_bytes(layout.width,layout.height,canvas) ||
      !rgba_resource_bytes(std::max(layout.width,layout.height),2,coordinates) ||
      !add_frame_bytes(bytes,canvas,true,true,download)) return "editor-size-overflow";
  struct Event {Rational at;std::uint64_t bytes;int count;};std::vector<Event> events;
  std::uint64_t raster=0;
  if(!add_upload_bytes(raster,canvas))return "editor-size-overflow";
  if(layout.scene && !add_resource_bytes(bytes,raster))return "editor-size-overflow";
  for(const auto &title:layout.titles) {
    events.push_back({title.begin,raster,1});events.push_back({title.end,raster,-1});
  }
  // Reserve the peak number of visible cues for each active clip using the
  // attachment. Expanding every cue into every clip could multiply metadata
  // by the size of the project before any frame is admitted.
  std::map<std::pair<std::string,int>,int> caption_peaks;
  if(layout.subtitles)for(const auto &attachment:p.subtitles) {
    std::vector<std::pair<Rational,int>> boundaries;
    for(const auto &cue:attachment.srt.cues) {
      const auto edit=attachment.caption_overrides.find(cue.id);
      if(edit!=attachment.caption_overrides.end() && edit->second.hidden)continue;
      boundaries.emplace_back(cue.begin,1);boundaries.emplace_back(cue.end,-1);
    }
    std::sort(boundaries.begin(),boundaries.end(),[](const auto &a,const auto &b) {
      return a.first==b.first ? a.second<b.second : a.first<b.first;
    });
    int active=0,peak=0;
    for(const auto &boundary:boundaries)peak=std::max(peak,active+=boundary.second);
    caption_peaks.emplace(std::pair{attachment.asset,attachment.stream},peak);
  }
  const char *cpu_reason=nullptr;
  bool native_placement=false;
  for(const auto &c:p.clips)if(c.kind=="video") {
    const auto captions=caption_peaks.find({c.asset,c.stream});
    if(captions!=caption_peaks.end() && captions->second) {
      const auto count=captions->second;
      std::uint64_t upload=0;
      if(!add_resource_bytes(upload,raster,count))return "editor-size-overflow";
      events.push_back({c.at,upload,count});events.push_back({c.at+(c.end-c.begin),upload,-count});
    }
    const bool cpu=sequence_cpu_placement(c,layout);
    if(cpu) {
      cpu_reason=sequence_clip_effects(c) ? "editor-clip-effects" : "editor-lanczos";
      std::uint64_t upload=0;
      if(!add_upload_bytes(upload,canvas))return "editor-size-overflow";
      events.push_back({c.at,upload,1});events.push_back({c.at+(c.end-c.begin),upload,-1});
      continue;
    }
    native_placement=true;
    if(c.stream<0 || std::size_t(c.stream)>=c.source.streams.size())return "editor-source-stream";
    const auto &s=c.source.streams[c.stream];
    if(!s.has("width") || !s.has("height"))return "editor-source-extent";
    const auto *w=std::get_if<std::int64_t>(&s.at("width").value),*h=std::get_if<std::int64_t>(&s.at("height").value);
    if(!w || !h || *w<1 || *h<1 || *w>8192 || *h>8192)return "editor-source-extent";
    std::uint64_t image=0,upload=0;
    if (!rgba_resource_bytes(*w,*h,image) || !add_upload_bytes(upload,image) || !add_upload_bytes(upload,coordinates))
      return "editor-size-overflow";
    if (plane_input) {
      // At probe time only the visible extent is known. The owner checks the
      // actual coded plane allocation, including crop padding, before upload.
      const auto packed=std::uint64_t(((*w+1)/2)*2)*(*h+(*h+1)/2);
      std::uint64_t plane_upload=0;
      if (!add_upload_bytes(plane_upload,image,packed) || !add_upload_bytes(plane_upload,coordinates))
        return "editor-size-overflow";
      upload=std::max(upload,plane_upload);
    }
    events.push_back({c.at,upload,1});events.push_back({c.at+(c.end-c.begin),upload,-1});
  }
  if(cpu_reason && !native_placement)return cpu_reason;
  std::sort(events.begin(),events.end(),[](const auto &a,const auto &b){return a.at==b.at?a.count<b.count:a.at<b.at;});
  // This is the working set of one frame. ResourcePool adds the actual
  // charges for older generations, retained slots and pending transfers.
  int count=layout.scene ? 1:0;
  if(bytes>budget)return "editor-byte-budget";
  for(const auto &event:events) {
    if(event.count<0) {
      if(event.bytes>bytes)return "editor-size-overflow";
      bytes-=event.bytes;
    } else if(!add_resource_bytes(bytes,event.bytes))return "editor-size-overflow";
    count+=event.count;
    if(count>128)return "editor-source-limit";
    if(bytes>budget)return "editor-byte-budget";
  }
  return "none";
}
struct SequencePreviewDraw {
  SequenceDraw draw;
  freej_engine::FrameLease source,coordinates;
  // An isolated CPU placement/effect produces a full-extent straight-alpha
  // contribution. Its destination is still the canvas at this ordered draw.
  bool straight_alpha=false;
  bool retain_upload=false;
};
struct SequencePreview {
  freej_engine::CompositionRequest request;
  unsigned width=0,height=0;
  bool transparent=false;
  std::vector<SequencePreviewDraw> draws;
  bool normalize_hidden=false;
  freej_engine::FrameLease cpu_frame;
  freej_engine::FrameLease background;
  Rational picture_gain{1};
  std::vector<NativeEffect> effects;
};
#if defined(__GNUC__)
__attribute__((visibility("hidden")))
#endif
freej_engine::FrameLease materialize_sequence_preview(const SequencePreview&);
struct SequencePreviewStats {
  std::uint64_t resolutions=0,preparations=0,source_pixels=0,coordinate_pixels=0,cpu_paint_pixels=0;
  std::uint64_t cached_sources=0,cached_source_bytes=0,cached_readers=0;
  std::uint64_t show_leases=0,show_rgb24_copies=0,show_rgb24_bytes=0;
  std::uint64_t plane_publications=0,plane_bytes=0,cpu_plane_materializations=0;
  std::uint64_t decode_staged=0,decode_staged_preroll=0;
  std::uint64_t overlay_pixels=0,show_upload_leases=0;
};
// Private worker boundary. No device handle; admission is pure and must precede
// preparation. Rejection lets the caller retain its complete CPU source chain.
class SequencePreviewSource : public freej_engine::CompositionSource {
public:
  virtual const char *preview_reason() const=0;
  virtual SequencePreview prepare_preview(const freej_engine::CompositionRequest&,const freej_engine::Preparation&,
                                          bool normalize_hidden=false)=0;
  virtual SequencePreviewStats preview_stats() const=0;
};
inline std::shared_ptr<freej_engine::PreparedPicture> prepare_sequence_picture(SequencePreviewSource &sequence,
    const freej_engine::CompositionRequest &r,const freej_engine::Preparation &control) {
  auto data=std::make_shared<SequencePreview>(sequence.prepare_preview(r,control,true));
  auto result=std::make_shared<freej_engine::PreparedPicture>();result->request=r;
  result->layout={data->width,data->height,std::size_t(data->width)*4,freej_engine::FrameFormat::rgba32};
  result->kind="freej-editor-sequence";result->payload=data;std::weak_ptr<SequencePreview> weak=data;
  result->bind_admission=[weak](const auto &tag) {
    auto data=weak.lock();if(!data)throw std::logic_error("expired sequence preparation");
    if(data->cpu_frame)data->cpu_frame=tag(std::move(data->cpu_frame));
    if(data->background)data->background=tag(std::move(data->background));
    for(auto &draw:data->draws) {
      draw.source=tag(std::move(draw.source));
      if(draw.coordinates)draw.coordinates=tag(std::move(draw.coordinates));
    }
  };
  result->retention=[weak] {
    auto data=weak.lock();if(!data)return freej_engine::PreparedRetention{};
    bool exclusive=data.use_count()==2;
    std::size_t leases=0;
    if(data->cpu_frame){++leases;exclusive=exclusive && data->cpu_frame.use_count()==1;}
    if(data->background){++leases;exclusive=exclusive && data->background.use_count()==1;}
    for(const auto &draw:data->draws) {
      ++leases;exclusive=exclusive && draw.source.use_count()==1;
      if(draw.coordinates){++leases;exclusive=exclusive && draw.coordinates.use_count()==1;}
    }
    return freej_engine::PreparedRetention{leases,exclusive};
  };
  return result;
}
inline std::unique_ptr<freej_engine::CompositionClock> sequence_preview_clock(const Project &project,const SequenceLayout &layout,
    freej_engine::CompositionOptions options={},bool transparent=false,bool include_audio=false,bool defer=true,
    unsigned retained_gpu_ticks=2,freej_media::DecodeUse decode_use=freej_media::DecodeUse::reference) {
  auto source=sequence_source(project,layout,false,include_audio,transparent,decode_use);
  auto sequence=std::dynamic_pointer_cast<SequencePreviewSource>(source);
  options.prepare_picture={};
  if(defer && sequence && std::strcmp(sequence->preview_reason(),"none")==0) {
    options.retained_ticks=std::min<std::size_t>(options.retained_ticks,retained_gpu_ticks);
    options.prepare_picture=[sequence](std::size_t,const auto &r,const auto &,const auto &control) {
      return prepare_sequence_picture(*sequence,r,control);
    };
  }else source=effect_source(project,title_source(project,layout,pre_title_effect_source(project,std::move(source),layout.width,layout.height),transparent),layout.width,layout.height);
  return std::make_unique<freej_engine::CompositionClock>(std::vector<std::shared_ptr<freej_engine::CompositionSource>>{std::move(source)},
      std::vector<freej_engine::CompositionView>{{unsigned(layout.width),unsigned(layout.height),{0}}},std::move(options));
}
}
