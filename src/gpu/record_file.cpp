#include "record_file.h"
#include <condition_variable>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <limits>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <unistd.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/hwcontext.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}
namespace freej_gpu {
namespace {
void checked(int result,const char *op) {
  if(result>=0)return;
  char text[AV_ERROR_MAX_STRING_SIZE];av_strerror(result,text,sizeof(text));
  throw std::runtime_error(std::string(op)+": "+text);
}
std::uint64_t elapsed(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count();
}
}
struct RecordingFile::State {
  RecordingFileOptions options;
  RecordingConfig config;
  AVFormatContext *mux=nullptr;
  AVCodecContext *video=nullptr,*audio=nullptr;
  AVStream *vs=nullptr,*as=nullptr;
  AVBufferRef *device=nullptr,*pool=nullptr;
  AVFrame *yuv=nullptr,*hw=nullptr,*pcm=nullptr;
  AVPacket *packet=nullptr;
  SwsContext *scaler=nullptr;
  std::filesystem::path final,temp;
  bool software=false,prepared=false,opened=false,finishing=false,done=false,acknowledged=false,stopping=false,inflight=false,published=false;
  mutable std::mutex mutex;
  std::condition_variable cv;
  std::thread worker;
  std::unique_ptr<RecordedFrame> pending;
  std::string failure;
  Stats observations;
  std::uint64_t progress=0,last_id=0;
  std::map<std::int64_t,std::int64_t> durations;
  std::int64_t audio_end=0;
  explicit State(RecordingFileOptions o):options(std::move(o)){}
  ~State() {release();if(!temp.empty())::unlink(temp.c_str());}
  void fail(const std::string &text) {std::lock_guard lock(mutex);if(failure.empty())failure=text;cv.notify_all();}
  void fault(const char *point) {
#ifdef FREEJ_GPU_TESTING
    if(options.test_fault==point)throw std::runtime_error(std::string("injected recording ")+point);
    if(options.test_fault==std::string("sigterm-")+point)::raise(SIGTERM);
    if(options.test_fault==std::string("sigint-")+point)::raise(SIGINT);
#else
    (void)point;
#endif
  }
  void validate_destination() {
    std::error_code ec;
    if(options.destination.empty() || options.destination.extension()!=".mkv")
      throw std::runtime_error("VA-API recording requires an explicit .mkv destination");
    auto path=std::filesystem::absolute(options.destination);
    auto parent=std::filesystem::canonical(path.parent_path(),ec);
    if(ec || !std::filesystem::is_directory(parent))throw std::runtime_error("recording parent directory is unavailable");
    final=parent/path.filename();
    auto status=std::filesystem::symlink_status(final,ec);
    if(std::filesystem::exists(status) && !std::filesystem::is_regular_file(status))
      throw std::runtime_error("recording destination must be a regular file without a symlink");
    for(const auto &input:options.inputs) {
      if(input.empty())continue;
      auto canonical=std::filesystem::weakly_canonical(input,ec);
      if((!ec && canonical==final) || std::filesystem::equivalent(final,input,ec))
        throw std::runtime_error("recording must not replace a source asset or show script");
    }
  }
  void release() noexcept {
    if(mux) {if(mux->pb)avio_closep(&mux->pb);avformat_free_context(mux);mux=nullptr;}
    avcodec_free_context(&video);avcodec_free_context(&audio);
    av_frame_free(&yuv);av_frame_free(&hw);av_frame_free(&pcm);av_packet_free(&packet);
    av_buffer_unref(&pool);av_buffer_unref(&device);sws_freeContext(scaler);scaler=nullptr;
  }
  bool prepare(const RecordingConfig &c) {
    if(prepared || mux || opened)throw std::runtime_error("recording preflight is single use");
    config=c;validate_destination();
    if(c.live || !c.width || !c.height || c.width%2 || c.height%2 || c.width>4096 || c.height>4096 ||
       std::uint64_t(c.width)*c.height*4>32*1024*1024 || c.byte_limit>32*1024*1024 ||
       !c.byte_limit || c.time_base_num<=0 || c.time_base_den<=0 ||
       (c.format!=freej_engine::FrameFormat::bgra32 && c.format!=freej_engine::FrameFormat::rgba32 && c.format!=freej_engine::FrameFormat::argb32) ||
       c.time_base_num>std::numeric_limits<int>::max() || c.time_base_den>std::numeric_limits<int>::max() ||
       c.channels>2 || (c.channels && (c.sample_rate<8000 || c.sample_rate>192000)))
      throw std::runtime_error("recording requires file policy, even dimensions <=4096, <=32 MiB staging and mono/stereo PCM");
    const auto pixels=std::uint64_t(c.width)*c.height*4;
    if(pixels>c.byte_limit)throw std::runtime_error("recording image exceeds staging budget");
    if(c.channels) {
      // One clock tick is the shortest possible positive video interval.
      // Divide the remaining budget before multiplying channels/sample bytes.
      const auto samples=(std::uint64_t(c.sample_rate)*c.time_base_num+c.time_base_den-1)/c.time_base_den;
      if(samples>(c.byte_limit-pixels)/sizeof(float)/c.channels)
        throw std::runtime_error("recording rational audio minimum exceeds staging budget");
    }
    const char *name="h264_vaapi";
#ifdef FREEJ_GPU_TESTING
    if(!options.test_encoder.empty()) {name=options.test_encoder.c_str();software=true;}
#endif
    auto *codec=avcodec_find_encoder_by_name(name);
    if(!codec)throw std::runtime_error(std::string("recording encoder unavailable: ")+name+" (use a compatibility FFmpeg build with VA-API support)");
    checked(avformat_alloc_output_context2(&mux,nullptr,"matroska",nullptr),"allocate recording muxer");
    video=avcodec_alloc_context3(codec);if(!video)throw std::bad_alloc();
    video->width=c.width;video->height=c.height;video->time_base={int(c.time_base_num),int(c.time_base_den)};
    video->framerate={0,1};video->thread_count=1;video->bit_rate=8000000;video->gop_size=50;
    video->pix_fmt=software?AV_PIX_FMT_YUV420P:AV_PIX_FMT_VAAPI;
    video->color_range=AVCOL_RANGE_MPEG;video->colorspace=AVCOL_SPC_BT709;
    video->color_primaries=AVCOL_PRI_BT709;video->color_trc=AVCOL_TRC_BT709;
    video->sample_aspect_ratio={1,1};
    if(mux->oformat->flags&AVFMT_GLOBALHEADER)video->flags|=AV_CODEC_FLAG_GLOBAL_HEADER;
    if(!software) {
      checked(av_hwdevice_ctx_create(&device,AV_HWDEVICE_TYPE_VAAPI,options.device.empty()?nullptr:options.device.c_str(),nullptr,0),"VA-API recording device");
      pool=av_hwframe_ctx_alloc(device);if(!pool)throw std::bad_alloc();
      auto *frames=reinterpret_cast<AVHWFramesContext*>(pool->data);
      frames->format=AV_PIX_FMT_VAAPI;frames->sw_format=AV_PIX_FMT_NV12;
      frames->width=c.width;frames->height=c.height;frames->initial_pool_size=6;
      checked(av_hwframe_ctx_init(pool),"VA-API recording frame pool");
      video->hw_frames_ctx=av_buffer_ref(pool);if(!video->hw_frames_ctx)throw std::bad_alloc();
      checked(av_opt_set_int(video->priv_data,"async_depth",2,0),"bound VA-API queue");
      video->max_b_frames=0;
    } else {
#ifdef FREEJ_GPU_TESTING
      if(options.test_encoder=="libvpx-vp9") {
        checked(av_opt_set_int(video->priv_data,"lag-in-frames",8,0),"test delayed encoder");
      }
#endif
    }
    checked(avcodec_open2(video,codec,nullptr),"open recording encoder");
    vs=avformat_new_stream(mux,nullptr);if(!vs)throw std::bad_alloc();
    vs->time_base=video->time_base;checked(avcodec_parameters_from_context(vs->codecpar,video),"recording video parameters");
    if(c.channels) {
      auto *pcm_codec=avcodec_find_encoder_by_name("pcm_f32le");if(!pcm_codec)throw std::runtime_error("recording PCM encoder unavailable");
      audio=avcodec_alloc_context3(pcm_codec);if(!audio)throw std::bad_alloc();
      audio->sample_fmt=AV_SAMPLE_FMT_FLT;audio->sample_rate=c.sample_rate;audio->time_base={1,int(c.sample_rate)};
      av_channel_layout_default(&audio->ch_layout,c.channels);audio->thread_count=1;
      if(mux->oformat->flags&AVFMT_GLOBALHEADER)audio->flags|=AV_CODEC_FLAG_GLOBAL_HEADER;
      checked(avcodec_open2(audio,pcm_codec,nullptr),"open recording PCM");
      as=avformat_new_stream(mux,nullptr);if(!as)throw std::bad_alloc();as->time_base=audio->time_base;
      checked(avcodec_parameters_from_context(as->codecpar,audio),"recording PCM parameters");
    }
    auto input=c.format==freej_engine::FrameFormat::bgra32?AV_PIX_FMT_BGRA:
      c.format==freej_engine::FrameFormat::argb32?AV_PIX_FMT_ARGB:AV_PIX_FMT_RGBA;
    scaler=sws_getContext(c.width,c.height,input,c.width,c.height,software?AV_PIX_FMT_YUV420P:AV_PIX_FMT_NV12,
        SWS_BILINEAR|SWS_ACCURATE_RND|SWS_BITEXACT,nullptr,nullptr,nullptr);
    if(!scaler)throw std::runtime_error("recording RGB conversion unavailable");
    checked(sws_setColorspaceDetails(scaler,sws_getCoefficients(SWS_CS_ITU709),1,sws_getCoefficients(SWS_CS_ITU709),0,0,1<<16,1<<16),"recording limited BT.709 matrix");
    yuv=av_frame_alloc();hw=av_frame_alloc();pcm=av_frame_alloc();packet=av_packet_alloc();
    if(!yuv || !hw || !pcm || !packet)throw std::bad_alloc();
    yuv->format=software?AV_PIX_FMT_YUV420P:AV_PIX_FMT_NV12;yuv->width=c.width;yuv->height=c.height;
    checked(av_frame_get_buffer(yuv,32),"recording staging frame");
    fault("preflight");prepared=true;return true;
  }
  int receive(AVCodecContext *codec,AVStream *stream,bool video_packets) {
    int status;
    while((status=avcodec_receive_packet(codec,packet))>=0) {
      fault("receive");
      if(video_packets) {
        auto it=durations.find(packet->pts);if(it==durations.end())throw std::runtime_error("recording lost resolved packet identity");
        const auto start=av_rescale_q_rnd(packet->pts,video->time_base,stream->time_base,AV_ROUND_NEAR_INF);
        const auto end=av_rescale_q_rnd(packet->pts+it->second,video->time_base,stream->time_base,AV_ROUND_NEAR_INF);
        av_packet_rescale_ts(packet,video->time_base,stream->time_base);
        if(start<0 || end<=start)throw std::runtime_error("recording muxer clock collapses output interval");
        packet->pts=start;packet->duration=end-start;durations.erase(it);
      } else av_packet_rescale_ts(packet,codec->time_base,stream->time_base);
      packet->stream_index=stream->index;
      checked(av_interleaved_write_frame(mux,packet),"mux recording packet");av_packet_unref(packet);
    }
    if(status!=AVERROR(EAGAIN) && status!=AVERROR_EOF)checked(status,"receive recording packet");
    return status;
  }
  void send(AVCodecContext *codec,AVStream *stream,AVFrame *frame,bool picture) {
    auto status=avcodec_send_frame(codec,frame);
    if(status==AVERROR(EAGAIN)) {receive(codec,stream,picture);status=avcodec_send_frame(codec,frame);}
    checked(status,"send recording frame");
    auto ended=receive(codec,stream,picture);
    if(!frame && ended!=AVERROR_EOF)throw std::runtime_error("recording encoder failed to finish draining");
  }
  void encode(const RecordedFrame &frame) {
    fault("write");
    auto endpoint=[&](std::int64_t pts) {
      const auto samples=(__int128(pts)*config.time_base_num*config.sample_rate+config.time_base_den-1)/config.time_base_den;
      if(samples>std::numeric_limits<std::int64_t>::max())throw std::runtime_error("recording sample clock overflow");
      return std::int64_t(samples);
    };
    if(audio && (frame.stamp.first_sample!=endpoint(frame.stamp.pts) ||
                 frame.stamp.end_sample!=endpoint(frame.stamp.pts+frame.stamp.duration)))
      throw std::runtime_error("recording audio span does not match the rational video interval");
    const auto mux_begin=av_rescale_q_rnd(frame.stamp.pts,video->time_base,vs->time_base,AV_ROUND_NEAR_INF);
    const auto mux_end=av_rescale_q_rnd(frame.stamp.pts+frame.stamp.duration,video->time_base,vs->time_base,AV_ROUND_NEAR_INF);
    if(mux_begin<0 || mux_end<=mux_begin)throw std::runtime_error("recording muxer clock collapses output interval");
    if(frame.id<=last_id || durations.size()>=16)throw std::runtime_error("recording identity or delayed frame bound exceeded");
    last_id=frame.id;
    checked(av_frame_make_writable(yuv),"reuse recording staging");
    const auto start=std::chrono::steady_clock::now();
    const auto *pixels=reinterpret_cast<const unsigned char*>(frame.image->pixels.data());
    const unsigned char *source[4]={pixels,nullptr,nullptr,nullptr};int stride[4]={int(config.width)*4,0,0,0};
    if(sws_scale(scaler,source,stride,0,config.height,yuv->data,yuv->linesize)!=int(config.height))throw std::runtime_error("incomplete recording conversion");
    auto conversion=elapsed(start);AVFrame *coded=yuv;
    std::uint64_t upload=0;
    if(!software) {
      av_frame_unref(hw);checked(av_hwframe_get_buffer(pool,hw,0),"allocate bounded recording surface");
      auto before=std::chrono::steady_clock::now();checked(av_hwframe_transfer_data(hw,yuv,0),"upload recording NV12");upload=elapsed(before);coded=hw;
    }
    coded->pts=frame.stamp.pts;coded->duration=frame.stamp.duration;
    coded->color_range=AVCOL_RANGE_MPEG;coded->colorspace=AVCOL_SPC_BT709;
    coded->color_primaries=AVCOL_PRI_BT709;coded->color_trc=AVCOL_TRC_BT709;
    durations.emplace(coded->pts,coded->duration);send(video,vs,coded,true);
    if(audio) {
      if(frame.stamp.first_sample!=audio_end)throw std::runtime_error("recording discontinuous audio sample span");
      auto count=frame.stamp.end_sample-frame.stamp.first_sample;
      if(count>std::numeric_limits<int>::max())throw std::runtime_error("recording audio frame too large");
      if(count) {
        av_frame_unref(pcm);pcm->format=audio->sample_fmt;pcm->sample_rate=audio->sample_rate;
        checked(av_channel_layout_copy(&pcm->ch_layout,&audio->ch_layout),"recording channel layout");
        pcm->nb_samples=count;pcm->pts=frame.stamp.first_sample;pcm->duration=count;
        checked(av_frame_get_buffer(pcm,0),"recording PCM buffer");
        std::memcpy(pcm->data[0],frame.audio.data(),frame.audio.size()*sizeof(float));send(audio,as,pcm,false);
      }
      audio_end=frame.stamp.end_sample;
    }
    std::lock_guard lock(mutex);++observations.frames;observations.audio_samples+=frame.stamp.end_sample-frame.stamp.first_sample;
    observations.staged_bytes+=std::uint64_t(config.width)*config.height*4;
    observations.upload_bytes+=software?0:std::uint64_t(config.width)*config.height*3/2;
    observations.conversion_ns+=conversion;observations.upload_ns+=upload;
  }
  void run() noexcept {
    try {
      for(;;) {
        std::unique_ptr<RecordedFrame> frame;
        {std::unique_lock lock(mutex);cv.wait(lock,[&]{return stopping || pending || finishing;});
          if(stopping)break;
          if(pending)frame=std::move(pending);else break;}
        encode(*frame);frame.reset();
        {std::lock_guard lock(mutex);inflight=false;++progress;cv.notify_all();}
      }
      {std::lock_guard lock(mutex);if(stopping)return;}
      if(!last_id || (audio && !audio_end))throw std::runtime_error("recording has no completed video/audio intervals");
      send(video,vs,nullptr,true);if(!durations.empty())throw std::runtime_error("recording omitted delayed frames");
      if(audio)send(audio,as,nullptr,false);
      fault("trailer");checked(av_write_trailer(mux),"recording trailer");
      checked(avio_closep(&mux->pb),"close completed recording");fault("close");
      {std::lock_guard lock(mutex);done=true;++progress;cv.notify_all();}
    }catch(const std::exception &e){fail(e.what());}catch(...){fail("unknown recording worker failure");}
  }
};
RecordingFile::RecordingFile(RecordingFileOptions o):state_(std::make_unique<State>(std::move(o))){}
RecordingFile::~RecordingFile(){close();}
bool RecordingFile::preflight(const RecordingConfig &c) {
  try {return state_->prepare(c);}catch(const std::exception &e){state_->fail(e.what());return false;}
}
bool RecordingFile::open() {
  auto &s=*state_;
  try {
    if(!s.prepared || s.opened)throw std::runtime_error("invalid recording open episode");
    auto pattern=(s.final.parent_path()/("."+s.final.filename().string()+".freej-XXXXXX")).string();
    std::vector<char> name(pattern.begin(),pattern.end());name.push_back(0);int fd=mkstemp(name.data());
    if(fd<0)throw std::runtime_error("reserve recording temporary file failed");s.temp=name.data();
    if(::close(fd)<0)throw std::runtime_error("close recording reservation failed");
    checked(avio_open(&s.mux->pb,s.temp.c_str(),AVIO_FLAG_WRITE),"open recording temporary output");
    s.fault("open");checked(avformat_write_header(s.mux,nullptr),"recording header");
    // Matroska selects 1/1000 after writing the header. Check intervals again
    // during packet output by rounding adjacent endpoints on this actual clock.
    s.opened=true;s.worker=std::thread([&s]{s.run();});return true;
  }catch(const std::exception &e){s.fail(e.what());return false;}
}
RecordingProgress RecordingFile::write(const RecordedFrame &frame) {
  auto &s=*state_;std::lock_guard lock(s.mutex);
  if(!s.failure.empty() || !s.opened || s.stopping || s.finishing)return RecordingProgress::failed;
  if(s.inflight)return RecordingProgress::pending;
  s.pending=std::make_unique<RecordedFrame>(frame);s.inflight=true;s.cv.notify_all();return RecordingProgress::complete;
}
RecordingProgress RecordingFile::drain() {
  auto &s=*state_;std::lock_guard lock(s.mutex);
  if(!s.failure.empty() || s.stopping)return RecordingProgress::failed;
  if(s.done) {s.acknowledged=true;return RecordingProgress::complete;}
  // The worker consumes its current/pending frame before observing this intent.
  // An owner must be able to request drain while the last frame is in flight.
  s.finishing=true;s.cv.notify_all();
  return RecordingProgress::pending;
}
void RecordingFile::close() noexcept {
  auto &s=*state_;
  {std::lock_guard lock(s.mutex);if(!s.acknowledged)s.stopping=true;s.cv.notify_all();}
  if(s.worker.joinable())s.worker.join();
  {std::lock_guard lock(s.mutex);s.pending.reset();s.inflight=false;}
  s.release();
  if(!s.acknowledged && !s.temp.empty()) {::unlink(s.temp.c_str());s.temp.clear();}
}
bool RecordingFile::publish(const std::function<bool()> &cancelled) {
  auto &s=*state_;
  try {
    if(!s.done || !s.acknowledged || s.stopping || !s.failure.empty() || s.published || s.temp.empty())throw std::runtime_error("recording not fully drained");
    s.validate_destination();s.fault("fsync");
    int fd=::open(s.temp.c_str(),O_RDONLY|O_CLOEXEC);if(fd<0)throw std::runtime_error("open completed recording failed");
    auto result=::fsync(fd);auto closed=::close(fd);if(result<0 || closed<0)throw std::runtime_error("sync completed recording failed");
    sigset_t signals,previous,waiting;sigemptyset(&signals);sigaddset(&signals,SIGINT);sigaddset(&signals,SIGTERM);
    if(sigprocmask(SIG_BLOCK,&signals,&previous)<0)throw std::runtime_error("protect recording publication failed");
    struct Restore {sigset_t *mask;~Restore(){sigprocmask(SIG_SETMASK,mask,nullptr);}} restore{&previous};
    if(sigpending(&waiting)<0 || (cancelled && cancelled()) || sigismember(&waiting,SIGINT)==1 || sigismember(&waiting,SIGTERM)==1)
      throw std::runtime_error("recording interrupted; previous destination preserved");
    s.fault("rename");if(::rename(s.temp.c_str(),s.final.c_str())<0)throw std::runtime_error("publish recording failed");
    s.temp.clear();s.published=true;return true;
  }catch(const std::exception &e){s.fail(e.what());return false;}
}
void RecordingFile::wait_for_progress(std::chrono::milliseconds timeout) {
  auto &s=*state_;std::unique_lock lock(s.mutex);auto before=s.progress;
  s.cv.wait_for(lock,timeout,[&]{return s.progress!=before || s.done || !s.failure.empty();});
}
std::string RecordingFile::error()const {auto &s=*state_;std::lock_guard lock(s.mutex);return s.failure;}
RecordingFile::Stats RecordingFile::stats()const {auto &s=*state_;std::lock_guard lock(s.mutex);return s.observations;}
#ifdef FREEJ_GPU_TESTING
bool RecordingFile::wait_worker_done_for_test() {
  auto &s=*state_;std::unique_lock lock(s.mutex);
  return s.cv.wait_for(lock,std::chrono::seconds(10),[&]{return s.done || !s.failure.empty();}) && s.done;
}
#endif
}
