#include "../../src/media/movie_decoder.h"
#include "../../src/media/nv12.h"
#include <atomic>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/buffer.h>
#include <libavutil/mem.h>
#include <libavutil/hwcontext.h>
int __real_avcodec_receive_frame(AVCodecContext *,AVFrame *);
int __real_avcodec_send_packet(AVCodecContext *,const AVPacket *);
int __real_avformat_open_input(AVFormatContext **,const char *,const AVInputFormat *,AVDictionary **);
int __real_av_hwdevice_ctx_create(AVBufferRef **,AVHWDeviceType,const char *,AVDictionary *,int);
}
using freej_media::MovieDecoder;
namespace {
bool synthetic=false,delayed=false,fail_transfer=false,fail_receive=false,track_packets=false;
unsigned input_opens=0,device_creates=0,transfers=0,received=0;
std::atomic<unsigned> created{0},released{0};
std::set<std::int64_t> consumed_packets;
AVFrame *pending=nullptr;
std::vector<AVFrame*> held;
void check(bool value,const char *label){if(!value)throw std::runtime_error(label);}
void release_marker(void *,std::uint8_t *data){++released;av_free(data);}
void clear_pending(){av_frame_free(&pending);}
void expect_direct_denial(MovieDecoder &movie,freej_media::DecodeBackend backend,const char *device) {
  const auto opened=input_opens,devices=device_creates,copies=transfers;
  MovieDecoder::DecodeOptions options;
  options.backend=backend;
  options.direct_import=true;
  options.device=device;
  check(!movie.open("/unopened/input",options),"direct request accepted");
  check(movie.last_error()==freej_media::decode_import_reason,"missing import boundary");
  check(input_opens==opened && device_creates==devices && transfers==copies,
        "direct request performed input, device or transfer work");
  check(!movie.decode_report().imported_frames,"failed import counter");
}
}
extern "C" int __wrap_avformat_open_input(AVFormatContext **out,const char *url,const AVInputFormat *format,AVDictionary **options) {
  ++input_opens;return __real_avformat_open_input(out,url,format,options);
}
extern "C" int __wrap_av_hwdevice_ctx_create(AVBufferRef **out,AVHWDeviceType type,const char *device,AVDictionary *options,int flags) {
  ++device_creates;return __real_av_hwdevice_ctx_create(out,type,device,options,flags);
}
extern "C" int __wrap_avcodec_send_packet(AVCodecContext *context,const AVPacket *packet) {
  const auto status=__real_avcodec_send_packet(context,packet);
  if (!status && track_packets && packet && context->codec_type==AVMEDIA_TYPE_VIDEO)
    check(packet->pos>=0 && consumed_packets.insert(packet->pos).second,"same video packet consumed twice");
  return status;
}
extern "C" int __wrap_avcodec_receive_frame(AVCodecContext *context,AVFrame *frame) {
  if (track_packets && fail_receive && received==2 && context->codec_type==AVMEDIA_TYPE_VIDEO)
    return AVERROR(EIO);
  const int status=__real_avcodec_receive_frame(context,frame);
  if(status || !synthetic || context->codec_type!=AVMEDIA_TYPE_VIDEO)return status;
  ++received;
  check(frame->format==AV_PIX_FMT_NV12,"double requires decoded NV12");
  clear_pending();
  unsigned slot=0;while(slot<AV_NUM_DATA_POINTERS && frame->buf[slot])++slot;
  check(slot<AV_NUM_DATA_POINTERS,"marker slot");
  auto *data=static_cast<std::uint8_t*>(av_malloc(1));check(data,"marker bytes");
  frame->buf[slot]=av_buffer_create(data,1,release_marker,nullptr,0);
  check(frame->buf[slot],"marker reference");++created;
  pending=av_frame_clone(frame);check(pending,"retained transfer source");
  if(delayed) {auto *retained=av_frame_clone(frame);check(retained,"delayed backend reference");held.push_back(retained);}
  // The transfer double uses the clone. The observed frame carries a separate
  // device type so reporting derives it from the frame, even without a device open.
  static AVHWDeviceContext device{};
  device.type=delayed ? AV_HWDEVICE_TYPE_D3D11VA : AV_HWDEVICE_TYPE_VAAPI;
  frame->hw_frames_ctx=av_buffer_allocz(sizeof(AVHWFramesContext));
  check(frame->hw_frames_ctx,"hardware frames context marker");
  auto *frames=reinterpret_cast<AVHWFramesContext *>(frame->hw_frames_ctx->data);
  frames->device_ctx=&device;
  frame->format=delayed ? AV_PIX_FMT_D3D11 : AV_PIX_FMT_VAAPI;
  return status;
}
extern "C" int __wrap_av_hwframe_transfer_data(AVFrame *destination,const AVFrame *source,int flags) {
  check(synthetic && pending && source->format==(delayed ? AV_PIX_FMT_D3D11 : AV_PIX_FMT_VAAPI)
        && flags==0,"unexpected transfer");
  ++transfers;
  std::cout<<"controlled-transfer "<<transfers<<" source_pts="<<source->best_effort_timestamp<<"\n";
  if(fail_transfer && transfers==3)return AVERROR(EIO);
  return av_frame_ref(destination,pending);
}
int main(int argc,char **argv)try {
  check(argc==4,"clip prefix software|staged|delayed|error|receive-error|direct");
  const std::string mode=argv[3],prefix=argv[2];
  if(mode=="direct") {
    MovieDecoder movie;
    using Backend=freej_media::DecodeBackend;
    expect_direct_denial(movie,Backend::vaapi,"/dev/dri/renderD128");
    expect_direct_denial(movie,Backend::vaapi,"/dev/dri/renderD129");
    expect_direct_denial(movie,Backend::vaapi,"same-adapter-name");
    expect_direct_denial(movie,Backend::d3d11va,"same-adapter-name");
    expect_direct_denial(movie,Backend::d3d11va,"0");
    std::cout<<"PASS direct requests rejected before input or device work across backend/device hints; "
             <<freej_media::decode_import_reason<<'\n';return 0;
  }
  check(mode=="software" || mode=="staged" || mode=="delayed" || mode=="error" || mode=="receive-error","mode");
  synthetic=mode!="software";delayed=mode=="delayed";fail_transfer=mode=="error";
  fail_receive=mode=="receive-error";
  std::ofstream rgba(prefix+".rgba",std::ios::binary),pts(prefix+".pts"),trace(prefix+".trace");
  std::vector<std::shared_ptr<const freej_media::Nv12>> retained_planes;
  std::vector<std::vector<std::uint32_t>> reference;
  MovieDecoder::DecodeReport report;
  unsigned count=0;bool saw_error=false;
  {
    MovieDecoder movie;check(movie.open(argv[1]),"real software timeline open");
    movie.set_plane_output(true);
    track_packets=true;
    for(long seek:{-1L,-1L,237500L,0L,420001L,750000L,51000L,300000L,100000L,700000L,0L,-1L}) {
      if(seek>=0 && !fail_receive && !fail_transfer) {
        check(movie.seek(seek),"real timeline seek");
        consumed_packets.clear();
      }
      MovieDecoder::Frame frame;MovieDecoder::Result status=MovieDecoder::Result::again;
      for(unsigned work=0;work<4096 && (status==MovieDecoder::Result::again || status==MovieDecoder::Result::audio);++work)
        status=movie.next(frame);
      report=movie.decode_report();
      if((fail_transfer || fail_receive) && status==MovieDecoder::Result::error) {
        check(transfers==(fail_transfer ? 3u : 2u) && report.staged_frames==2
              && !frame.planes && frame.pixels.empty(),"failed decode published stale frame");
        check(report.reason==(fail_transfer ? "hardware-transfer-failed" : "video-receive-failed"),"failed decode reason");
        const auto failure=movie.last_error();
        const auto packets=consumed_packets.size();
        check(movie.next(frame)==MovieDecoder::Result::error && movie.last_error()==failure
              && consumed_packets.size()==packets,"decoder resumed without explicit seek after a consumed packet failed");
        check(input_opens==1 && device_creates==0,"decoder reopened after a consumed packet failed");
        saw_error=true;clear_pending();break;
      }
      check(status==MovieDecoder::Result::video && frame.planes,"published staged NV12");
      auto pixels=frame.planes->rgb();
      retained_planes.push_back(frame.planes);reference.push_back(pixels);
      for(auto word:pixels)for(auto offset:{16,8,0,24})rgba.put(char(word>>offset));
      pts<<frame.timestamp<<'\n';
      clear_pending();
      check(report.imported_frames==0 && std::string(report.import_reason)==freej_media::decode_import_reason,"import reported without contract");
      check(report.hardware==synthetic && report.staged_frames==transfers,"staged frame accounting");
      check(report.device==(delayed ? "d3d11va" : synthetic ? "vaapi" : "software"),"actual decoded frame device");
      check(report.pixel_format==(delayed ? "d3d11" : synthetic ? "vaapi" : "nv12"),"actual decoded frame format");
      ++count;
      check(delayed ? released==0 : released==created,"reference release timing");
      if(delayed && count==1) {
        // A denied reopen must leave the active decoder and its retained
        // AVFrames alone while it continues down the staging path.
        expect_direct_denial(movie,freej_media::DecodeBackend::d3d11va,"0");
        check(released==0 && created==1,"denied reopen released the outstanding source");
      }
      trace<<"frame="<<count<<" pts="<<frame.timestamp<<" transfers="<<transfers
           <<" staged="<<report.staged_frames<<" imported="<<report.imported_frames
           <<" created="<<created<<" released="<<released<<"\n";
    }
  } // Stop decoder while deliberately held backend references and planes survive.
  clear_pending();
  if(delayed)check(released==0 && created>=12 && created==transfers,"delayed source references released before stop");
  for(auto *frame:held) {av_frame_free(&frame);}
  held.clear();
  check(created==released,"retained AVFrame references leaked after stop");
  for(unsigned i=0;i<retained_planes.size();++i)
    check(retained_planes[i]->rgb()==reference[i],"owned planes changed after seek/decoder stop/backend release");
  check(fail_transfer || fail_receive ? saw_error && count==2 : count==12,"cadence");
  std::ofstream record(prefix+".json");
  record<<"{\"mode\":\""<<mode<<"\",\"synthetic_hardware_format\":"<<(synthetic?"true":"false")
        <<",\"physical_hardware\":false,\"frames\":"<<count<<",\"transfers\":"<<transfers
        <<",\"staged\":"<<report.staged_frames<<",\"imported\":0,\"created\":"<<created
        <<",\"released\":"<<released<<"}\n";
  check(bool(rgba) && bool(pts) && bool(trace) && bool(record),"trace output");
  std::cout<<"PASS "<<mode<<": real software decoder timeline, "<<transfers
           <<" controlled transfer calls; no hardware claim; import="<<report.import_reason<<'\n';
  return 0;
}catch(const std::exception &error){std::cerr<<"FAIL "<<error.what()<<'\n';return 1;}
