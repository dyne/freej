#pragma once
#include "nv12.h"
extern "C" {
#include <libavcodec/codec_par.h>
#include <libavutil/frame.h>
}
namespace freej_media {
struct Nv12Input {
  std::shared_ptr<const Nv12> planes;
  const char *reason="nv12-metadata-fallback";
  bool invalid=false;
};
inline __attribute__((visibility("hidden"))) bool nv12_rows(const AVFrame &f,int plane,unsigned rows,unsigned bytes) {
  const auto *buffer=av_frame_get_plane_buffer(&f,plane);
  if(!buffer || !f.data[plane] || !rows || !bytes)return false;
  const auto base=reinterpret_cast<std::uintptr_t>(buffer->data);
  const auto data=reinterpret_cast<std::uintptr_t>(f.data[plane]);
  if(buffer->size>UINTPTR_MAX-base || data<base || data>base+buffer->size)return false;
  const auto end=base+buffer->size;
  const auto stride=std::int64_t(f.linesize[plane]);
  const auto pitch=std::uint64_t(stride<0?-stride:stride);
  // Even a single-row view must not pass an unrepresentable or unbacked
  // stride to swscale when plane admission falls back to CPU conversion.
  if(pitch<bytes || pitch>std::uint64_t(INT32_MAX) || pitch>buffer->size)return false;
  const auto delta=pitch*(rows-1);
  if(stride<0) {
    if(delta>data-base)return false;
    return bytes<=end-data;
  }
  if(delta>end-data)return false;
  return bytes<=end-data-delta;
}
inline __attribute__((visibility("hidden"))) Nv12Input copy_nv12(const AVFrame &source,unsigned width,unsigned height,
    const AVCodecParameters *stream=nullptr) {
  if(source.width<=0 || source.height<=0)
    return {{},"nv12-extent",true};
  const unsigned w=source.width,h=source.height,pitch=((w+1)/2)*2;
  if(source.crop_left>=w || source.crop_right>=w-source.crop_left ||
     source.crop_top>=h || source.crop_bottom>=h-source.crop_top)
    return {{},"nv12-crop",true};
  const auto visible_w=w-source.crop_left-source.crop_right;
  const auto visible_h=h-source.crop_top-source.crop_bottom;
  if(visible_w!=width || visible_h!=height)return {{},"nv12-dimensions",true};
  if(!nv12_rows(source,0,h,w) || !nv12_rows(source,1,(h+1)/2,pitch))
    return {{},"nv12-row-bounds",true};
  // These are plane-upload limits, not validity limits for CPU decoding.
  // Validate all row views before falling back, without copying plane bytes.
  if(w>8192 || h>8192)return {{},"nv12-extent-fallback",false};
  if(h+(h+1)/2>8192)return {{},"nv12-packed-extent-fallback",false};
  // Extents are bounded above before either multiplication or allocation.
  const auto plane_bytes=std::uint64_t(pitch)*(h+(h+1)/2);
  const auto rgb_bytes=std::uint64_t(visible_w)*visible_h*4;
  constexpr std::uint64_t budget=64*1024*1024;
  if(rgb_bytes>budget || plane_bytes>budget-rgb_bytes)
    return {{},"nv12-byte-budget-fallback",false};
  for(auto kind:{AV_FRAME_DATA_MASTERING_DISPLAY_METADATA,AV_FRAME_DATA_CONTENT_LIGHT_LEVEL,
      AV_FRAME_DATA_DYNAMIC_HDR_PLUS,AV_FRAME_DATA_DYNAMIC_HDR_VIVID,AV_FRAME_DATA_DOVI_RPU_BUFFER,
      AV_FRAME_DATA_DOVI_METADATA,AV_FRAME_DATA_ICC_PROFILE})
    if(av_frame_get_side_data(&source,kind))return {{},"nv12-hdr-or-profile-fallback",false};
  if(stream)
    for(auto kind:{AV_PKT_DATA_MASTERING_DISPLAY_METADATA,AV_PKT_DATA_CONTENT_LIGHT_LEVEL,
        AV_PKT_DATA_DYNAMIC_HDR10_PLUS,AV_PKT_DATA_DOVI_CONF,AV_PKT_DATA_ICC_PROFILE})
      if(av_packet_side_data_get(stream->coded_side_data,stream->nb_coded_side_data,kind))
        return {{},"nv12-hdr-or-profile-fallback",false};
  const auto space=stream && source.colorspace==AVCOL_SPC_UNSPECIFIED ? stream->color_space : source.colorspace;
  const auto trc=stream && source.color_trc==AVCOL_TRC_UNSPECIFIED ? stream->color_trc : source.color_trc;
  const auto prim=stream && source.color_primaries==AVCOL_PRI_UNSPECIFIED ? stream->color_primaries : source.color_primaries;
  const auto location=stream && source.chroma_location==AVCHROMA_LOC_UNSPECIFIED ? stream->chroma_location : source.chroma_location;
  const auto levels=stream && source.color_range==AVCOL_RANGE_UNSPECIFIED ? stream->color_range : source.color_range;
  const bool matrix=space==AVCOL_SPC_UNSPECIFIED || space==AVCOL_SPC_BT709 ||
    space==AVCOL_SPC_BT470BG || space==AVCOL_SPC_SMPTE170M;
  const bool transfer=trc==AVCOL_TRC_UNSPECIFIED || trc==AVCOL_TRC_BT709 || trc==AVCOL_TRC_GAMMA22 ||
    trc==AVCOL_TRC_GAMMA28 || trc==AVCOL_TRC_SMPTE170M || trc==AVCOL_TRC_IEC61966_2_1;
  const bool primaries=prim==AVCOL_PRI_UNSPECIFIED || prim==AVCOL_PRI_BT709 ||
    prim==AVCOL_PRI_BT470BG || prim==AVCOL_PRI_SMPTE170M;
  const bool chroma=location==AVCHROMA_LOC_UNSPECIFIED || location==AVCHROMA_LOC_LEFT || location==AVCHROMA_LOC_CENTER;
  const bool range=levels==AVCOL_RANGE_UNSPECIFIED || levels==AVCOL_RANGE_MPEG || levels==AVCOL_RANGE_JPEG;
  if(!matrix || !transfer || !primaries || !chroma || !range)return {};
  AVFrame *retained=av_frame_clone(&source);
  if(!retained)return {{},"nv12-retain",true};
  struct Release {AVFrame *frame;~Release(){av_frame_free(&frame);}} release{retained};
  auto planes=std::make_shared<Nv12>();
  planes->width=w;planes->height=h;
  planes->left=source.crop_left;planes->right=source.crop_right;
  planes->top=source.crop_top;planes->bottom=source.crop_bottom;
  planes->bt709=space==AVCOL_SPC_BT709;
  planes->full=levels==AVCOL_RANGE_JPEG;
  planes->chroma=location==AVCHROMA_LOC_CENTER ? Nv12::Chroma::center : Nv12::Chroma::left;
  planes->y.resize(std::size_t(w)*h);planes->uv.resize(std::size_t(pitch)*((h+1)/2));
  for(unsigned row=0;row<h;++row)
    std::copy_n(retained->data[0]+std::ptrdiff_t(row)*retained->linesize[0],w,planes->y.data()+std::size_t(row)*w);
  for(unsigned row=0;row<(h+1)/2;++row)
    std::copy_n(retained->data[1]+std::ptrdiff_t(row)*retained->linesize[1],pitch,planes->uv.data()+std::size_t(row)*pitch);
  return {planes,"none",false};
}
}
