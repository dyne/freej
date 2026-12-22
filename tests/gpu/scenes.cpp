#include <context.h>
#include <jsparser.h>
#include <sdl_screen.h>
#include <mixer.h>
#include "engine/frame_storage.h"
#include "editor/json.h"
#include "replay_fixture.h"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using freej_edit::Json;
using freej_engine::FrameAccess;
constexpr int width = 17, height = 11, pitch = (width + 3) * 4;
using freej_gpu_test::require;
using freej_gpu_test::pixels;
using freej_gpu_test::Tile;
Json scene(const std::string &name, const char *script, const std::string &control) {
    Context context;
    require(context.js->open_show(script) != 0, "load replay clock script");
    int count = name == "one-movie" ? 1 : name == "two-videos-logo-caption" ? 4 : 8;
    std::vector<std::unique_ptr<Tile>> tiles;
    std::vector<std::uint32_t> storage((width + 3) * height, 0x19a7c35e);
    SdlScreen screen(true);
    require(screen.init(width,height,32), "initialize offscreen production SDL screen");
    SDL_DestroySurface(screen.sdl_screen);
    screen.sdl_screen = SDL_CreateSurfaceFrom(width,height,freej_mixer::pixel_format(),storage.data(),pitch);
    require(bool(screen.sdl_screen), "wrap padded live target");
    screen.geo.bytewidth = pitch;
    screen.clear();
    for (int i = 0; i < count; ++i) {
        bool movie = name == "one-movie" || (name == "two-videos-logo-caption" && i < 2);
        tiles.push_back(std::make_unique<Tile>(i,5 + i % 2 * 2,3 + i % 3 * 2,movie));
        tiles.back()->publish(0);
    }
    Json::Array inputs;
    for (auto &tile : tiles) inputs.push_back(tile->describe());
    for (int i = 0; i < count; ++i) {
        int index = control == "order" ? count - 1 - i : i;
        require(screen.add_layer(tiles[index].get()), "attach generated live layer");
        require(tiles[index]->set_blit(tiles[index]->opaque ? "SDL" : "SRCALPHA"), "select live operation");
    }
    freej_mixer::Surface shadow(SDL_CreateSurface(width,height,freej_mixer::pixel_format()),SDL_DestroySurface);
    require(bool(shadow), "create independent portable mixer target");
    require(SDL_FillSurfaceRect(shadow.get(),nullptr,0), "clear mixer target");
    freej_mixer::Renderer mixer;
    Json::Array frames;
    for (int tick = 0; tick < 8; ++tick) {
        context.show_frame = tick;
        require(context.js->dispatch_show_frame(), "dispatch script clock exactly once");
        bool clear = name != "no-clear-feedback" || control == "clear";
        if (clear) { screen.clear(); require(SDL_FillSurfaceRect(shadow.get(),nullptr,0), "clear portable mixer"); }
        Json::Array generations, placements;
        std::vector<freej_mixer::Draw> draws;
        for (int i = 0; i < count; ++i) {
            auto &tile = *tiles[i];
            bool moving_movie = tile.opaque;
            // Ticks 2,3,4 in the first scene hold every input and change only angle.
            if (moving_movie && tick > 0 && !(name == "one-movie" && tick >= 2 && tick <= 4)) tile.publish(tick);
            int x = name == "one-movie" ? 3 : (i * 3 + tick) % 16 - 2;
            int y = name == "one-movie" ? 2 : (i * 2 + tick / 2) % 10 - 1;
            SDL_Rect box{x,y,int(tile.geo.w),int(tile.geo.h)};
            int angle = name == "one-movie" && tick == 3 ? 90 : name == "one-movie" && tick == 4 ? 180 : 0;
            tile.rotating = angle != 0; tile.rotate = angle;
            tile.antialias = false; tile.need_crop = true;
            tile.blitter->set_placement(box,LayoutFit::stretch,255);
            auto lease = FrameAccess::layer(tile);
            generations.emplace_back(std::int64_t(lease->generation));
            placements.emplace_back(Json::Object{{"x",x},{"y",y},{"angle",angle}});
            draws.push_back({{tile.buffer,int(tile.geo.w),int(tile.geo.h),int(tile.geo.bytewidth)},box,
                LayoutFit::stretch,255,tile.opaque ? freej_mixer::Operation::sdl : freej_mixer::Operation::source_alpha});
        }
        int focus = control == "focus" ? 0 : tick % count;
        require(screen.layers.select_only(tiles[focus].get()), "change live focus");
        require(screen.layers.selected() == tiles[focus].get(), "observe selected live layer");
        screen.blit_layers(false);
        const bool comparable = !(name == "one-movie" && (tick == 3 || tick == 4));
        if (comparable) {
            if (control == "order") std::reverse(draws.begin(),draws.end());
            const char *error = mixer.render(shadow.get(),draws);
            require(!error,error ? error : "portable mixer comparison");
            require(pixels(screen.get_surface(),width,height,pitch) ==
                pixels(shadow->pixels,width,height,shadow->pitch), "live/portable mixer pixels differ");
        }
        for (int y = 0; y < height; ++y) for (int x = width; x < pitch / 4; ++x)
            require(storage[y * (pitch / 4) + x] == 0x19a7c35e, "live destination padding changed");
        FrameAccess::capture(screen,true);
        const auto output = FrameAccess::viewport(screen);
        require(output && output->generation == std::uint64_t(tick + 1), "observe output publication generation");
        require(output->layout.width == width && output->layout.height == height &&
            output->layout.stride_bytes == width * 4 &&
            pixels(output->pixels.data(),width,height,output->layout.stride_bytes) ==
            pixels(screen.get_surface(),width,height,pitch), "captured publication differs from visible padded screen");
        frames.emplace_back(Json::Object{{"tick",tick},{"clock_num",tick},{"clock_den",25},
            {"script_dispatches",tick+1},{"output_generation",std::int64_t(output->generation)},
            {"source_generations",generations},{"focus",focus},{"placements",placements},
            {"clear",clear},{"mixer_compared",comparable},
            {"pixels",pixels(screen.get_surface(),width,height,pitch)}});
    }
    screen.reset();
    return Json::Object{{"name",name},{"width",width},{"height",height},{"row_stride",pitch},
        {"inputs",inputs},{"frames",frames}};
}
}
int main(int argc,char **argv) {
    try {
        require(argc == 4,"usage: gpu-scenes-driver output.json clock.js normal|order|clear|focus");
        const std::string mode = argv[3];
        require(mode == "normal" || mode == "order" || mode == "clear" || mode == "focus", "unknown control");
        require(SDL_Init(0),"initialize CPU SDL");
        Json::Array scenes;
        for (const char *name : {"one-movie","two-videos-logo-caption","eight-translucent-tiles","no-clear-feedback"})
            scenes.push_back(scene(name,argv[2],argv[3]));
        std::ofstream out(argv[1]);
        out << Json(scenes).dump() << '\n'; out.close();
        require(bool(out),"write live replay capture");
        SDL_Quit(); return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr,"gpu-scenes: %s (%s)\n",error.what(),SDL_GetError());
        SDL_Quit(); return 1;
    }
}
