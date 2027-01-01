#include "../../src/media/movie_decoder.h"
#include <algorithm>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/mem.h>
#include <libavutil/sha.h>
#include <libswscale/swscale.h>
int __real_avcodec_receive_frame(AVCodecContext *,AVFrame *);
SwsContext *__real_sws_getCachedContext(SwsContext *,int,int,AVPixelFormat,int,int,AVPixelFormat,
                                      int,SwsFilter *,SwsFilter *,const double *);
}
using freej_media::MovieDecoder;
namespace {
std::string fault;
unsigned conversions=0;
void check(bool value,const std::string &message){if(!value)throw std::runtime_error(message);}
std::string digest(const std::vector<std::uint32_t> &pixels) {
  auto *hash=av_sha_alloc();check(hash,"sha allocation");
  av_sha_init(hash,256);
  av_sha_update(hash,reinterpret_cast<const unsigned char *>(pixels.data()),pixels.size()*4);
  unsigned char bytes[32];av_sha_final(hash,bytes);av_free(hash);
  std::ostringstream result;result<<std::hex<<std::setfill('0');
  for(auto byte:bytes)result<<std::setw(2)<<unsigned(byte);
  return result.str();
}
MovieDecoder::Result next(MovieDecoder &decoder,MovieDecoder::Frame &frame) {
  auto status=MovieDecoder::Result::again;
  for(unsigned n=0;n<512 && (status==MovieDecoder::Result::again || status==MovieDecoder::Result::audio);++n)
    status=decoder.next(frame);
  return status;
}
}
extern "C" int __wrap_avcodec_receive_frame(AVCodecContext *context,AVFrame *frame) {
  const int status=__real_avcodec_receive_frame(context,frame);
  if(status || context->codec_type!=AVMEDIA_TYPE_VIDEO || fault.empty())return status;
  if(fault=="rows")frame->data[1]=frame->buf[0]->data+frame->buf[0]->size-1;
  else if(fault=="stride")frame->linesize[1]=std::numeric_limits<int>::min();
  else if(fault=="huge-stride")frame->linesize[1]=std::numeric_limits<int>::max();
  else if(fault=="negative-stride") {
    frame->data[0]+=std::ptrdiff_t(frame->height-1)*frame->linesize[0];
    frame->data[1]+=std::ptrdiff_t((frame->height+1)/2-1)*frame->linesize[1];
    frame->linesize[0]=-frame->linesize[0];frame->linesize[1]=-frame->linesize[1];
  }
  else if(fault=="crop")frame->crop_left=std::numeric_limits<std::size_t>::max();
  else if(fault=="geometry")frame->crop_right=1;
  else if(fault=="negative")frame->width=-1;
  else if(fault=="huge")frame->width=frame->height=std::numeric_limits<int>::max();
  else throw std::runtime_error("unknown controlled frame fault");
  return status;
}
extern "C" SwsContext *__wrap_sws_getCachedContext(SwsContext *context,int sw,int sh,AVPixelFormat sf,
    int dw,int dh,AVPixelFormat df,int flags,SwsFilter *source,SwsFilter *destination,const double *parameters) {
  ++conversions;
  return __real_sws_getCachedContext(context,sw,sh,sf,dw,dh,df,flags,source,destination,parameters);
}
int main(int argc,char **argv)try {
  check(argc==5,"clip width height expected-fallback");
  const unsigned width=std::stoul(argv[2]),height=std::stoul(argv[3]);
  const std::string reason=argv[4];
  std::vector<std::uint32_t> expected;
  for(unsigned mode=0;mode<4;++mode) {
    MovieDecoder movie;MovieDecoder::DecodeOptions options;
    if (mode!=0) options.backend=freej_media::DecodeBackend::vaapi;
    options.device="/freej-missing-render-node";
    check(movie.open(argv[1],options),movie.last_error());movie.set_plane_output(mode>=2);
    for(unsigned seek=0;seek<2;++seek) {
      if(seek)check(movie.seek(0),"seek0");
      MovieDecoder::Frame frame;conversions=0;fault=mode==3?"negative-stride":"";
      auto status=next(movie,frame);fault.clear();auto report=movie.decode_report();
      std::cout<<"valid mode="<<mode<<" seek="<<seek<<" result="<<int(status)<<" pts="<<frame.timestamp
        <<" pixels="<<frame.pixels.size()<<" reason="<<report.reason<<" error="<<movie.last_error()<<std::endl;
      check(status==MovieDecoder::Result::video,"valid NV12 lost at plane admission: "+movie.last_error());
      check(!frame.planes && frame.pixels.size()==std::size_t(width)*height && frame.timestamp==0,"CPU geometry/PTS");
      check(conversions==1 && !report.hardware && !report.staged_frames && !report.imported_frames,"actual software conversion");
      if(mode>=2)check(report.reason.find(reason)!=std::string::npos,"fallback diagnostic");
      if(expected.empty())expected=frame.pixels;
      auto mismatch=std::mismatch(expected.begin(),expected.end(),frame.pixels.begin());
      if(mismatch.first!=expected.end())std::cerr<<"mismatch word="<<(mismatch.first-expected.begin())<<'\n';
      check(frame.pixels==expected,"CPU fallback changed pixels");
      std::cout<<"exact mode="<<mode<<" seek="<<seek<<" sha256="<<digest(frame.pixels)<<" compared="<<expected.size()*4<<'\n';
      check(next(movie,frame)==MovieDecoder::Result::end,"drain");
    }
  }
  for(const std::string &injected:{"rows","stride","huge-stride","crop","geometry","negative","huge"}) {
    MovieDecoder movie;check(movie.open(argv[1]),"malformed fixture open");movie.set_plane_output(true);
    fault=injected;conversions=0;MovieDecoder::Frame frame;auto status=next(movie,frame);fault.clear();
    check(status==MovieDecoder::Result::error && frame.pixels.empty() && !frame.planes && !conversions,
      "malformed input reached CPU conversion: "+injected);
    std::cout<<"rejected "<<injected<<" conversions="<<conversions<<" error="<<movie.last_error()<<'\n';
  }
  std::cout<<"PASS admission preserves software pixels/PTS/seek/drain; malformed geometry/rows rejected before CPU conversion\n";
  return 0;
}catch(const std::exception &error){std::cerr<<"FAIL "<<error.what()<<'\n';return 1;}
