#include <config.h>
#include <video_layer.h>
#include <cstdlib>
#include <iostream>
#include <vector>
#include <algorithm>
static void check(bool result,const char *label) {
  if(!result) { std::cerr << "FAIL " << label << '\n'; std::exit(1); }
}
static std::vector<std::uint32_t> frames(VideoLayer &layer,int count) {
  std::vector<std::uint32_t> result;
  for(int i=0;i<count;++i) {
    const auto *pixels=static_cast<const std::uint32_t *>(layer.feed());
    check(pixels,"live video frame");
    result.insert(result.end(),pixels,pixels+80*64);
  }
  return result;
}
int main(int argc,char **argv) {
  const char *clip=argc==2 ? argv[1] : std::getenv("MOVIE_TEST_CLIP");
  check(clip,"clip");
  setenv("FREEJ_MOVIE_DECODE","off",1);
  VideoLayer cpu,hardware;
  check(cpu.open(clip),"live software");
  auto baseline=frames(cpu,12);
  setenv("FREEJ_MOVIE_DECODE","vaapi",1);
  setenv("FREEJ_MOVIE_DEVICE","/freej-no-such-vaapi-device",1);
  check(hardware.open(clip),"live device fallback");
  check(frames(hardware,12)==baseline,"live complete frame sequence");
  hardware.to_seek=237500;
  auto sought=frames(hardware,7);
  check(std::equal(sought.begin(),sought.end(),baseline.begin()+5*80*64),"live seek preserves identity");
  hardware.close();
  check(hardware.open(clip) && frames(hardware,12)==baseline,"live stop and reopen");
#if !defined(FREEJ_STRICT_STATIC) && !defined(__EMSCRIPTEN__)
  setenv("FREEJ_MOVIE_DECODE","invalid",1);
  check(!hardware.open(clip),"invalid live policy rejected");
#endif
  std::cout << "PASS live fallback, 12 frames, seek, stop/reopen and independent policy\n";
}
