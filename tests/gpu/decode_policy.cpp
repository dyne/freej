#include "../../src/media/movie_decoder.h"
#include "../../src/media/hardware_decode.h"
#include <iostream>
#include <vector>
#include <cstdlib>

using namespace freej_media;
static void check(bool result, const char *message) {
  if (!result) { std::cerr << "FAIL " << message << '\n'; std::exit(1); }
}
static const AVCodecHWConfig *config(const AVCodec *, int index) {
  static const AVCodecHWConfig configs[] = {
    {AV_PIX_FMT_D3D11VA_VLD, AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX, AV_HWDEVICE_TYPE_D3D11VA},
    {AV_PIX_FMT_D3D11, AV_CODEC_HW_CONFIG_METHOD_HW_FRAMES_CTX, AV_HWDEVICE_TYPE_D3D11VA},
    {AV_PIX_FMT_D3D11, AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX, AV_HWDEVICE_TYPE_D3D11VA},
    {AV_PIX_FMT_VAAPI, AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX, AV_HWDEVICE_TYPE_VAAPI}
  };
  return index < 4 ? &configs[index] : nullptr;
}
static const AVCodecHWConfig *incompatible(const AVCodec *, int) { return nullptr; }
static int failed(AVBufferRef **, AVHWDeviceType, const char *, AVDictionary *, int) { return AVERROR(ENODEV); }
static int created(AVBufferRef **out, AVHWDeviceType, const char *, AVDictionary *, int) {
  *out = av_buffer_alloc(1); return *out ? 0 : AVERROR(ENOMEM);
}
static int opens = 0;
static int partial_releases = 0;
static bool clear_failed_device = false;
static int fail_first_open(AVCodecContext *context, const AVCodec *codec, AVDictionary **options) {
  if (++opens == 1) {
    check(context->hw_device_ctx, "hardware present at rejected open");
    if (clear_failed_device)
      av_buffer_unref(&context->hw_device_ctx);
    return AVERROR(EINVAL);
  }
  check(!context->hw_device_ctx && !context->opaque, "fresh software context before retry");
  return avcodec_open2(context, codec, options);
}
struct Replay { std::vector<std::int64_t> pts; std::vector<std::uint32_t> pixels; std::vector<float> pcm; };
static Replay replay(MovieDecoder &d) {
  Replay r;
  MovieDecoder::Frame f;
  for (int i=0;i<4096;++i) {
    const auto status=d.next(f);
    check(status!=MovieDecoder::Result::error,d.last_error().c_str());
    if(status==MovieDecoder::Result::end) return r;
    if(status==MovieDecoder::Result::video) {
      r.pts.push_back(f.timestamp);
      r.pixels.insert(r.pixels.end(),f.pixels.begin(),f.pixels.end());
    }
    if(status==MovieDecoder::Result::audio) r.pcm.insert(r.pcm.end(),f.samples.begin(),f.samples.end());
  }
  check(false,"bounded drain"); return r;
}
static void equal(const Replay &a,const Replay &b) {
  check(!a.pts.empty() && a.pts==b.pts && a.pixels==b.pixels && a.pcm==b.pcm,"frame zero, pixels, PCM and EOF PTS");
}
int main(int argc,char **argv) {
  check(argc==2,"clip argument");
  HardwareDecode h;
  auto *context=avcodec_alloc_context3(nullptr);
  check(context,"context");
  check(!h.prepare(*context,nullptr,DecodeBackend::vaapi,nullptr,incompatible,created),"incompatible codec");
  check(h.reason=="codec-has-no-vaapi-device-config","codec reason");
  check(!h.prepare(*context,nullptr,DecodeBackend::vaapi,nullptr,config,failed),"forced device failure");
  check(!context->hw_device_ctx,"no retained failed device");
  check(h.prepare(*context,nullptr,DecodeBackend::vaapi,nullptr,config,created),"probe double device");
  const AVPixelFormat missing[]={AV_PIX_FMT_CUDA,AV_PIX_FMT_YUV420P,AV_PIX_FMT_NONE};
  check(h.choose(missing)==AV_PIX_FMT_YUV420P,"reject absent hardware format");
  check(h.diagnostic()=="hardware-format-not-offered","missing format diagnostic");
  const AVPixelFormat unsupported[]={AV_PIX_FMT_CUDA,AV_PIX_FMT_NONE};
  check(h.choose(unsupported)==AV_PIX_FMT_NONE,"never force unsupported format");
  const AVPixelFormat present[]={AV_PIX_FMT_VAAPI,AV_PIX_FMT_YUV420P,AV_PIX_FMT_NONE};
  check(h.choose(present)==AV_PIX_FMT_VAAPI,"negotiate offered format");
  check(h.diagnostic()=="awaiting-hardware-frame","new negotiation replaces previous rejection");
  avcodec_free_context(&context);

  context=avcodec_alloc_context3(nullptr);
  check(context,"portable D3D11 context");
  check(!h.prepare(*context,nullptr,DecodeBackend::d3d11va,nullptr,config,
      [](AVBufferRef **out,AVHWDeviceType type,const char *,AVDictionary *,int) {
        check(type==AV_HWDEVICE_TYPE_D3D11VA,"D3D11VA failure checks correct backend");
        auto *byte=static_cast<std::uint8_t *>(av_malloc(1));
        check(byte,"allocate partial device marker");
        *out=av_buffer_create(byte,1,[](void *,std::uint8_t *data) {
          ++partial_releases;
          av_free(data);
        },nullptr,0);
        check(*out,"allocate partial device reference");
        return AVERROR(ENODEV);
      }),"D3D11VA device failure retains software");
  check(!context->hw_device_ctx && partial_releases==1
        && h.diagnostic().starts_with("d3d11va-device-unavailable:"),
        "D3D11VA failure did not keep a device or lose the reason");
  check(h.prepare(*context,nullptr,DecodeBackend::d3d11va,"2",config,
      [](AVBufferRef **out,AVHWDeviceType type,const char *device,AVDictionary *settings,int flags) {
        check(type==AV_HWDEVICE_TYPE_D3D11VA && std::string(device)=="2","D3D11VA device request");
        return created(out,type,device,settings,flags);
      }),"D3D11VA configuration with a device context");
  check(h.choose(present)==AV_PIX_FMT_YUV420P,"Windows negotiation must not select VAAPI");
  const AVPixelFormat d3d11[]={AV_PIX_FMT_D3D11VA_VLD,AV_PIX_FMT_D3D11,AV_PIX_FMT_NONE};
  check(h.choose(d3d11)==AV_PIX_FMT_D3D11,"select transferable D3D11 format");
  avcodec_free_context(&context);
  const auto *codec=avcodec_find_decoder(AV_CODEC_ID_MPEG4);
  auto *parameters=avcodec_parameters_alloc();
  parameters->codec_type=AVMEDIA_TYPE_VIDEO;
  parameters->codec_id=AV_CODEC_ID_MPEG4;
  parameters->width=80; parameters->height=64;
  context=avcodec_alloc_context3(codec);
  avcodec_parameters_to_context(context,parameters);
  context->hw_device_ctx=av_buffer_alloc(1);
  context->opaque=&h;
  check(open_hardware_decoder(&context,codec,parameters,{1,1000},h,fail_first_open)==0,
        "failed hardware open retries software before reading packets");
  check(opens==2 && h.reason=="hardware-open-failed","one retry and diagnostic");
  avcodec_free_context(&context);
  avcodec_parameters_free(&parameters);

  clear_failed_device=true; opens=0;
  parameters=avcodec_parameters_alloc();
  parameters->codec_type=AVMEDIA_TYPE_VIDEO;
  parameters->codec_id=AV_CODEC_ID_MPEG4;
  parameters->width=80; parameters->height=64;
  context=avcodec_alloc_context3(codec);
  avcodec_parameters_to_context(context,parameters);
  context->hw_device_ctx=av_buffer_alloc(1);
  context->opaque=&h;
  check(open_hardware_decoder(&context,codec,parameters,{1,1000},h,fail_first_open)==0,
        "retry after FFmpeg clears device on failed open");
  check(opens==2,"cleared device still gets exactly one retry");
  avcodec_free_context(&context);
  avcodec_parameters_free(&parameters);

  MovieDecoder cpu, opt;
  check(cpu.open(argv[1]),"software open");
  MovieDecoder::DecodeOptions options;
  options.backend=native_decode_backend()==DecodeBackend::software ? DecodeBackend::vaapi : native_decode_backend();
  options.device="/freej-no-such-decode-device";
  check(opt.open(argv[1],options),"missing device falls back before packets");
  check(!opt.decode_report().hardware && opt.decode_report().pixel_format=="unknown","offered is not decoded");
  equal(replay(cpu),replay(opt));
  auto report=opt.decode_report();
  check(report.requested && !report.hardware && report.staged_frames==0 && report.pixel_format!="unknown","actual software format reported");
  check(report.device=="software","opened or configured device is not reported as the actual decoder");
  if (native_decode_backend()==DecodeBackend::software)
    check(report.reason=="hardware-backend-unavailable","software-only profile rejects device work");
  std::cout << "fallback format=" << report.pixel_format << " reason=" << report.reason << '\n';
  check(cpu.seek(237500) && opt.seek(237500),"seek flush");
  check(opt.decode_report().pixel_format=="unknown","seek invalidates observed frame");
  equal(replay(cpu),replay(opt));
  check(!opt.open("/freej-no-such-input",options),"failed reopen");
  check(opt.open(argv[1],options) && cpu.open(argv[1]),"reopen after failed setup");
  equal(replay(cpu),replay(opt));
  check(opt.open(argv[1]),"software re-open");
  check(!opt.decode_report().requested,"software default restored");
  check(decode_options(DecodeUse::reference).backend==DecodeBackend::software,"reference ignores opt-in");
  if (native_decode_backend()!=DecodeBackend::software) {
    for (auto use:{DecodeUse::live,DecodeUse::interactive}) {
      const auto requested=decode_options(use);
      check(requested.backend==native_decode_backend() && requested.device=="fixture","explicit playback opt-in");
    }
  } else {
    check(decode_options(DecodeUse::live).backend==DecodeBackend::software,"software-only live build ignores opt-in");
    check(decode_options(DecodeUse::interactive).backend==DecodeBackend::software,"software-only editor build ignores opt-in");
  }
  std::cout << "PASS codec, device, VAAPI/D3D11 negotiation, frame zero, seek/flush, EOF, PCM, reopen and host policy\n";
}
