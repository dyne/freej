#include "editor/sequence_preview.h"
#include "editor/render.h"
#include "editor/show.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <cstring>
#ifdef FREEJ_EDITOR_GPU
#include "gpu/editor_preview.h"
#endif
using namespace freej_edit;
void require(bool ok,const char *why){if(!ok)throw std::runtime_error(why);}
void preflight_controls() {
  Project p;p.sequence=true;SequenceLayout layout;layout.width=19;layout.height=17;
  SequenceClip clip;clip.id="clip";clip.kind="video";clip.stream=0;clip.end=Rational(1);clip.fit="fit";
  clip.source.streams={Json::Object{{"width",16},{"height",12}}};
  for(int n=0;n<129;++n){clip.at=Rational(n);p.clips.push_back(clip);}
  require(std::strcmp(sequence_preview_reason(p,layout),"none")==0,"sequential source budget");
  for(auto &c:p.clips)c.at=Rational();
  require(std::strcmp(sequence_preview_reason(p,layout),"editor-source-limit")==0,"simultaneous source budget");
  p.clips.resize(128);require(std::strcmp(sequence_preview_reason(p,layout),"none")==0,"exact source limit");
  p.clips.resize(1);p.clips[0].stream=-1;
  require(std::strcmp(sequence_preview_reason(p,layout),"editor-source-stream")==0,"negative source stream");
  p.clips[0].stream=2;
  require(std::strcmp(sequence_preview_reason(p,layout),"editor-source-stream")==0,"invalid source stream");
  p.clips[0].stream=0;p.clips[0].source.streams={Json::Object{{"width",8193},{"height",12}}};
  require(std::strcmp(sequence_preview_reason(p,layout),"editor-source-extent")==0,"invalid source extent");
  p.clips.assign(129,clip);
  for(std::size_t n=0;n<p.clips.size();++n)p.clips[n].at=Rational(n);
  layout.subtitles.emplace();
  SubtitleAttachment captions;captions.stream=clip.stream;captions.asset=clip.asset;
  for(std::size_t n=0;n<srt_cue_limit;++n)
    captions.srt.cues.push_back({std::to_string(n),"text",Rational(n,srt_cue_limit),Rational(n+1,srt_cue_limit)});
  p.subtitles.push_back(std::move(captions));
  require(std::strcmp(sequence_preview_reason(p,layout),"none")==0,"sequential captions use the active overlap bound");
  p.clips.resize(1);
  auto &cues=p.subtitles.front().srt.cues;cues.resize(129);
  for(auto &cue:cues){cue.begin=Rational();cue.end=Rational(1);}
  require(std::strcmp(sequence_preview_reason(p,layout),"editor-source-limit")==0,"overlapping caption bound");
  layout.subtitles.reset();
  p.clips.clear();layout.width=8192;layout.height=8192;
  require(std::strcmp(sequence_preview_reason(p,layout),"editor-byte-budget")==0,"empty output budget");
  layout.width=19;layout.height=17;
  require(std::strcmp(sequence_preview_reason(p,layout,true),"editor-color-policy")==0,"delivery policy");
  p.sequence=false;require(std::strcmp(sequence_preview_reason(p,layout),"editor-not-sequence")==0,"non-sequence policy");
}
int main(int argc,char **argv) {
  if(argc<6)return 2;
  try {
    preflight_controls();
    auto project=load_project(argv[1]);
    if(std::getenv("FREEJ_EDITOR_TEST_ALLOW_SCRIPTS"))project.allow_scripts=true;
    auto layout=project.layout();
    const std::filesystem::path destination(argv[2]);std::filesystem::create_directories(destination);
    const std::string mode=argv[3];const bool transparent=std::strcmp(argv[4],"transparent")==0;
    if(mode=="box" || mode=="cpu-box")for(const auto &clip:project.clips)if(clip.kind=="video")
      layout.placements[clip.id].box=SequenceBox{"slot",1.5,2.5,13,11};
    std::string reason=sequence_preview_reason(project,layout);
    bool gpu=mode!="cpu" && mode!="cpu-box" && reason=="none";
#ifndef FREEJ_EDITOR_GPU
    if(gpu){reason="compiled-out";gpu=false;}
#endif
    auto cpu=gpu?std::shared_ptr<freej_engine::CompositionSource>{}:review_picture_source(project,layout,transparent);
    auto source=gpu?std::dynamic_pointer_cast<SequencePreviewSource>(sequence_source(project,layout,false,false,transparent)):nullptr;
    Json device;std::uint64_t uploads=0,downloads=0,draws=0,bytes=0,pipelines=0;
    std::uint64_t cpu_spans=0,native_draws=0,cpu_frames=0;
    std::uint64_t uploaded_total=0,read_total=0;
#ifdef FREEJ_EDITOR_GPU
    freej_gpu::DeviceOwner owner;
    if(gpu) {
      auto observed=owner.start(freej_gpu::Mode::vulkan);
      if(owner.state()!=freej_gpu::DeviceState::ready)return observed.state==freej_gpu::ProbeState::no_device || observed.state==freej_gpu::ProbeState::missing_loader?77:1;
      owner.operate(owner.generation(),[&](auto *d){auto props=SDL_GetGPUDeviceProperties(d);device=Json::Object{{"driver",SDL_GetGPUDeviceDriver(d)},
          {"device",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_NAME_STRING,"unknown")}};});
    }
#endif
    Json::Array frames;
    for(int i=5;i<argc;++i) {
      auto at=show_time_argument(argv[i],"/time");freej_engine::CompositionRequest r;
      r.begin=at;r.end=at+Rational(project.cadence.den,project.cadence.num);const auto pos=at*project.cadence;r.frame=pos.num/pos.den;
      r.revision=1;r.epoch=1;
      freej_engine::Preparation control;control.deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
      if(mode=="reset" && i==(argc+5)/2) {if(source)source->reset(control);else cpu->reset(control);}
      std::vector<unsigned char> data;Json::Array sources;
      std::uint64_t uploaded=0,downloaded=0,epoch=0,picture_fade_draws=0,color_draws=0,spatial_draws=0;
      if(!gpu) {
        auto picture=cpu->prepare(r,cpu->resolve(r),control);
        for(auto word:picture->pixels)for(int shift:{16,8,0,24})data.push_back(word>>shift);
      }
#ifdef FREEJ_EDITOR_GPU
      else {
        auto preview=source->prepare_preview(r,control,mode=="published");
        if(mode=="recreate" && i==(argc+5)/2) {
          const auto prior=owner.generation();
          require(owner.retire(),"retire preview device");
          owner.start(freej_gpu::Mode::vulkan);
          require(owner.state()==freej_gpu::DeviceState::ready && owner.generation()!=prior &&
              !owner.operate(prior,[](auto *){}),"recreate preview device");
          uploads=downloads=0;
        }
        epoch=owner.generation();
        if(mode=="wrong-order")std::reverse(preview.draws.begin(),preview.draws.end());
        for(const auto &draw:preview.draws) {
            if(draw.straight_alpha)++cpu_spans;
            sources.emplace_back(Json::Object{{"clip",int(draw.draw.clip)},
            {"width",int(draw.source->layout.width)},{"height",int(draw.source->layout.height)},
            {"coordinate_width",draw.coordinates ? int(draw.coordinates->layout.width):0},
            {"coordinate_height",draw.coordinates ? int(draw.coordinates->layout.height):0},
            {"alpha",draw.draw.alpha.json()},{"cpu",draw.straight_alpha},{"overlay",draw.retain_upload},
            {"incarnation",std::int64_t(draw.source->source_incarnation)},{"generation",std::int64_t(draw.source->generation)}});
        }
        if(preview.cpu_frame)++cpu_frames;
        const auto before=owner.editor_draws();
        const auto color_before=owner.editor_color_draws(),spatial_before=owner.editor_spatial_draws();
        const auto frame=freej_gpu::render_editor_preview(owner,1,preview,mode!="display");
        require(bool(frame.token),frame.reason);
        const auto submitted=owner.editor_draws()-before;
        color_draws=owner.editor_color_draws()-color_before;
        spatial_draws=owner.editor_spatial_draws()-spatial_before;
        const auto known=preview.draws.size()+color_draws+spatial_draws;
        require(submitted>=known,"missing editor draws");
        picture_fade_draws=submitted-known;
        owner.operate(owner.generation(),[&](auto*){auto &pool=owner.resources(owner.generation());require(pool.drain(),"editor drain");
          if(mode!="display")require(pool.read(frame.token,data),"editor read");require(pool.release(frame.token),"editor release");
          uploaded=pool.uploads().upload_bytes-uploads;uploads+=uploaded;
          downloaded=pool.stats().download_bytes-downloads;downloads+=downloaded;
          bytes=std::max(bytes,pool.stats().peak_bytes);});
        uploaded_total+=uploaded;read_total+=downloaded;
        draws+=preview.draws.size();pipelines=owner.editor_pipeline_builds();
        native_draws+=std::count_if(preview.draws.begin(),preview.draws.end(),[](const auto &draw){return !draw.straight_alpha;});
      }
#endif
      auto name="frame-"+std::to_string(i-5)+".rgba";
      if(mode!="display") {std::ofstream file(destination/name,std::ios::binary);file.write(reinterpret_cast<const char*>(data.data()),data.size());require(bool(file),"frame capture");}
      frames.emplace_back(Json::Object{{"time",at.json()},{"file",name},{"sources",std::move(sources)},
        {"epoch",std::int64_t(epoch)},{"upload_bytes",std::int64_t(uploaded)},{"download_bytes",std::int64_t(downloaded)},
        {"picture_fade_draws",std::int64_t(picture_fade_draws)},{"color_draws",std::int64_t(color_draws)},
        {"spatial_draws",std::int64_t(spatial_draws)}});
    }
    const auto stats=source?source->preview_stats():SequencePreviewStats{};
    Json report=Json::Object{{"gpu",gpu},{"gpu_effects",editor_gpu_effects_enabled()},{"reason",reason},{"device",device},{"frames",std::move(frames)},
      {"draws",std::int64_t(draws)},{"pipeline_builds",std::int64_t(pipelines)},{"upload_bytes",std::int64_t(uploaded_total)},{"download_bytes",std::int64_t(read_total)},
      {"peak_bytes",std::int64_t(bytes)},{"source_pixels",std::int64_t(stats.source_pixels)},
      {"coordinate_pixels",std::int64_t(stats.coordinate_pixels)},{"cpu_paint_pixels",std::int64_t(stats.cpu_paint_pixels)},
      {"cached_sources",std::int64_t(stats.cached_sources)},{"cached_source_bytes",std::int64_t(stats.cached_source_bytes)},{"cached_readers",std::int64_t(stats.cached_readers)},
      {"resolutions",std::int64_t(stats.resolutions)},{"preparations",std::int64_t(stats.preparations)},
      {"cpu_spans",std::int64_t(cpu_spans)},{"native_draws",std::int64_t(native_draws)},{"cpu_frames",std::int64_t(cpu_frames)},
      {"overlay_pixels",std::int64_t(stats.overlay_pixels)},{"show_upload_leases",std::int64_t(stats.show_upload_leases)}};
    std::ofstream(destination/"report.json")<<report.dump()<<'\n';std::cout<<report.dump()<<'\n';
  }catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
}
