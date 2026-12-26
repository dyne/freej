#include "../../src/media/nv12_frame.h"
#include "../../src/media/movie_decoder.h"
#include "../../src/engine/frame_storage.h"
#include <iostream>
#include <cstdlib>
#include <limits>
using namespace freej_media;
static void check(bool result,const char *label) {
  if(!result){std::cerr<<"FAIL "<<label<<'\n';std::exit(1);}
}
int main(int argc,char **argv) {
  AVFrame *f=av_frame_alloc();f->format=AV_PIX_FMT_NV12;f->width=19;f->height=11;
  check(av_frame_get_buffer(f,32)==0,"padded frame allocation");
  for(int row=0;row<11;++row)for(int col=0;col<19;++col)f->data[0][row*f->linesize[0]+col]=(row*11+col*13)%256;
  for(int row=0;row<6;++row)for(int col=0;col<20;++col)f->data[1][row*f->linesize[1]+col]=(row*31+col*7)%256;
  auto owned=copy_nv12(*f,19,11);
  check(owned.planes && !owned.invalid,"padded odd planes");
  f->crop_left=1;f->crop_right=2;f->crop_top=1;f->crop_bottom=2;
  auto cropped=copy_nv12(*f,16,8);
  check(cropped.planes && cropped.planes->rgb().size()==128,"crop geometry");
  f->crop_left=std::numeric_limits<std::size_t>::max();
  check(copy_nv12(*f,16,8).invalid,"size_t crop overflow");
  f->crop_left=f->crop_right=f->crop_top=f->crop_bottom=0;
  for(auto kind:{AV_FRAME_DATA_MASTERING_DISPLAY_METADATA,AV_FRAME_DATA_CONTENT_LIGHT_LEVEL,
      AV_FRAME_DATA_DYNAMIC_HDR_PLUS,AV_FRAME_DATA_DYNAMIC_HDR_VIVID,AV_FRAME_DATA_DOVI_RPU_BUFFER,
      AV_FRAME_DATA_DOVI_METADATA,AV_FRAME_DATA_ICC_PROFILE}) {
    check(av_frame_new_side_data(f,kind,32),"side data allocation");
    check(!copy_nv12(*f,19,11).planes,"HDR and color profile fallback");
    av_frame_remove_side_data(f,kind);
  }
  for(auto primaries:{AVCOL_PRI_BT2020,AVCOL_PRI_SMPTE431,AVCOL_PRI_SMPTE432}) {
    f->color_primaries=primaries;
    check(!copy_nv12(*f,19,11).planes,"unqualified gamut");
  }
  f->color_primaries=AVCOL_PRI_UNSPECIFIED;
  for(auto transfer:{AVCOL_TRC_SMPTE2084,AVCOL_TRC_ARIB_STD_B67}) {
    f->color_trc=transfer;check(!copy_nv12(*f,19,11).planes,"HDR transfer");
  }
  f->color_trc=AVCOL_TRC_UNSPECIFIED;
  f->chroma_location=AVCHROMA_LOC_TOPLEFT;
  check(!copy_nv12(*f,19,11).planes,"unqualified chroma");
  f->chroma_location=AVCHROMA_LOC_UNSPECIFIED;
  auto *original=f->data[0];const auto stride=f->linesize[0];
  f->data[0]+=10*stride;f->linesize[0]=-stride;
  auto negative=copy_nv12(*f,19,11);
  check(negative.planes && negative.planes->y[0]==owned.planes->y[190],"negative stride");
  f->data[0]=f->buf[0]->data+f->buf[0]->size-1;
  check(copy_nv12(*f,19,11).invalid,"row view exceeds buffer");
  f->data[0]=original;f->linesize[0]=stride;
  av_frame_free(&f);
  check(owned.planes->rgb().size()==209,"owned bytes survive AVFrame release");

  freej_engine::FrameStore store;
  store.publish(store.prepare_planes(owned.planes));
  auto lease=store.acquire();auto cpu=freej_engine::FrameAccess::cpu(lease);
  check(lease->pixels.empty() && cpu->pixels.size()==209 && lease->generation==cpu->generation,
    "CPU view keeps immutable plane generation");
  lease.reset();cpu.reset();
  std::vector<std::uint32_t> rgb(209,0xff123456);
  store.publish(store.prepare(rgb.data(),{19,11,76,freej_engine::FrameFormat::rgba32}));
  auto reused=store.prepare(rgb.data(),{19,11,76,freej_engine::FrameFormat::rgba32});
  check(!reused->planes && reused->pixels==rgb,"normal reuse clears plane attachment");
  check(argc==2,"movie fixture");
  MovieDecoder movie;check(movie.open(argv[1]),"movie open");
  movie.set_plane_output(true);MovieDecoder::Frame frame;
  frame.planes=owned.planes;
  auto status=movie.next(frame);
  check(!frame.planes,"audio/again or unsupported format clears old plane");
  check(status!=MovieDecoder::Result::error,"software fallback");
  check(movie.seek(237500),"seek");
  check(!frame.planes,"no borrowed stale plane after seek");
  std::cout<<"PASS NV12 metadata, row extents, padded/negative/cropped planes, lifetime, CPU view and reuse\n";
}
