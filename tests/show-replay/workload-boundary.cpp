#include <context.h>
#include <frei0r_freej.h>
#include "filter_chain.h"
#include <algorithm>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void require(bool value, const char *message) {
  if (!value) throw std::runtime_error(message);
}
}

int main() {
  try {
    Context context;
    auto *prototype = context.filters.search("Invert0r");
    require(prototype, "bundled Invert0r must be registered");
    freej_engine::FilterChain chain;
    chain.add(std::shared_ptr<FilterInstance>(prototype->new_instance()));
    struct Invalid { const char *name; int width, height, pitch; bool null; };
    // Rejection must occur before any pointer is read or a plugin is called.
    const Invalid invalid[] = {
      {"null",8,8,32,true}, {"short-stride",8,8,31,false},
      {"negative-stride",8,8,-32,false}, {"zero-stride",8,8,0,false},
      {"small-width",7,8,32,false}, {"small-height",8,7,32,false},
      {"unaligned-width",9,8,36,false}, {"unaligned-height",8,9,32,false},
      {"oversize-width",2056,8,8224,false}, {"oversize-height",8,2056,32,false},
      {"1440p-filter",2560,1440,10240,false}, {"4k-filter",3840,2160,15360,false}
    };
    std::uint32_t sentinel = 0xff123456;
    for (const auto &row : invalid) {
      bool rejected = false;
      try { chain.process({row.null ? nullptr : &sentinel,row.width,row.height,row.pitch},0); }
      catch (const std::runtime_error &error) {
        rejected = std::string(error.what()).find("geometry requires") != std::string::npos;
      }
      require(rejected && sentinel == 0xff123456, "invalid filter boundary admitted");
      std::printf("PASS %s rejected-before-dispatch\n",row.name);
    }
    // A padded stride is valid: poison padding, preserve input, check every
    // output byte against the independent invert formula, including alpha.
    for (const int width : {8,16,2048}) {
      const int height=8, pitch=width*4+16;
      std::vector<std::uint32_t> input(std::size_t(pitch/4)*height,0xdeadc0de);
      for (int y=0;y<height;++y)
        for (int x=0;x<width;++x) input[y*(pitch/4)+x]=0x7f102030u+unsigned(x);
      const auto original=input;
      const auto output=chain.process({input.data(),width,height,pitch},0.125);
      require(output.width==width && output.height==height && output.pitch==width*4,
              "packed layout changed");
      const auto *pixels=static_cast<const std::uint32_t *>(output.pixels);
      for (int y=0;y<height;++y)
        for (int x=0;x<width;++x)
          require(pixels[y*width+x] == (input[y*(pitch/4)+x]^0x00ffffffu),
                  "padded input pixels or alpha changed");
      require(input==original,"filter changed input or padding");
      std::printf("PASS padded-%d exact-pixels-and-alpha\n",width);
    }
    return 0;
  } catch (const std::exception &error) {
    std::fprintf(stderr,"%s\n",error.what());
    return 1;
  }
}
