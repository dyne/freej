#include <context.h>
#include <jsparser.h>
#include <sdl_screen.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <fstream>
#include <stdexcept>

int main(int argc,char **argv) {
  try {
    if (argc!=5) throw std::invalid_argument("expected show, width, height and output");
    const auto width=std::stoi(argv[2]),height=std::stoi(argv[3]);
    Context context;
    auto surface=std::make_unique<SdlScreen>();
    context.poll_events=false;
    if (!surface->init(width,height,32) || !context.add_screen(surface.get()))
      throw std::runtime_error("could not initialize rehearsal viewport");
    auto &viewport=*surface.release();
    if (!context.js->open(argv[1])) throw std::runtime_error("could not open rehearsal show");

    std::ofstream out(argv[4],std::ios::binary);
    constexpr std::array selected{0,15,30,60};
    for (int frame=0;frame<=selected.back();++frame) {
      context.cafudda(0);
      if (std::find(selected.begin(),selected.end(),frame)==selected.end()) continue;
      for (int y=0;y<height;++y) {
        const auto *pixels=static_cast<const std::uint32_t *>(viewport.coords(0,y));
        for (int x=0;x<width;++x) {
          const auto pixel=pixels[x];
          const char rgb[]{char(pixel>>16),char(pixel>>8),char(pixel)};
          out.write(rgb,sizeof(rgb));
        }
      }
    }
    out.close();
    if (!out) throw std::runtime_error("could not write rehearsal frames");
    return 0;
  } catch (const std::exception &failure) {
    std::fprintf(stderr,"%s\n",failure.what());
    return 1;
  }
}
