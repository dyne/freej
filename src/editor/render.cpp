#include "windows_io.h"
#include "render.h"
#include "../media/h264_writer.h"
#include "../engine/frame_diagnostics.h"
#include "../engine/interrupt_watcher.h"
#include "../show_request.h"
#include "cue_bindings.h"
#include "play_progress.h"
#include "../engine/composition_tick.h"
#include "sequence_preview.h"
#include <algorithm>
#include <atomic>
#include <bit>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <unistd.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

namespace freej_edit {
namespace {
[[noreturn]] void io_error(const char *operation) {
  throw Error("output_error","/output",std::string(operation)+": "+std::strerror(errno));
}
void checked(int status,const char *operation) {
  if (status>=0) return;
  char text[AV_ERROR_MAX_STRING_SIZE]; av_strerror(status,text,sizeof(text));
  throw Error("output_error","/output",std::string(operation)+": "+text);
}
void cancellation(const std::function<bool()> &cancelled) {
  if (cancelled && cancelled()) throw Error("interrupted","/output","render interrupted; previous destination preserved");
}
#ifdef _WIN32
struct PendingFile {
  std::filesystem::path final,temp;
  explicit PendingFile(std::filesystem::path dest): final(std::move(dest)),temp(win::reserve(final)) {
    if (temp.empty()) io_error("create sibling temporary file");
  }
  ~PendingFile() { if (!temp.empty()) DeleteFileW(temp.c_str()); }
  void publish(const std::function<bool()> &cancelled) {
    cancellation(cancelled);
    if (win::publish(temp,final,true)<0) io_error("publish completed output");
    temp.clear();
  }
};
#else
struct PublicationSignals {
  sigset_t previous{}, signals{};
  PublicationSignals() {
    sigemptyset(&signals); sigaddset(&signals,SIGINT); sigaddset(&signals,SIGTERM);
    if (sigprocmask(SIG_BLOCK,&signals,&previous)<0) io_error("protect output publication");
  }
  ~PublicationSignals() { sigprocmask(SIG_SETMASK,&previous,nullptr); }
  bool pending() const {
    sigset_t waiting{};
    if (sigpending(&waiting)<0) io_error("check output publication interruption");
    return sigismember(&waiting,SIGINT)==1 || sigismember(&waiting,SIGTERM)==1;
  }
};
struct PendingFile {
  std::filesystem::path final,temp;
  explicit PendingFile(std::filesystem::path destination) : final(std::move(destination)) {
    auto pattern=(final.parent_path()/("."+final.filename().string()+".freej-XXXXXX")).string();
    std::vector<char> name(pattern.begin(),pattern.end()); name.push_back(0);
    int fd=mkstemp(name.data());
    if (fd<0) io_error("create sibling temporary file");
    temp=name.data();
    if (::close(fd)<0) { auto saved=errno; ::unlink(temp.c_str()); errno=saved; io_error("close reserved temporary file"); }
  }
  ~PendingFile() { if (!temp.empty()) ::unlink(temp.c_str()); }
  void publish(const std::function<bool()> &cancelled) {
    int fd=::open(temp.c_str(),O_RDONLY|O_CLOEXEC);
    if (fd<0) io_error("open completed temporary file");
    if (::fsync(fd)<0) { auto saved=errno; ::close(fd); errno=saved; io_error("flush completed output"); }
    if (::close(fd)<0) io_error("close completed output");
    // Sync and close may block while a cancellation arrives. Admit publication
    // only after both finish. Signals received after this final decision are
    // deferred across rename: rename is the atomic publication point, and a
    // committed delivery cannot subsequently be reported as rolled back.
    PublicationSignals signals;
    cancellation(cancelled);
    if (signals.pending()) cancellation([] { return true; });
    if (::rename(temp.c_str(),final.c_str())<0) io_error("publish completed output");
    temp.clear();
  }
};
#endif
struct Output {
  AVFormatContext *context=nullptr;
  ~Output() {
    if (context) {
      if (context->pb) avio_closep(&context->pb);
      avformat_free_context(context);
    }
  }
};
template<typename T,void (*Release)(T **)>
struct Releaser { void operator()(T *value) const { Release(&value); } };
using Codec=freej_media::CodecContext;
using Frame=std::unique_ptr<AVFrame,Releaser<AVFrame,av_frame_free>>;
using Packet=std::unique_ptr<AVPacket,Releaser<AVPacket,av_packet_free>>;
using Scaler=std::unique_ptr<SwsContext,decltype(&sws_freeContext)>;

struct Encoder {
  Codec context;
  AVStream *stream=nullptr;
  Packet packet{av_packet_alloc()};
  std::map<std::int64_t,std::int64_t> durations;
  bool use_codec_timing=false;
  void write(AVFormatContext *output,AVFrame *frame) {
    if (frame && !use_codec_timing) durations.emplace(frame->pts,frame->duration);
    checked(avcodec_send_frame(context.get(),frame),frame ? "send frame" : "drain encoder");
    int status;
    while ((status=avcodec_receive_packet(context.get(),packet.get()))>=0) {
      // FFV1 can replace a clipped frame duration with nominal cadence.
      // Preserve the evaluator's interval independently of codec defaults.
      // FLAC emits a final metadata update without an audio payload.
      if (!use_codec_timing && !(context->codec_id==AV_CODEC_ID_FLAC && packet->size==0)) {
        auto duration=durations.find(packet->pts);
        if (duration==durations.end()) throw Error("output_error","/output","encoder packet has no matching resolved interval");
        packet->duration=duration->second; durations.erase(duration);
      }
      av_packet_rescale_ts(packet.get(),context->time_base,stream->time_base);
      packet->stream_index=stream->index;
      checked(av_interleaved_write_frame(output,packet.get()),"write reference packet");
      av_packet_unref(packet.get());
    }
    if (status!=AVERROR(EAGAIN) && status!=AVERROR_EOF) checked(status,"receive reference packet");
    if (!frame && status!=AVERROR_EOF)
      throw Error("output_error","/output","reference encoder did not finish draining");
    if (!frame && !durations.empty()) throw Error("output_error","/output","reference encoder dropped a resolved interval");
  }
};
std::string text(const Json &value) { return std::get<std::string>(value.value); }
std::int64_t number(const Json &value) { return std::get<std::int64_t>(value.value); }

AVRational reference_clock(const Project &p) {
  auto den=(p.finish-p.begin).den;
  auto factor=den/std::gcd(den,p.cadence.num);
  if (p.cadence.num>std::numeric_limits<int>::max()/factor || p.cadence.den>std::numeric_limits<int>::max())
    throw Error("unavailable_capability","/cadence","reference encoder clock exceeds its supported rational precision");
  return {1,int(p.cadence.num*factor)};
}

std::filesystem::path destination(const Project &p,const std::filesystem::path &output) {
  if (output.empty() || output.filename().empty()) throw Error("invalid_request","/output","expected an output filename");
  std::error_code ec;
  auto final=std::filesystem::absolute(output);
  const auto parent=std::filesystem::canonical(final.parent_path(),ec);
  if (ec) throw Error("output_error","/output","output parent directory does not exist");
  final=parent/final.filename();
  const auto destination=freej_show::check_output(final,freej_show::OutputAccess::replace_regular);
  if (destination.error==freej_show::OutputError::parent)
    throw Error("output_error","/output","output parent directory does not exist");
  if (destination.error==freej_show::OutputError::lookup)
    throw Error("output_error","/output","inspect output destination: "+destination.cause.message());
  if (destination.error==freej_show::OutputError::file_type)
    throw Error("invalid_request","/output","existing destination must be a regular file, without a symlink");
  if (destination.existing) {
    if ((!p.source.path.empty() && std::filesystem::equivalent(final,p.source.path,ec)) ||
        std::filesystem::equivalent(final,p.project_path,ec))
      throw Error("invalid_request","/output","output must not replace the source asset or saved project");
    for (const auto &clip:p.clips) if (std::filesystem::equivalent(final,clip.source.path,ec))
      throw Error("invalid_request","/output","output must not replace a sequence source asset");
    for (const auto &subtitle:p.subtitles)
      if (std::filesystem::equivalent(final,p.project_path.parent_path()/subtitle.path,ec))
        throw Error("invalid_request","/output","output must not replace an attached SRT");
    for (const auto &cue:p.geometry_cues)
      if (cue.input && std::filesystem::equivalent(final,p.project_path.parent_path()/cue.path,ec))
        throw Error("invalid_request","/output","output must not replace a pinned geometry cue");
    for (const auto &layout:p.layouts) {
      if (layout.scene) for (const auto &input:layout.scene->inputs)
        if (std::filesystem::equivalent(final,input,ec))
          throw Error("invalid_request","/output","output must not replace a layout scene or its artwork");
      for (const auto &title:layout.titles) if (std::filesystem::equivalent(final,title.font,ec))
        throw Error("invalid_request","/output","output must not replace a pinned font asset");
      if (layout.subtitles && std::filesystem::equivalent(final,layout.subtitles->font,ec))
        throw Error("invalid_request","/output","output must not replace a pinned subtitle font");
    }
    for (const auto *effect:picture_effects(p)) if (std::get<std::string>(effect->descriptor.at("provider_id").value)=="frei0r.directory" &&
        std::filesystem::equivalent(final,std::get<std::string>(effect->descriptor.at("registration").value),ec))
      throw Error("invalid_request","/output","output must not replace an effect dependency");
  }
  return final;
}

class ProjectSource final : public freej_engine::CompositionSource {
public:
  ProjectSource(const Project &project,std::shared_ptr<const AudioData> audio,bool delivery_color)
    : project_(project),audio_(std::move(audio)),delivery_color_(delivery_color) {
    if (project_.audio_stream>=0) channels_=int(number(project_.source.streams[project_.audio_stream].at("channels")));
  }
  freej_engine::SourceSnapshot resolve(const freej_engine::CompositionRequest &request) override {
    auto frame=project_.resolve(request.frame);
    return {frame.source_index,frame.source_time,{}};
  }
  freej_engine::FrameLease prepare(const freej_engine::CompositionRequest &,
                                 const freej_engine::SourceSnapshot &snapshot) override {
    return produce(snapshot,{});
  }
  freej_engine::FrameLease prepare(const freej_engine::CompositionRequest &,
                                 const freej_engine::SourceSnapshot &snapshot,
                                 const freej_engine::Preparation &control) override {
    control.checkpoint();
    try {
      auto result=produce(snapshot,[&] { return control.cancelled(); });
      control.checkpoint(); return result;
    } catch (...) { control.checkpoint(); throw; }
  }
  void reset(const freej_engine::Preparation &control) override {
    control.checkpoint(); last_source_=-1; picture_={};
    audio_reader_.reset(); audio_block_={}; last_audio_end_=-1;
  }
  freej_engine::PreparedAudio audio(const freej_engine::CompositionRequest &request,
      const freej_engine::SourceSnapshot &,const freej_engine::Preparation &control) override {
    if (!channels_) return {};
    PlayProgress::Phase progress("preparing source audio window",project_.source.input_path(),project_.audio_stream);
    progress.work("audio blocks",std::nullopt);
    std::uint64_t blocks=0;
    freej_engine::PreparedAudio result;
    result.channels=channels_;
    auto count=request.end_sample-request.first_sample;
    if (count<0 || std::uint64_t(count)>64*1024*1024/sizeof(float)/channels_)
      throw Error("unavailable_capability","/audio","requested PCM window exceeds 64 MiB");
    result.samples.resize(std::size_t(count)*channels_,0.0f);
    const auto origin=ceiling((project_.begin-project_.audio_origin)*Rational(project_.sample_rate));
    if (!audio_) {
      if (!audio_reader_ || request.first_sample<last_audio_end_) {
        audio_reader_=std::make_unique<AudioStreamReader>(project_.source.input_path(),project_.audio_stream,
            project_.begin,project_.finish,0,nullptr,[&] { control.checkpoint(); });
        audio_block_={};
      }
      last_audio_end_=request.end_sample;
      for (;;) {
        control.checkpoint();
        if (audio_block_.samples.empty() && !audio_reader_->next(audio_block_,[&] { control.checkpoint(); })) break;
        progress.update(++blocks);
        const auto &block=audio_block_;
        if (block.channels!=channels_ || block.sample_rate!=project_.sample_rate)
          throw Error("unavailable_capability","/audio","source PCM geometry changed during extraction");
        const auto first=ceiling((block.begin-project_.audio_origin)*Rational(project_.sample_rate))-origin;
        if (request.end_sample<=first) break;
        const auto begin=std::max(request.first_sample,first),end=std::min(request.end_sample,first+block.count());
        if (begin<end) std::copy(block.samples.begin()+(begin-first)*channels_,block.samples.begin()+(end-first)*channels_,
            result.samples.begin()+(begin-request.first_sample)*channels_);
        if (request.end_sample<first+block.count()) break;
        audio_block_={};
      }
      return result;
    }
    for (const auto &block:audio_->blocks) {
      control.checkpoint();
      progress.update(++blocks);
      if (block.channels!=channels_ || block.sample_rate!=project_.sample_rate)
        throw Error("unavailable_capability","/audio","source PCM geometry changed during extraction");
      auto first=ceiling((block.begin-project_.audio_origin)*Rational(project_.sample_rate))-origin;
      auto begin=std::max(request.first_sample,first),end=std::min(request.end_sample,first+block.count());
      if (begin<end) std::copy(block.samples.begin()+(begin-first)*channels_,block.samples.begin()+(end-first)*channels_,
          result.samples.begin()+(begin-request.first_sample)*channels_);
      if (request.end_sample<=first) break;
    }
    return result;
  }
private:
  freej_engine::FrameLease produce(const freej_engine::SourceSnapshot &snapshot,
                                 const std::function<bool()> &cancelled) {
    if (snapshot.frame!=last_source_) {
      picture_=read_picture(project_.source.path,project_.video_stream,project_.frames,snapshot.frame,false,cancelled,delivery_color_);
      last_source_=snapshot.frame;
    }
    if (picture_.width!=project_.width || picture_.height!=project_.height)
      throw Error("unavailable_capability","/canvas","source dimensions changed during extraction");
    auto result=std::make_shared<freej_engine::Frame>();
    result->layout={unsigned(picture_.width),unsigned(picture_.height),std::size_t(picture_.width)*4,
                   freej_engine::FrameFormat::rgba32};
    result->pixels.resize(std::size_t(picture_.width)*picture_.height);
    PlayProgress::Phase progress("packing picture",project_.source.input_path(),project_.video_stream);
    progress.work("pixels",result->pixels.size());
    for (std::size_t i=0;i<result->pixels.size();++i) {
      result->pixels[i]=0xff000000u|(std::uint32_t(picture_.rgb[i*3])<<16)|
          (std::uint32_t(picture_.rgb[i*3+1])<<8)|picture_.rgb[i*3+2];
      if ((i+1)%65536==0 || i+1==result->pixels.size()) progress.update(i+1);
    }
    return result;
  }
  const Project &project_;
  std::int64_t last_source_=-1;
  VideoPicture picture_;
  std::shared_ptr<const AudioData> audio_;
  std::unique_ptr<AudioStreamReader> audio_reader_;
  AudioBlock audio_block_;
  std::int64_t last_audio_end_=-1;
  bool delivery_color_;
  int channels_=0;
};

static_assert(std::atomic<std::sig_atomic_t>::is_always_lock_free);
std::atomic<std::sig_atomic_t> interrupted{0};
bool render_interrupted() { return interrupted.load(std::memory_order_relaxed)!=0; }
void interrupt(int) { interrupted.store(1,std::memory_order_relaxed); }
struct Signals {
#ifdef _WIN32
  using Handler=void(*)(int);
  Handler old_int,old_term;
  Signals() {
    interrupted.store(0,std::memory_order_relaxed);
    old_int=std::signal(SIGINT,interrupt);
    old_term=std::signal(SIGTERM,interrupt);
  }
  ~Signals() { std::signal(SIGINT,old_int); std::signal(SIGTERM,old_term); }
#else
  struct sigaction old_int{},old_term{};
  Signals() {
    interrupted.store(0,std::memory_order_relaxed);
    struct sigaction action{}; action.sa_handler=interrupt; sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT,&action,&old_int)<0) io_error("install interrupt handler");
    if (sigaction(SIGTERM,&action,&old_term)<0) { sigaction(SIGINT,&old_int,nullptr); io_error("install termination handler"); }
  }
  ~Signals() { sigaction(SIGINT,&old_int,nullptr); sigaction(SIGTERM,&old_term,nullptr); }
#endif
};
}

std::shared_ptr<freej_engine::CompositionSource> project_source(const Project &project) {
  return delivery_source(project,false);
}
std::shared_ptr<freej_engine::CompositionSource> review_picture_source(const Project &project,const SequenceLayout &layout,
    bool transparent) {
  return review_picture_source(project,layout,transparent,freej_media::DecodeUse::reference);
}
std::shared_ptr<freej_engine::CompositionSource> review_picture_source(const Project &project,const SequenceLayout &layout,
    bool transparent,freej_media::DecodeUse decode_use) {
  return effect_source(project,title_source(project,layout,pre_title_effect_source(project,
      sequence_source(project,layout,false,false,transparent,decode_use),layout.width,layout.height),transparent),
      layout.width,layout.height);
}
namespace {
std::shared_ptr<freej_engine::CompositionSource> source_with_audio(const Project &project,
    std::shared_ptr<const AudioData> audio,bool delivery_color) {
  if (project.sequence) {
    const auto &layout=project.layout();
    return effect_source(project,title_source(project,layout,pre_title_effect_source(project,
        sequence_source(project,layout,delivery_color),layout.width,layout.height)),layout.width,layout.height);
  }
  return effect_source(project,std::make_shared<ProjectSource>(project,std::move(audio),delivery_color));
}
}
std::shared_ptr<freej_engine::CompositionSource> delivery_source(const Project &project,bool delivery_color) {
  return source_with_audio(project,nullptr,delivery_color);
}
std::shared_ptr<freej_engine::CompositionSource> project_source(const Project &project,std::shared_ptr<const AudioData> audio) {
  return source_with_audio(project,std::move(audio),false);
}

std::size_t delivery_pixel(const DeliveryVideo &video,int x,int y) {
  switch (video.rotation) {
    case 90: return std::size_t(x)*video.height+video.height-1-y;
    case 180: return std::size_t(video.height-1-y)*video.width+video.width-1-x;
    case 270: return std::size_t(video.width-1-x)*video.height+y;
    default: return std::size_t(y)*video.width+x;
  }
}
static Json encode_range(const Project &p,const std::filesystem::path &output,std::int64_t first,std::int64_t end,
                         const std::function<bool()> &requested,DeliveryPreset preset,bool bind_identity,
                         const DeliveryTick &show_tick={},const std::function<void()> &check_show_inputs={},
                         std::stop_token interruption={},const ExportGpuOptions &gpu_options={}) {
  const std::function<bool()> cancelled=[&] {
    return interruption.stop_requested() || (requested && requested());
  };
  if (first<0 || end<=first || p.output_count()<end)
    throw Error("invalid_request","/frames","render interval is outside the project");
  const auto initial=p.request(first),last=p.request(end-1);
  const bool webm=webm_delivery(preset);
  const bool h264=preset==DeliveryPreset::h264;
  const bool yuv=webm || h264;
  const bool flac=preset==DeliveryPreset::ffv1_flac;
  const bool quality=preset==DeliveryPreset::webm_quality;
  const auto settings=validate_delivery(p,preset);
  if (p.sequence) require_sequence_scripts(p);
  const char *ineligible=nullptr;
  const bool wants_vulkan=gpu_options.mode==GpuMode::vulkan || gpu_options.mode==GpuMode::automatic;
  if (!show_tick && gpu_options.factory && wants_vulkan) {
    if (webm) ineligible="editor-color-policy";
    else if (!p.sequence) ineligible="editor-not-sequence";
    else {
      const auto *reason=sequence_preview_reason(p,p.layout(),false,true);
      if (std::strcmp(reason,"none")!=0) ineligible=reason;
    }
  }
  // The standalone show delivers an already completed CPU viewport.
  const auto gpu_choice=show_tick && wants_vulkan ? GpuChoice{false,false,"editor-show"} :
      choose_editor_gpu(gpu_options.mode,bool(gpu_options.factory),ineligible);
  if (gpu_choice.unavailable)
    throw Error("unavailable_capability","/gpu","editor GPU vulkan compiled out");
  const int smallest_dimension=std::min(settings.width,settings.height);
  // FFmpeg 6.x writes incorrect RGB samples for one-pixel FFV1 v3 dimensions.
  if (!yuv && smallest_dimension==1 && AV_VERSION_MAJOR(avcodec_version())==60)
    throw Error("unavailable_capability","/canvas","FFV1 reference export needs both dimensions to be at least two with FFmpeg 6");
  const auto *video_codec=avcodec_find_encoder_by_name(webm ? "libvpx-vp9" : "ffv1");
  const auto *audio_codec=avcodec_find_encoder_by_name(delivery_audio_encoder(preset));
  const char *format_name=webm ? "webm" : "matroska";
  auto final=destination(p,output);
  auto primaries=settings.primaries;
  auto transfer=settings.transfer;
  if (p.video_stream>=0) {
    const auto &source=p.source.streams[p.video_stream];
    if (!p.sequence && (number(source.at("width"))!=p.width || number(source.at("height"))!=p.height))
      throw Error("unavailable_capability","/canvas","reference extraction requires the source dimensions");
    const auto &aspect=source.at("sample_aspect");
    if (!webm && !p.sequence && ((number(aspect.at("num"))>0 && number(aspect.at("num"))!=number(aspect.at("den"))) ||
        (!source.at("rotation_degrees").null() && std::get<double>(source.at("rotation_degrees").value)!=0)))
      throw Error("unavailable_capability","/canvas","reference extraction requires square pixels without rotation");
    auto format=av_get_pix_fmt(text(source.at("pixel_format")).c_str());
    const auto *description=av_pix_fmt_desc_get(format);
    if (!description || description->comp[0].depth>8 ||
        text(source.at("color").at("transfer"))=="smpte2084" || text(source.at("color").at("transfer"))=="arib-std-b67")
      throw Error("unavailable_capability","/assets/0/path","reference extraction supports 8-bit SDR sources");
    primaries=static_cast<AVColorPrimaries>(av_color_primaries_from_name(text(source.at("color").at("primaries")).c_str()));
    transfer=static_cast<AVColorTransferCharacteristic>(av_color_transfer_from_name(text(source.at("color").at("transfer")).c_str()));
    if (int(primaries)<0) primaries=AVCOL_PRI_UNSPECIFIED;
    if (int(transfer)<0) transfer=AVCOL_TRC_UNSPECIFIED;
  }
  const AVRational clock=reference_clock(p);
  if ((last.end-last.begin)<Rational(1,1000))
    throw Error("unavailable_capability","/clips/0/range","final picture interval is shorter than the Matroska timestamp precision");
  AudioData audio;
  const int channels=delivery_channels(p);
  const bool has_audio=channels>0;
  if (has_audio && p.sample_at(p.finish-p.begin)==0)
    throw Error("unavailable_capability","/audio","expected a nonempty sample interval");
  if (p.audio_stream>=0) {
    const auto &stream=p.source.streams[p.audio_stream];
    if (number(stream.at("sample_rate"))!=p.sample_rate)
      throw Error("unavailable_capability","/audio/sample_rate","reference extraction currently requires the source sample rate");
    if (channels<1 || channels>8)
      throw Error("unavailable_capability","/audio","reference extraction requires 1..8 channels and a nonempty sample interval");
  }
  cancellation(cancelled);
  std::unique_ptr<freej_media::H264Writer> h264_writer;
  if (h264) {
    const auto *format=av_guess_format(format_name,nullptr,nullptr);
    try {
      h264_writer=std::make_unique<freej_media::H264Writer>(freej_media::H264Settings{
          settings.width,settings.height,{int(p.cadence.num),int(p.cadence.den)},clock,
          bool(format->flags&AVFMT_GLOBALHEADER)});
    } catch (const std::exception &error) {
      throw Error("unavailable_capability","/preset",error.what());
    }
  }
  cancellation(cancelled);
  const auto *gpu_nv12=h264 ? std::getenv("FREEJ_EDITOR_GPU_NV12") : nullptr;
  const bool prefer_nv12=gpu_nv12 && std::string_view(gpu_nv12)=="1";
  auto gpu=gpu_choice.use_vulkan ? gpu_options.factory(prefer_nv12) : nullptr;
  PendingFile pending(final);
  Output mux;
  checked(avformat_alloc_output_context2(&mux.context,nullptr,format_name,pending.temp.string().c_str()),"allocate delivery muxer");
  if (!mux.context) throw std::bad_alloc();
  mux.context->flags|=AVFMT_FLAG_BITEXACT;
  Json identity;
  if (bind_identity || show_tick)
    checked(av_dict_set(&mux.context->metadata,"FREEJ_DELIVERY_PRESET",delivery_name(preset),0),"tag delivery preset");
  if (bind_identity) {
    identity=delivery_identity(p);
    checked(av_dict_set(&mux.context->metadata,"FREEJ_DELIVERY_IDENTITY",identity_digest(identity).c_str(),0),"tag delivery identity");
    checked(av_dict_set(&mux.context->metadata,"FREEJ_DELIVERY_IDENTITY_VERSION","2",0),"tag delivery identity version");
    checked(av_dict_set(&mux.context->metadata,"FREEJ_DELIVERY_VIEW",p.picture_view().dump().c_str(),0),"tag delivery view");
  }
  Encoder video;
  if (h264_writer) {
    try { h264_writer->bind(*mux.context); }
    catch (const std::exception &error) { throw Error("output_error","/output",error.what()); }
  } else {
    video.context.reset(avcodec_alloc_context3(video_codec));
    if (!video.context || !video.packet) throw std::bad_alloc();
    video.stream=avformat_new_stream(mux.context,nullptr);
    if (!video.stream) throw std::bad_alloc();
    auto *vc=video.context.get();
    vc->width=settings.width; vc->height=settings.height; vc->pix_fmt=webm ? AV_PIX_FMT_YUV420P : AV_PIX_FMT_BGR0;
    vc->time_base=clock; vc->framerate={int(p.cadence.num),int(p.cadence.den)};
    vc->sample_aspect_ratio={int(settings.sample_aspect.num),int(settings.sample_aspect.den)};
    vc->color_range=webm ? AVCOL_RANGE_MPEG : AVCOL_RANGE_JPEG;
    vc->colorspace=webm ? AVCOL_SPC_BT709 : AVCOL_SPC_RGB;
    vc->color_primaries=primaries;
    vc->color_trc=transfer;
    vc->thread_count=1; vc->flags|=AV_CODEC_FLAG_BITEXACT;
    if (webm) {
      vc->color_primaries=settings.primaries; vc->color_trc=settings.transfer;
      vc->gop_size=120; vc->bit_rate=0;
      checked(av_opt_set_int(vc->priv_data,"crf",quality ? 14 : 20,0),"set VP9 quality");
      checked(av_opt_set_int(vc->priv_data,"lag-in-frames",0,0),"disable VP9 lookahead");
      checked(av_opt_set_int(vc->priv_data,"auto-alt-ref",0,0),"disable VP9 alternate references");
      checked(av_opt_set_int(vc->priv_data,"cpu-used",4,0),"set VP9 speed");
    } else {
      vc->level=3;
      // Default FFV1 v3 slice geometry can lose pixels on a very small canvas.
      if (smallest_dimension<4) vc->slices=1;
    }
    if (mux.context->oformat->flags&AVFMT_GLOBALHEADER) vc->flags|=AV_CODEC_FLAG_GLOBAL_HEADER;
    checked(avcodec_open2(vc,video_codec,nullptr),"open delivery video encoder");
    video.stream->time_base=vc->time_base; video.stream->avg_frame_rate=vc->framerate;
    if (webm) video.stream->sample_aspect_ratio=vc->sample_aspect_ratio;
    checked(avcodec_parameters_from_context(video.stream->codecpar,vc),"copy video encoder parameters");
  }
  Encoder sound;
  if (has_audio) {
    sound.context.reset(avcodec_alloc_context3(audio_codec));
    if (!sound.context || !sound.packet) throw std::bad_alloc();
    sound.stream=avformat_new_stream(mux.context,nullptr);
    if (!sound.stream) throw std::bad_alloc();
    auto *ac=sound.context.get();
    ac->time_base={1,p.sample_rate}; ac->sample_rate=p.sample_rate; ac->sample_fmt=AV_SAMPLE_FMT_FLT;
    av_channel_layout_default(&ac->ch_layout,channels);
    if (flac) {
      ac->sample_fmt=AV_SAMPLE_FMT_S32;
      ac->bits_per_raw_sample=flac_sample_bits;
    }
    if (webm) {
      ac->bit_rate=quality ? (channels==1 ? 128000 : 192000) : (channels==1 ? 96000 : 160000);
      checked(av_opt_set(ac->priv_data,"application","audio",0),"set Opus application");
      checked(av_opt_set(ac->priv_data,"frame_duration","20",0),"set Opus packet duration");
      sound.use_codec_timing=true;
    }
    ac->flags|=AV_CODEC_FLAG_BITEXACT;
    if (mux.context->oformat->flags&AVFMT_GLOBALHEADER) ac->flags|=AV_CODEC_FLAG_GLOBAL_HEADER;
    checked(avcodec_open2(ac,audio_codec,nullptr),"open delivery audio encoder");
    if (webm && (ac->frame_size!=960 || ac->initial_padding!=312))
      throw Error("unavailable_capability","/audio/encoder_delay","libopus does not supply the preset's 960-sample packets and 312-sample lookahead");
    sound.stream->time_base=ac->time_base;
    checked(avcodec_parameters_from_context(sound.stream->codecpar,ac),"copy PCM parameters");
  }
  checked(avio_open(&mux.context->pb,pending.temp.string().c_str(),AVIO_FLAG_WRITE),"open reference temporary output");
  checked(avformat_write_header(mux.context,nullptr),"write reference header");
  Frame frame;
  auto *vc=video.context.get();
  if (vc) {
    frame.reset(av_frame_alloc());
    if (!frame) throw std::bad_alloc();
    frame->format=vc->pix_fmt; frame->width=vc->width; frame->height=vc->height;
    frame->color_range=vc->color_range; frame->colorspace=vc->colorspace;
    frame->color_primaries=vc->color_primaries; frame->color_trc=vc->color_trc;
    frame->sample_aspect_ratio=vc->sample_aspect_ratio; frame->chroma_location=vc->chroma_sample_location;
    checked(av_frame_get_buffer(frame.get(),32),"allocate reference picture");
  }
  Frame rgb;
  Scaler scaler(nullptr,sws_freeContext);
  if (webm) {
    rgb.reset(av_frame_alloc());
    if (!rgb) throw std::bad_alloc();
    rgb->format=AV_PIX_FMT_BGR0; rgb->width=vc->width; rgb->height=vc->height;
    checked(av_frame_get_buffer(rgb.get(),32),"allocate RGB staging picture");
    scaler.reset(sws_getContext(vc->width,vc->height,AV_PIX_FMT_BGR0,vc->width,vc->height,vc->pix_fmt,
        SWS_BICUBIC|SWS_BITEXACT,nullptr,nullptr,nullptr));
    if (!scaler) throw Error("unavailable_capability","/video/color","cannot convert RGB to delivery pixel format");
    const auto *matrix=sws_getCoefficients(SWS_CS_ITU709);
    checked(sws_setColorspaceDetails(scaler.get(),matrix,1,matrix,0,0,1<<16,1<<16),"configure limited-range BT.709");
  }
  Frame pcm(av_frame_alloc());
  if (!pcm) throw std::bad_alloc();
  std::int64_t next_sample=initial.first_sample;
  std::int64_t written_samples=0;
  std::vector<float> pending_audio;
  const bool buffer_audio=webm || flac;
  const int packet_samples=buffer_audio && has_audio ? sound.context->frame_size : 4096;
  if (packet_samples<=0) throw Error("unavailable_capability","/audio","delivery encoder has no fixed sample block size");
  auto write_pcm=[&](const float *samples,int count) {
    pcm->format=sound.context->sample_fmt; pcm->sample_rate=p.sample_rate;
    checked(av_channel_layout_copy(&pcm->ch_layout,&sound.context->ch_layout),"copy channel layout");
    pcm->nb_samples=count;
    checked(av_frame_get_buffer(pcm.get(),0),"allocate PCM");
    const auto sample_count=std::size_t(count)*channels;
    if (flac) {
      // FFmpeg takes signed 24-bit values left-aligned in 32-bit words.
      auto *integer=reinterpret_cast<std::int32_t *>(pcm->data[0]);
      std::transform(samples,samples+sample_count,integer,[](float sample) {
        return flac_sample(sample)*(1<<(32-flac_sample_bits));
      });
    } else std::copy_n(samples,sample_count,reinterpret_cast<float *>(pcm->data[0]));
    pcm->pts=written_samples; pcm->duration=count;
    sound.write(mux.context,pcm.get());
    written_samples+=count; av_frame_unref(pcm.get());
  };
  auto emit_audio=[&](const freej_engine::CompletedComposition &tick) {
    if (!sound.context) return;
    if (next_sample!=tick.request.first_sample || tick.audio.channels!=channels)
      throw Error("output_error","/audio","completed composition has a discontinuous PCM span");
    const auto target=tick.request.end_sample;
    while (next_sample<target) {
      cancellation(cancelled);
      const auto *samples=tick.audio.samples.data()+(next_sample-tick.request.first_sample)*channels;
      const int count=int(std::min<std::int64_t>(packet_samples-pending_audio.size()/channels,target-next_sample));
      if (buffer_audio) {
        pending_audio.insert(pending_audio.end(),samples,samples+std::size_t(count)*channels);
        if (pending_audio.size()==std::size_t(packet_samples)*channels) {
          write_pcm(pending_audio.data(),packet_samples);
          pending_audio.clear();
        }
      } else write_pcm(samples,count);
      next_sample+=count;
    }
  };
  freej_engine::CompositionOptions scheduling;
  scheduling.workers=4; scheduling.interrupted=cancelled;
  scheduling.interruption=interruption;
  scheduling.request_at=[&](std::int64_t n,const auto &r) { return p.request(n,r.epoch); };
  cancellation(cancelled);
  std::unique_ptr<freej_engine::CompositionClock> composition;
  if (gpu) {
    composition=sequence_preview_clock(p,p.layout(),scheduling,false,true,true,ExportGpu::max_in_flight);
  }
  if (!show_tick && !composition) {
    if (p.audio_stream>=0) audio=read_audio(p.source.path,p.audio_stream,p.begin,p.finish);
    composition=std::make_unique<freej_engine::CompositionClock>(
        std::vector{source_with_audio(p,std::make_shared<const AudioData>(std::move(audio)),webm)},
        std::vector<freej_engine::CompositionView>{{unsigned(p.width),unsigned(p.height),{0}}},scheduling);
  }
  std::int64_t gpu_frames=0,cpu_fallback_frames=0,next_submit=first;
  freej_engine::CompositionLease waiting;
  ExportGpu::Picture gpu_picture;
  auto &gpu_pixels=gpu_picture.bytes;
  const auto rgb_bytes=std::uint64_t(settings.width)*settings.height*4;
  for (std::int64_t n=first;n<end;++n) {
    cancellation(cancelled);
    gpu_picture.cpu_pixels.reset();
    freej_engine::CompositionLease saved_edit;
    freej_engine::CompletedComposition show;
    try {
      if (show_tick) show=show_tick(p.request(n));
      else if (gpu) {
        while (next_submit<end && gpu->can_submit()) {
          cancellation(cancelled);
          if (!waiting) waiting=composition->evaluate(p.request(next_submit));
          cancellation(cancelled);
          if (!gpu->submit(waiting)) break;
          waiting.reset();
          ++next_submit;
        }
        cancellation(cancelled);
        saved_edit=gpu->receive(gpu_picture,true,cancelled);
        const auto stride=gpu_picture.nv12_stride;
        const auto &cpu_picture=gpu_picture.cpu_pixels;
        const bool valid_picture=cpu_picture ?
            !stride && cpu_picture->layout.width==unsigned(settings.width) &&
              cpu_picture->layout.height==unsigned(settings.height) && cpu_picture->pixels.size()==rgb_bytes/4 :
            stride ?
            prefer_nv12 && stride>=unsigned(settings.width) && stride<=unsigned(std::numeric_limits<int>::max()) &&
              gpu_pixels.size()==std::uint64_t(stride)*(settings.height+settings.height/2) :
            gpu_pixels.size()==rgb_bytes;
        if (!saved_edit || saved_edit->request!=p.request(n) || !valid_picture)
          throw Error("output_error","/gpu","unexpected Vulkan export picture");
        if (cpu_picture) ++cpu_fallback_frames;
        else ++gpu_frames;
      } else saved_edit=composition->evaluate(p.request(n));
    } catch (const freej_engine::CompositionFailure &failure) {
      throw Error(failure.code==freej_engine::CompositionError::cancelled ? "interrupted" : "output_error","/output",failure.what());
    }
    const auto &completed=show_tick ? show : *saved_edit;
    const auto &tick=completed.request;

    cancellation(cancelled);
    const auto pts=(tick.begin-initial.begin)*Rational(clock.den);
    const auto duration=(tick.end-tick.begin)*Rational(clock.den);
    if (pts.den!=1 || duration.den!=1)
      throw Error("unavailable_capability","/cadence","encoder clock cannot represent this output interval");
    if (h264_writer) {
      namespace observation = freej_engine::observation;
      try {
        {
          using namespace freej_media;
          const auto stride=gpu_picture.nv12_stride;
          observation::Phase packing(observation::Stage::pack, {std::uint64_t(n), stride ? rgb_bytes/8*3 : rgb_bytes});
          H264Picture picture{H264PixelFormat::rgba,H264Color::bt709_full_rgb,
                              settings.width,settings.height,{}};
          if (stride) {
            const auto buffer=std::span<const unsigned char>(gpu_pixels);
            const auto uv_offset=std::size_t(stride)*settings.height;
            picture.format=H264PixelFormat::nv12;
            picture.color=H264Color::bt709_limited_yuv;
            picture.planes={H264Plane{buffer.first(uv_offset),int(stride)},
                            H264Plane{buffer.subspan(uv_offset),int(stride)}};
          } else if (gpu && !gpu_picture.cpu_pixels) {
            picture.planes[0]={{gpu_pixels.data(),gpu_pixels.size()},settings.width*4};
          } else {
            // Composed pixels are 0xAARRGGBB words. Alpha is ignored by H.264.
            const auto &view=*(gpu_picture.cpu_pixels ? gpu_picture.cpu_pixels : completed.views.front());
            if (view.layout.width!=unsigned(settings.width) || view.layout.height!=unsigned(settings.height) ||
                view.layout.stride_bytes>std::numeric_limits<int>::max())
              throw std::runtime_error("invalid H.264 composition raster");
            picture.format=std::endian::native==std::endian::little ? H264PixelFormat::bgr0 : H264PixelFormat::argb;
            picture.planes[0]={{reinterpret_cast<const std::uint8_t *>(view.pixels.data()),
                                view.pixels.size()*sizeof(view.pixels.front())},int(view.layout.stride_bytes)};
          }
          h264_writer->prepare(picture);
        }
        cancellation(cancelled);
        observation::Phase writing(observation::Stage::writer, {std::uint64_t(n), rgb_bytes/8*3});
        h264_writer->write(pts.num,duration.num);
      } catch (const Error &) { throw; }
      catch (const std::exception &error) { throw Error("output_error","/output",error.what()); }
      cancellation(cancelled);
      emit_audio(completed);
      continue;
    }

    checked(av_frame_make_writable(frame.get()),"prepare reference picture");
    auto *pixels=webm ? rgb.get() : frame.get();
    {
      freej_engine::observation::Phase packing(freej_engine::observation::Stage::pack,
        {std::uint64_t(n), rgb_bytes});
      if (gpu && !gpu_picture.cpu_pixels) {
        const auto *rgba=gpu_pixels.data();
        for (int y=0;y<settings.height;++y) {
          auto *out=pixels->data[0]+y*pixels->linesize[0];
          for (int x=0;x<settings.width;++x,rgba+=4,out+=4) {
            out[0]=rgba[2]; out[1]=rgba[1]; out[2]=rgba[0]; out[3]=0;
          }
        }
      } else {
        const auto &view=*(gpu_picture.cpu_pixels ? gpu_picture.cpu_pixels : completed.views.front());
        for (int y=0;y<settings.height;++y) for (int x=0;x<settings.width;++x) {
          auto *out=pixels->data[0]+y*pixels->linesize[0]+x*4;
          auto in=view.pixels[delivery_pixel(settings,x,y)];
          out[0]=in&255; out[1]=(in>>8)&255; out[2]=(in>>16)&255; out[3]=0;
        }
      }
    }
    if (webm && sws_scale(scaler.get(),rgb->data,rgb->linesize,0,rgb->height,frame->data,frame->linesize)!=vc->height)
      throw Error("output_error","/video/color","RGB conversion did not produce the complete delivery picture");
    frame->pts=pts.num; frame->duration=duration.num;
    cancellation(cancelled);
    {
      namespace observation = freej_engine::observation;
      const bool measured = observation::active.load() != nullptr;
      const int bytes = measured ? av_image_get_buffer_size(AVPixelFormat(frame->format), frame->width, frame->height, 1) : -1;
      observation::FrameWork work{std::uint64_t(n), {}};
      if (bytes >= 0) work.payload_bytes = std::uint64_t(bytes);
      observation::Phase writing(observation::Stage::writer, work, measured);
      if (bytes < 0) writing.count(observation::Counter::calls, 1);
      video.write(mux.context,frame.get());
    }
    cancellation(cancelled);
    emit_audio(completed);
  }
  cancellation(cancelled);
  const auto gpu_stats=gpu ? gpu->stats() : std::nullopt;
  const auto gpu_draws=gpu ? gpu->submitted_draws() : 0;
  if (gpu) {
    if (next_submit!=end || waiting)
      throw Error("output_error","/gpu","Vulkan export did not submit the complete range");
    composition.reset();
    gpu.reset();
  }
  cancellation(cancelled);
  if (h264_writer) {
    try { h264_writer->finish(); }
    catch (const std::exception &error) { throw Error("output_error","/output",error.what()); }
  } else video.write(mux.context,nullptr);
  cancellation(cancelled);
  if (sound.context) {
    if (next_sample!=last.end_sample) throw Error("output_error","/audio","composition omitted final PCM samples");
    if (!pending_audio.empty()) {
      write_pcm(pending_audio.data(),int(pending_audio.size()/channels));
      cancellation(cancelled);
    }
    sound.write(mux.context,nullptr);
  }
  cancellation(cancelled);
  checked(av_write_trailer(mux.context),"drain reference muxer");
  cancellation(cancelled);
  avio_flush(mux.context->pb);
  checked(mux.context->pb->error,"flush reference output");
  checked(avio_closep(&mux.context->pb),"close reference output");
  if (check_show_inputs) check_show_inputs();
  else if (bind_identity) {
    check_delivery_inputs(p);
    if (identity_digest(delivery_identity(p))!=identity_digest(identity))
      throw Error("media_error","/layout","layout inputs changed during delivery; destination preserved");
  }
  else {
    // Clip previews can use a temporary in-memory proposal document.
    if (!p.source.path.empty() && digest_file(p.source.path)!=p.source.digest)
      throw Error("media_error","/assets/0/path","source changed during extraction; destination preserved");
    for (const auto &clip:p.clips) if (digest_file(clip.source.path)!=clip.source.digest)
      throw Error("media_error","/assets","sequence source changed during extraction; destination preserved");
    check_geometry_cue_inputs(p);
  }
  cancellation(cancelled);
  Json result=Json::Object{{"ok",true},{"version",p.sequence ? 2 : 1},{"output",final.string()},
      {"scheduler",show_tick ? "show" : "timeline"},
      {"container",format_name},{"video_codec",webm ? "vp9" : h264 ? "h264" : "ffv1"},{"pixel_format",yuv ? "yuv420p" : "bgr0"},
      {"audio_codec",has_audio ? Json(webm ? "opus" : delivery_audio_encoder(preset)) : Json()},
      {"frames",end-first},{"samples",has_audio ? Json(last.end_sample-initial.first_sample) : Json(0)},
      {"first_frame",first},{"end_frame",end},{"first_sample",initial.first_sample},{"end_sample",last.end_sample},
      {"duration",(last.end-initial.begin).json()},{"timestamp_quantum",Rational(1,1000).json()},
      {"source_sha256",p.source.path.empty() ? Json() : Json(p.source.digest)},{"view",p.picture_view()}};
  auto &fields=std::get<Json::Object>(result.value);
  fields["composition"]=gpu_frames ? "vulkan" : "cpu";
  fields["composition_gpu_frames"]=gpu_frames;
  if(cpu_fallback_frames)fields["composition_cpu_fallback_frames"]=cpu_fallback_frames;
  fields["composition_gpu_draws"]=std::int64_t(gpu_draws);
  if (gpu_stats) {
    fields["composition_gpu_peak_bytes"]=std::int64_t(gpu_stats->peak_bytes);
    fields["composition_gpu_budget_bytes"]=std::int64_t(gpu_stats->budget_bytes);
    fields["composition_gpu_peak_in_flight"]=std::int64_t(gpu_stats->peak_in_flight);
    fields["composition_gpu_completion_stalls"]=std::int64_t(gpu_stats->completion_stalls);
    fields["composition_gpu_admission_stalls"]=std::int64_t(gpu_stats->admission_stalls);
    fields["composition_gpu_nv12_frames"]=std::int64_t(gpu_stats->nv12_frames);
    fields["composition_gpu_readback_logical_bytes"]=std::int64_t(gpu_stats->readback_logical_bytes);
    fields["composition_gpu_readback_bytes"]=std::int64_t(gpu_stats->readback_bytes);
    fields["composition_gpu_readback_copy_bytes"]=std::int64_t(gpu_stats->copied_bytes);
    fields["composition_gpu_source_upload_bytes"]=std::int64_t(gpu_stats->source_upload_bytes);
  }
  if (gpu_choice.reason) fields["composition_reason"]=gpu_choice.reason;
  fields["video_encoder"]=h264_writer ? h264_writer->name() : vc->codec->name;
  if (h264_writer) {
    // ExportGpu hands off host bytes. SDL's public GPU API does not export
    // the compositor texture or a completion signal for a foreign encoder.
    if (gpu_frames) fields["video_encoder_surface_share_reason"]="sdl-gpu-public-export-unavailable";
    const auto &stats=h264_writer->stats();
    fields["video_encoder_submitted_frames"]=stats.submitted;
    fields["video_encoder_nv12_input_copy_bytes"]=stats.nv12_input_copy_bytes;
    fields["video_encoder_vaapi_uploads"]=stats.vaapi_uploads;
    fields["video_encoder_vaapi_upload_bytes"]=stats.vaapi_upload_bytes;
    fields["video_encoder_vaapi_upload_ns"]=stats.vaapi_upload_ns;
  }
  if (p.sequence) std::get<Json::Object>(result.value)["sources"]=sequence_report(p).at("resolved").at("sources");
  if (bind_identity || show_tick) {
    fields["preset"]=delivery_name(preset);
    if (bind_identity) fields["identity"]=std::move(identity);
  }
  cancellation(cancelled);
  pending.publish(cancelled);
  return result;
}

void check_render_destination(const Project &project,const std::filesystem::path &output) {
  destination(project,output);
}

Json render_show_delivery(const Project &project,const std::filesystem::path &output,DeliveryPreset preset,
                          const DeliveryTick &tick,const std::function<void()> &check_inputs,
                          const std::function<bool()> &cancelled,GpuMode gpu_mode) {
  return encode_range(project,output,0,project.output_count(),cancelled,preset,false,tick,check_inputs,{},{gpu_mode});
}

Json render(const Project &p,const std::filesystem::path &output,const std::function<bool()> &cancelled,
            DeliveryPreset preset,const ExportGpuOptions &gpu) {
  return encode_range(p,output,0,p.output_count(),cancelled,preset,true,{},{},{},gpu);
}
Json render_range(const Project &p,const std::filesystem::path &output,std::int64_t first,std::int64_t end,
                  const std::function<bool()> &cancelled,std::stop_token interruption,const ExportGpuOptions &gpu) {
  return encode_range(p,output,first,end,cancelled,DeliveryPreset::reference,false,{},{},interruption,gpu);
}
Json render_command(const Project &project,const std::filesystem::path &output) {
  return render_command(project,output,DeliveryPreset::reference);
}
Json render_command(const Project &project,const std::filesystem::path &output,DeliveryPreset preset,
                    const ExportGpuOptions &gpu) {
  Signals signals;
  freej_engine::InterruptWatcher watch(project.allow_scripts,render_interrupted);
  return encode_range(project,output,0,project.output_count(),render_interrupted,preset,true,{},{},watch.token(),gpu);
}
Json preview_command(const Project &project,const std::filesystem::path &output,const std::string &cut,std::int64_t context) {
  return preview_edge_command(project,output,cut,context,"start");
}
Json preview_edge_command(const Project &project,const std::filesystem::path &output,const std::string &cut,
                          std::int64_t context,const std::string &edge,const ExportGpuOptions &gpu) {
  Signals signals;
  freej_engine::InterruptWatcher watch(project.allow_scripts,render_interrupted);
  return preview_edge(project,output,cut,context,render_interrupted,edge,watch.token(),gpu);
}
}
