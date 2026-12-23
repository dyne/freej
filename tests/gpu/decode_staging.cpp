#include "../../src/media/movie_decoder.h"
#include "../../src/media/nv12.h"
#include <atomic>
#include <fstream>
#include <iostream>
#include <stdexcept>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/buffer.h>
#include <libavutil/mem.h>
#include <libavutil/hwcontext.h>
int __real_avcodec_receive_frame(AVCodecContext *,AVFrame *);
int __real_avformat_open_input(AVFormatContext **,const char *,const AVInputFormat *,AVDictionary **);
int __real_av_hwdevice_ctx_create(AVBufferRef **,AVHWDeviceType,const char *,AVDictionary *,int);
}
using freej_media::MovieDecoder;
namespace {
bool synthetic=false,delayed=false,fail_transfer=false;
unsigned input_opens=0,device_creates=0,transfers=0;
std::atomic<unsigned> created{0},released{0};
AVFrame *pending=nullptr;
std::vector<AVFrame*> held;
void check(bool value,const char *label){if(!value)throw std::runtime_error(label);}
void release_marker(void *,std::uint8_t *data){++released;av_free(data);}
void clear_pending(){av_frame_free(&pending);}
}
extern "C" int __wrap_avformat_open_input(AVFormatContext **out,const char *url,const AVInputFormat *format,AVDictionary **options) {
  ++input_opens;return __real_avformat_open_input(out,url,format,options);
}
extern "C" int __wrap_av_hwdevice_ctx_create(AVBufferRef **out,AVHWDeviceType type,const char *device,AVDictionary *options,int flags) {
  ++device_creates;return __real_av_hwdevice_ctx_create(out,type,device,options,flags);
}
extern "C" int __wrap_avcodec_receive_frame(AVCodecContext *context,AVFrame *frame) {
  const int status=__real_avcodec_receive_frame(context,frame);
  if(status || !synthetic || context->codec_type!=AVMEDIA_TYPE_VIDEO)return status;
  check(frame->format==AV_PIX_FMT_NV12,"double requires decoded NV12");
  clear_pending();
  unsigned slot=0;while(slot<AV_NUM_DATA_POINTERS && frame->buf[slot])++slot;
  check(slot<AV_NUM_DATA_POINTERS,"marker slot");
  auto *data=static_cast<std::uint8_t*>(av_malloc(1));check(data,"marker bytes");
  frame->buf[slot]=av_buffer_create(data,1,release_marker,nullptr,0);
  check(frame->buf[slot],"marker reference");++created;
  pending=av_frame_clone(frame);check(pending,"retained transfer source");
  if(delayed) {auto *retained=av_frame_clone(frame);check(retained,"delayed backend reference");held.push_back(retained);}
  // Controlled hardware-format double, NOT a VAAPI device or hardware decode.
  frame->format=AV_PIX_FMT_VAAPI;
  return status;
}
extern "C" int __wrap_av_hwframe_transfer_data(AVFrame *destination,const AVFrame *source,int flags) {
  check(synthetic && pending && source->format==AV_PIX_FMT_VAAPI && flags==0,"unexpected transfer");
  ++transfers;
  std::cout<<"controlled-transfer "<<transfers<<" source_pts="<<source->best_effort_timestamp<<"\n";
  if(fail_transfer && transfers==3)return AVERROR(EIO);
  return av_frame_ref(destination,pending);
}
int main(int argc,char **argv)try {
  check(argc==4,"clip prefix software|staged|delayed|error|direct");
  const std::string mode=argv[3],prefix=argv[2];
  if(mode=="direct") {
    check(!freej_media::decode_direct_import_supported,"unsupported import admitted");
    for(const char *device:{"/freej-unverifiable-device","/freej-incompatible-device"}) {
      MovieDecoder movie;MovieDecoder::DecodeOptions options;
      options.vaapi=true;options.direct_import=true;options.device=device;
      check(!movie.open("/unopened/input",options),"direct request accepted");
      check(movie.last_error()==freej_media::decode_import_reason,"missing import boundary");
      check(!input_opens && !device_creates,"direct request performed input/device work");
      check(!movie.decode_report().imported_frames,"failed import counter");
    }
    std::cout<<"PASS private direct requests rejected before input; device identity unavailable; "
             <<freej_media::decode_import_reason<<'\n';return 0;
  }
  check(mode=="software" || mode=="staged" || mode=="delayed" || mode=="error","mode");
  synthetic=mode!="software";delayed=mode=="delayed";fail_transfer=mode=="error";
  std::ofstream rgba(prefix+".rgba",std::ios::binary),pts(prefix+".pts"),trace(prefix+".trace");
  std::vector<std::shared_ptr<const freej_media::Nv12>> retained_planes;
  std::vector<std::vector<std::uint32_t>> reference;
  MovieDecoder::DecodeReport report;
  unsigned count=0;bool saw_error=false;
  {
    MovieDecoder movie;check(movie.open(argv[1]),"real software timeline open");
    movie.set_plane_output(true);
    for(long seek:{-1L,-1L,237500L,0L,420001L,750000L,51000L,300000L,100000L,700000L,0L,-1L}) {
      if(seek>=0)check(movie.seek(seek),"real timeline seek");
      MovieDecoder::Frame frame;MovieDecoder::Result status=MovieDecoder::Result::again;
      for(unsigned work=0;work<4096 && (status==MovieDecoder::Result::again || status==MovieDecoder::Result::audio);++work)
        status=movie.next(frame);
      report=movie.decode_report();
      if(fail_transfer && status==MovieDecoder::Result::error) {
        check(transfers==3 && report.staged_frames==2 && !frame.planes,"failed transfer published stale frame");
        check(report.reason=="hardware-transfer-failed","failed transfer reason");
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
      ++count;
      check(delayed ? released==0 : released==created,"reference release timing");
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
  check(fail_transfer?saw_error:count==12,"cadence");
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
