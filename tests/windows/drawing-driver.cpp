// Linux-only harness for the actual Windows show/drawing sources. Provider
// discovery and Win32 are outside this portable correctness test.
#include <config.h>
#include <plugger.h>
#include <cairo.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <codecvt>
#include <cstdio>
#include <cstdlib>
#include <future>
#include <locale>
#include <new>
#include <stdexcept>
#include <vector>
#include "windows/show_host.h"
#include "show_observation.h"
#include <js/Initialization.h>

namespace {
unsigned allocations = 0, failures = 0, copies = 0;
std::size_t copy_bytes = 0;
struct Work {
    std::size_t surface_attempts=0, surface_bytes=0, live_bytes=0, peak_bytes=0;
    std::size_t paints=0, fills=0, strokes=0, alpha_paints=0, linear_gradients=0, radial_gradients=0;
} work;
cairo_user_data_key_t ownership_key;
bool observing_work() { return std::getenv("FREEJ_DRAWING_WORK") != nullptr; }
int fixture_width() { const auto *v=std::getenv("FREEJ_DRAWING_WIDTH");return v?std::atoi(v):13; }
int fixture_height() { const auto *v=std::getenv("FREEJ_DRAWING_HEIGHT");return v?std::atoi(v):11; }
bool fixture(cairo_surface_t *surface) {
    return cairo_surface_get_type(surface) == CAIRO_SURFACE_TYPE_IMAGE &&
        cairo_image_surface_get_width(surface) == fixture_width() && cairo_image_surface_get_height(surface) == fixture_height();
}
void retired(void *bytes) {
    work.live_bytes-=*static_cast<std::size_t *>(bytes);
    delete static_cast<std::size_t *>(bytes);
}
void report() {
    if (const auto *path=std::getenv("FREEJ_DRAWING_WORK")) if(auto *file=std::fopen(path,"wb")) {
        std::fprintf(file,"{\"surface_attempts\":%zu,\"surface_bytes\":%zu,\"live_bytes\":%zu,\"peak_bytes\":%zu,"
            "\"paints\":%zu,\"fills\":%zu,\"strokes\":%zu,\"alpha_paints\":%zu,\"linear_gradients\":%zu,\"radial_gradients\":%zu}\n",
            work.surface_attempts,work.surface_bytes,work.live_bytes,work.peak_bytes,work.paints,work.fills,
            work.strokes,work.alpha_paints,work.linear_gradients,work.radial_gradients);
        std::fclose(file);
    }
    const auto *path = std::getenv("FREEJ_DRAWING_COUNTS");
    if (!path) return;
    if (auto *file = std::fopen(path, "wb")) {
        std::fprintf(file, "{\"allocations\":%u,\"failed_allocations\":%u,\"copies\":%u,\"copy_bytes\":%zu}\n",
                     allocations, failures, copies, copy_bytes);
        std::fclose(file);
    }
}
}
extern "C" cairo_surface_t *__real_cairo_image_surface_create(cairo_format_t, int, int);
extern "C" cairo_surface_t *__wrap_cairo_image_surface_create(cairo_format_t format, int width, int height) {
    if (width == fixture_width() && height == fixture_height()) {
        ++allocations;
        if (const auto *at = std::getenv("FREEJ_DRAWING_FAIL_AT"); at && allocations == std::strtoul(at, nullptr, 10)) {
            ++failures;
            if (std::getenv("FREEJ_DRAWING_BAD_ALLOC")) throw std::bad_alloc();
            return __real_cairo_image_surface_create(format, -1, -1);
        }
    }
    auto *surface=__real_cairo_image_surface_create(format, width, height);
    if(observing_work() && fixture(surface)) {
        ++work.surface_attempts;
        const auto bytes=std::size_t(cairo_image_surface_get_stride(surface))*height;
        auto *owned=new std::size_t(bytes);
        if(cairo_surface_set_user_data(surface,&ownership_key,owned,retired)!=CAIRO_STATUS_SUCCESS) {
            delete owned;throw std::bad_alloc();
        }
        work.surface_bytes+=bytes;work.live_bytes+=bytes;
        work.peak_bytes=std::max(work.peak_bytes,work.live_bytes);
    }
    return surface;
}
extern "C" void __real_cairo_paint(cairo_t *);
extern "C" void __wrap_cairo_paint(cairo_t *cr) {
    if (fixture(cairo_get_target(cr)) && cairo_pattern_get_type(cairo_get_source(cr)) == CAIRO_PATTERN_TYPE_SURFACE) {
        ++copies;
        copy_bytes += std::size_t(cairo_image_surface_get_stride(cairo_get_target(cr))) * fixture_height();
    }
    if(observing_work() && fixture(cairo_get_target(cr)))++work.paints;
    __real_cairo_paint(cr);
}
extern "C" void __real_cairo_fill(cairo_t *);
extern "C" void __wrap_cairo_fill(cairo_t *cr) {
    if(observing_work() && fixture(cairo_get_target(cr)))++work.fills;
    __real_cairo_fill(cr);
}
extern "C" void __real_cairo_stroke(cairo_t *);
extern "C" void __wrap_cairo_stroke(cairo_t *cr) {
    if(observing_work() && fixture(cairo_get_target(cr)))++work.strokes;
    __real_cairo_stroke(cr);
}
extern "C" void __real_cairo_paint_with_alpha(cairo_t *,double);
extern "C" void __wrap_cairo_paint_with_alpha(cairo_t *cr,double alpha) {
    if(observing_work() && fixture(cairo_get_target(cr)))++work.alpha_paints;
    __real_cairo_paint_with_alpha(cr,alpha);
}
extern "C" cairo_pattern_t *__real_cairo_pattern_create_linear(double,double,double,double);
extern "C" cairo_pattern_t *__wrap_cairo_pattern_create_linear(double a,double b,double c,double d) {
    if(observing_work())++work.linear_gradients;
    return __real_cairo_pattern_create_linear(a,b,c,d);
}
extern "C" cairo_pattern_t *__real_cairo_pattern_create_radial(double,double,double,double,double,double);
extern "C" cairo_pattern_t *__wrap_cairo_pattern_create_radial(double a,double b,double c,double d,double e,double f) {
    if(observing_work())++work.radial_gradients;
    return __real_cairo_pattern_create_radial(a,b,c,d,e,f);
}

// Capture the native composition before the preview sheet scales it. The tap
// is inert unless an explicitly selected cue and output directory are supplied.
extern "C" void __real__ZN10freej_show10ShowWriter5writeER11SDL_Surfacei(void *,SDL_Surface &,int);
extern "C" void __wrap__ZN10freej_show10ShowWriter5writeER11SDL_Surfacei(void *writer,SDL_Surface &surface,int index) {
    const auto *selected=std::getenv("FREEJ_DRAWING_CUES");
    const auto *directory=std::getenv("FREEJ_DRAWING_CUE_DIRECTORY");
    bool capture=false;
    if(selected && directory) while(*selected) {
        char *end=nullptr;
        const auto value=std::strtol(selected,&end,10);
        if(end==selected)throw std::runtime_error("invalid test cue selector");
        capture|=value==index;
        if(!*end)break;
        if(*end!=',')throw std::runtime_error("invalid test cue separator");
        selected=end+1;
    }
    if(capture) {
        std::vector<unsigned char> rgba(std::size_t(surface.w)*surface.h*4);
        if(!SDL_ConvertPixels(surface.w,surface.h,surface.format,surface.pixels,surface.pitch,
            SDL_PIXELFORMAT_RGBA32,rgba.data(),surface.w*4))throw std::runtime_error("test cue conversion");
        const auto path=std::string(directory)+"/"+std::to_string(index)+".rgba";
        auto *file=std::fopen(path.c_str(),"wb");
        if(!file)throw std::runtime_error("test cue output");
        const auto written=std::fwrite(rgba.data(),1,rgba.size(),file);
        const auto closed=std::fclose(file);
        if(written!=rgba.size() || closed)throw std::runtime_error("test cue write");
    }
    __real__ZN10freej_show10ShowWriter5writeER11SDL_Surfacei(writer,surface,index);
    if (!index && std::getenv("FREEJ_TEST_CLOSE_MONITOR")) {
        SDL_Event quit{};
        quit.type = SDL_EVENT_QUIT;
        if (!SDL_PushEvent(&quit)) throw std::runtime_error("queue monitor close");
    }
}

std::vector<Plugger::DllInfo> Plugger::dll_inventory() { return {}; }
const char *Plugger::frei0r_kind(int kind) {
    return kind == 0 ? "filter" : kind == 1 ? "generator" : "mixer";
}
std::shared_ptr<FilterInstance> Plugger::create_generator(const std::string &) {
    throw std::runtime_error("Windows generator/DLL provider unavailable in Linux harness");
}
int wmain(int argc, wchar_t **argv);
int show_ticks_driver(int argc,char **argv);

static void check_request_clients(const char *file) {
    if (!JS_Init()) throw std::runtime_error("initialize request test runtime");
    struct Shutdown { ~Shutdown() { JS_ShutDown(); } } shutdown;
    std::vector<std::uint8_t> first_pixels;
    std::promise<void> first_at_sink, second_at_sink, first_finished;
    auto first_ready = first_at_sink.get_future();
    auto second_ready = second_at_sink.get_future();
    auto first_done = first_finished.get_future();
    const auto wait = [](auto &gate) {
        if (gate.wait_for(std::chrono::seconds(5)) != std::future_status::ready)
            throw std::runtime_error("request client did not reach synchronization point");
        gate.get();
    };
    auto render = [&](auto receive) {
        freej_windows::ShowHost host;
        freej_windows::ShowExport output;
        output.width = output.height = 16;
        output.fps_num = 30000;
        output.fps_den = 1001;
        output.frames = 3;
        std::vector<int> frames;
        host.execute(file, &output, {}, [&](const freej_engine::FrameLease &frame, int index) {
            if (frame->layout.width != 16 || frame->layout.height != 16)
                throw std::runtime_error("request client canvas changed");
            frames.push_back(index);
            std::vector<std::uint8_t> rgba;
            freej_show::show_rgba(*frame,rgba,std::uint64_t(index),freej_show::PixelObserver::frames);
            if (rgba.size()!=16*16*4 || frame->generation!=std::uint64_t(index+1))
                throw std::runtime_error("SDK frame generation or packing changed");
            return receive(index,rgba);
        });
        return frames;
    };
    auto first = std::async(std::launch::async, [&] {
        return render([&](int index,const auto &rgba) {
            if (index != 0) throw std::runtime_error("cancelled client received a second frame");
            first_pixels=rgba;
            first_at_sink.set_value();
            wait(second_ready);
            return false;
        });
    });
    wait(first_ready);
    auto second = std::async(std::launch::async, [&] {
        return render([&](int index,const auto &rgba) {
            if (index == 0) {
                if(rgba!=first_pixels)throw std::runtime_error("parallel client observed a different first frame");
                second_at_sink.set_value();
                wait(first_done);
            }
            return true;
        });
    });
    first.wait();
    first_finished.set_value();
    if (first.get() != std::vector<int>{0} || second.get() != std::vector<int>{0, 1, 2})
        throw std::runtime_error("cancellation affected the other request");
    const auto reloaded=render([&](int index,const auto &rgba) {
        if(index!=0 || rgba!=first_pixels)throw std::runtime_error("reloaded request did not begin at frame zero");
        return false;
    });
    if(reloaded!=std::vector<int>{0})throw std::runtime_error("reload cancellation delivered an extra frame");
}

int main(int argc, char **argv) {
    if (argc>1 && std::string_view(argv[1]).starts_with("--show-ticks"))
        return show_ticks_driver(argc,argv);
    if (argc == 3 && std::string_view(argv[1]) == "--request-clients") {
        check_request_clients(argv[2]);
        return 0;
    }
    std::atexit(report);
    std::wstring_convert<std::codecvt_utf8<wchar_t>> convert;
    std::vector<std::wstring> values;
    for (int n = 0; n < argc; ++n) values.push_back(convert.from_bytes(argv[n]));
    std::vector<wchar_t *> wide;
    for (auto &value : values) wide.push_back(value.data());
    wide.push_back(nullptr);
    return wmain(argc, wide.data());
}
