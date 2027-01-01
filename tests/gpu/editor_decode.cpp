// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpu/editor_preview.h"
#include "media/nv12.h"
#include <dlfcn.h>
#include <cstring>
#include <iostream>
#include <stdexcept>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
}

namespace {
enum class Input { original, padded, negative, hdr };
Input input=Input::original;
std::stop_source *cancel=nullptr;
unsigned transfers=0,created=0,released=0;
const AVBufferRef *latest_surface=nullptr;
std::vector<AVBufferRef *> retained;
std::vector<AVBufferRef *> retained_surfaces;

void check(bool pass,const char *label) {
  if (!pass) throw std::runtime_error(label);
}
void release_marker(void *,std::uint8_t *bytes) {
  ++released;av_free(bytes);
}
}

extern "C" int avcodec_receive_frame(AVCodecContext *codec, AVFrame *picture) {
  static const auto receive=reinterpret_cast<decltype(&avcodec_receive_frame)>(dlsym(RTLD_NEXT,"avcodec_receive_frame"));
  if (!receive) return AVERROR(ENOSYS);
  const int status=receive(codec,picture);
  if (status || input==Input::original || codec->codec_type!=AVMEDIA_TYPE_VIDEO) return status;
  if (picture->format!=AV_PIX_FMT_NV12) return AVERROR(EINVAL);

  // A test double copies the real decoded NV12 raster into a wider coded
  // surface and retains a backend reference after the decoder has moved on.
  struct Owned {AVFrame *frame=av_frame_alloc();~Owned(){av_frame_free(&frame);}} storage;
  auto *surface=storage.frame;
  if (!surface) return AVERROR(ENOMEM);
  surface->format=AV_PIX_FMT_NV12;
  surface->width=picture->width+2;surface->height=picture->height+2;
  int result=av_frame_get_buffer(surface,32);
  if (result<0) return result;
  result=av_frame_copy_props(surface,picture);
  if (result<0) return result;
  surface->crop_left=surface->crop_right=surface->crop_top=surface->crop_bottom=1;
  surface->colorspace=AVCOL_SPC_BT709;
  surface->color_range=AVCOL_RANGE_JPEG;
  surface->color_trc=input==Input::hdr ? AVCOL_TRC_SMPTE2084 : AVCOL_TRC_BT709;
  surface->chroma_location=AVCHROMA_LOC_CENTER;
  for (int plane:{0,1}) {
    const int rows=plane ? (surface->height+1)/2 : surface->height;
    const int columns=plane ? ((surface->width+1)/2)*2 : surface->width;
    const int source_rows=plane ? (picture->height+1)/2 : picture->height;
    const int source_columns=plane ? ((picture->width+1)/2)*2 : picture->width;
    if (input==Input::negative) {
      surface->data[plane]+=std::ptrdiff_t(rows-1)*surface->linesize[plane];
      surface->linesize[plane]=-surface->linesize[plane];
    }
    for (int y=0;y<rows;++y) {
      auto *row=surface->data[plane]+std::ptrdiff_t(y)*surface->linesize[plane];
      const auto *source=picture->data[plane]+std::ptrdiff_t(std::min(y,source_rows-1))*picture->linesize[plane];
      for (int x=0;x<columns;++x) row[x]=source[std::min(x,source_columns-1)];
    }
  }
  auto *marker=static_cast<std::uint8_t *>(av_malloc(1));
  if (!marker) return AVERROR(ENOMEM);
  auto *ref=av_buffer_create(marker,1,release_marker,nullptr,0);
  if (!ref) { av_free(marker);return AVERROR(ENOMEM); }
  ++created;
  unsigned slot=0;
  while (slot<AV_NUM_DATA_POINTERS && surface->buf[slot]) ++slot;
  if (slot==AV_NUM_DATA_POINTERS) {av_buffer_unref(&ref);return AVERROR(EINVAL);}
  surface->buf[slot]=ref;
  auto *retained_surface=av_buffer_ref(surface->buf[0]);
  auto *retained_marker=av_buffer_ref(ref);
  if (!retained_surface || !retained_marker) {
    av_buffer_unref(&retained_surface);av_buffer_unref(&retained_marker);
    return AVERROR(ENOMEM);
  }
  retained_surfaces.push_back(retained_surface);
  retained.push_back(retained_marker);
  latest_surface=surface->buf[0];
  // This format label exercises the actual shared staging path with a
  // controlled transfer. No device or hardware decode is simulated as real.
  av_frame_unref(picture);
  av_frame_move_ref(picture,surface);
  picture->format=AV_PIX_FMT_VAAPI;
  return 0;
}

extern "C" int av_hwframe_transfer_data(AVFrame *out,const AVFrame *source,int flags) {
  if (input==Input::original) {
    static const auto transfer=reinterpret_cast<decltype(&av_hwframe_transfer_data)>(dlsym(RTLD_NEXT,"av_hwframe_transfer_data"));
    return transfer ? transfer(out,source,flags) : AVERROR(ENOSYS);
  }
  if (flags || source->format!=AV_PIX_FMT_VAAPI || source->buf[0]!=latest_surface) return AVERROR(EINVAL);
  int result=av_frame_ref(out,source);
  if (result<0) return result;
  out->format=AV_PIX_FMT_NV12;
  ++transfers;
  if (cancel) cancel->request_stop();
  return 0;
}

using namespace freej_edit;
using namespace freej_engine;
using DecodeUse=freej_media::DecodeUse;

CompositionRequest request(const Project &project,int frame,int epoch=1) {
  auto r=project.request(frame,epoch);
  return r;
}
Preparation control() {
  return {{},std::chrono::steady_clock::now()+std::chrono::seconds(10),{},{}};
}
std::shared_ptr<SequencePreviewSource> sequence(const Project &project) {
  auto source=sequence_source(project,project.layout(),false,false,false,DecodeUse::interactive);
  auto preview=std::dynamic_pointer_cast<SequencePreviewSource>(source);
  check(bool(preview),"sequence preview source");
  return preview;
}
std::vector<unsigned char> bytes(const Frame &frame) {
  std::vector<unsigned char> rgba;
  for (auto word:frame.pixels)
    for (int shift:{16,8,0,24}) rgba.push_back(word>>shift);
  return rgba;
}

int main(int argc,char **argv) try {
  check(argc==3,"project filtered-project");
  const auto project=load_project(argv[1]);
  const auto filtered=load_project(argv[2]);
  const auto &clip=project.clips.front();
  auto stage=control();
  bool seen_preroll=false;
  {
    PictureReader software(clip.source.input_path(),clip.stream);
    PictureReader plane_reader(clip.source.input_path(),clip.stream,DecodeUse::interactive);
    for (int index:{0,6,2,7,1}) {
      input=Input::original;
      const auto cpu=software.read_preview(clip.video_frames(),index,{});
      input=Input::negative;
      const auto nv12=plane_reader.read_preview(clip.video_frames(),index,{});
      check(cpu.picture.seek_pts==nv12.picture.seek_pts && cpu.picture.first_decoded_pts==nv12.picture.first_decoded_pts &&
            cpu.picture.decoded_count==nv12.picture.decoded_count,"hardware double changes software seek cadence");
      check(nv12.planes && nv12.picture.rgb.empty() && nv12.staged_frames==std::uint64_t(nv12.picture.decoded_count),
            "preview reader expanded pixels or missed a transfer");
      check(nv12.staged_frames==nv12.staged_preroll+1,"selected and preroll transfer counts differ");
      const auto &p=*nv12.planes;
      check(p.width==19 && p.height==15 && p.visible_width()==17 && p.visible_height()==13 &&
            p.left==1 && p.top==1 && p.bt709 && p.full && p.chroma==freej_media::Nv12::Chroma::center,
            "visible crop or color metadata changed");
      seen_preroll|=nv12.staged_preroll>0;
    }
  }
  check(seen_preroll,"seek fixture did not exercise preroll");

  freej_gpu::DeviceOwner owner;
  const auto device=owner.start(freej_gpu::Mode::vulkan);
  if (owner.state()!=freej_gpu::DeviceState::ready) {
    if (device.state==freej_gpu::ProbeState::no_device || device.state==freej_gpu::ProbeState::missing_loader) return 77;
    throw std::runtime_error(device.stage+": "+device.error);
  }
  auto preview=sequence(project);
  auto cpu=sequence(project);
  FrameLease held;
  std::vector<std::uint32_t> frozen;
  std::uint64_t uploads=0,uploaded_bytes=0,coordinate_bytes=0;
  unsigned epoch=1;
  for (int index:{0,4,2,7,1,5}) {
    const auto tick=request(project,index,epoch++);
    input=index%2 ? Input::negative : Input::padded;
    auto picture=preview->prepare_preview(tick,stage);
    check(!picture.draws.empty(),"missing video draw");
    if (index==4) check(picture.draws.size()==2,"overlapping clip draws missing");
    for (const auto &draw:picture.draws) {
      check(draw.source->planes && draw.source->pixels.empty(),"eager GPU RGB expansion");
      check(draw.source->planes->valid(),"invalid immutable planes");
      coordinate_bytes+=draw.coordinates->pixels.size()*4;
    }
    if (!held) {held=picture.draws.front().source;frozen=held->planes->rgb();}
    const auto frame=freej_gpu::render_editor_preview(owner,1,picture,true);
    check(bool(frame.token),frame.reason);
    std::vector<unsigned char> gpu;
    owner.operate(owner.generation(),[&](auto*) {
      auto &pool=owner.resources(owner.generation());
      check(pool.drain() && pool.read(frame.token,gpu) && pool.release(frame.token),"collect and release plane frame");
      uploads=pool.uploads().nv12_uploads;uploaded_bytes=pool.uploads().upload_bytes;
      check(pool.stats().peak_bytes<=pool.stats().limit,"plane upload exceeded the owner budget");
    });
    const auto expected=cpu->prepare(tick,cpu->resolve(tick),stage);
    check(gpu==bytes(*expected),"native planes differ from the CPU materialized view");
    check(held->planes->rgb()==frozen,"retained planes changed on seek");
  }
  const auto stats=preview->preview_stats();
  check(stats.plane_publications>6 && stats.source_pixels==0 && stats.cpu_plane_materializations==0 &&
        stats.cpu_paint_pixels==0 && stats.decode_staged_preroll>0,"plane-only preview counters");
  check(uploads>=stats.plane_publications && uploaded_bytes>=coordinate_bytes+stats.plane_bytes,
        "owner did not count plane uploads independently of coordinate maps");
  check(cpu->preview_stats().cpu_plane_materializations>0,"observable CPU views did not materialize RGB");
  preview->reset(stage);
  check(held->planes->rgb()==frozen && held.use_count()==1,"reset invalidated old generation or retained it in the producer");
  check(FrameAccess::cpu(held)->pixels==frozen && held->pixels.empty(),"observable RGB view modified the frozen planes");

  auto cancelled=control();
  std::stop_source stop;
  cancelled.stop=stop.get_token();
  cancel=&stop;
  try {
    preview->prepare_preview(request(project,3,epoch++),cancelled);
    check(false,"cancelled source published a picture");
  } catch (const CompositionFailure &error) {
    check(error.code==CompositionError::cancelled,"wrong cancellation disposition");
  }
  cancel=nullptr;
  preview->reset(stage);
  check(held->planes->rgb()==frozen,"cancelled seek changed published frame");

  input=Input::hdr;
  const auto fallback=preview->prepare_preview(request(project,0,epoch++),stage);
  check(fallback.draws.size()==1 && !fallback.draws.front().source->planes &&
        fallback.draws.front().source->pixels.size()==17*13,"unsupported HDR did not use visible CPU RGB");
  input=Input::padded;
  auto effect=sequence(filtered);
  check(std::string(effect->preview_reason())=="none","isolated filter rejected the project");
  const auto tick=request(filtered,4);
  const auto filtered_picture=effect->prepare_preview(tick,stage);
  check(filtered_picture.cpu_frame && filtered_picture.draws.empty(),"fractional filtered opacity did not select the CPU frame");
  const auto filtered_reference=sequence(filtered);
  const auto filtered_rgb=filtered_reference->prepare(tick,filtered_reference->resolve(tick),stage);
  const auto plain_rgb=cpu->prepare(tick,cpu->resolve(tick),stage);
  check(effect->preview_stats().cpu_plane_materializations>0 &&
        filtered_picture.cpu_frame->pixels==filtered_rgb->pixels && filtered_rgb->pixels!=plain_rgb->pixels,
        "inserted filter did not consume RGB from the selected generation");
  filtered_reference->reset(stage);
  effect.reset();preview.reset();cpu.reset();
  check(released==0 && created==transfers,"backend reference accounting");
  for (auto *ref:retained_surfaces) av_buffer_unref(&ref);
  retained_surfaces.clear();
  for (auto *ref:retained) av_buffer_unref(&ref);
  retained.clear();
  check(released==created && held->planes->rgb()==frozen,"release of backend references changed or leaked planes");
  std::cout<<"PASS 5 seek comparisons, six GPU/CPU ticks, overlap, cancellation, HDR and filter conversion; "
           <<"plane_publications="<<stats.plane_publications<<" nv12_uploads="<<uploads<<" plane_bytes="<<stats.plane_bytes
           <<" staged="<<stats.decode_staged<<" staged_preroll="<<stats.decode_staged_preroll
           <<" retained="<<created<<" released="<<released<<"\n";
  return 0;
} catch (const std::exception &error) {
  for (auto *ref:retained_surfaces) av_buffer_unref(&ref);
  for (auto *ref:retained) av_buffer_unref(&ref);
  std::cerr<<"FAIL "<<error.what()<<"\n";
  return 1;
}
