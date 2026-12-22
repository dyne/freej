#include "replay_fixture.h"
#include "gpu/cpu_replay.h"
#include "editor/media.h"
#include <sdl_screen.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <fstream>
#include <memory>
#include <thread>
#if defined(__unix__) || defined(__APPLE__)
#include <sys/resource.h>
#endif

namespace {
using namespace freej_gpu_test;
using Clock = std::chrono::steady_clock;
using Ns = std::chrono::nanoseconds;
constexpr std::array<const char *,17> metric_names{"preparation_ns","filters_ns","controls_ns",
    "placement_ns","blend_ns","compose_ns","clear_ns","cpu_materialization_ns","completion_ns",
    "cpu_ns","cadence_wait_ns","injected_wait_ns","submit_ns","presentation_wait_ns",
    "upload_bytes","download_bytes","late_ns"};
struct Sample {
    int tick;
    const char *kind;
    std::int64_t release, begin, deadline, complete, generation, filters, placement, blend;
    bool injected, late;
    std::array<std::int64_t,17> metrics;
};
std::int64_t elapsed(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration_cast<Ns>(b - a).count();
}
std::int64_t cpu() {
    const auto value = std::clock();
    require(value != std::clock_t(-1), "process CPU clock unavailable");
    return std::int64_t(double(value) * 1000000000.0 / CLOCKS_PER_SEC);
}
int number(const char *text, int low, int high) {
    std::size_t end = 0;
    int result = std::stoi(text, &end);
    require(end == std::string(text).size() && result >= low && result <= high, "argument out of range");
    return result;
}
Json percentile(std::vector<std::int64_t> values) {
    std::sort(values.begin(),values.end());
    auto rank = [&](double q) { return values.at(std::size_t(std::ceil(q * values.size())) - 1); };
    return Json::Object{{"count",int(values.size())},{"p50",rank(.50)},{"p95",rank(.95)},{"p99",rank(.99)}};
}
Json rss() {
#if defined(__unix__) || defined(__APPLE__)
    rusage usage{};
    if (getrusage(RUSAGE_SELF,&usage) != 0) return nullptr;
#if defined(__APPLE__)
    return std::int64_t(usage.ru_maxrss);
#else
    return std::int64_t(usage.ru_maxrss) * 1024;
#endif
#else
    return nullptr;
#endif
}
Json run(const std::string &name, int width, int height, int samples, int warmup,
         bool paced, std::int64_t period, std::int64_t delay, const std::string &delay_kind) {
    const auto startup = Clock::now();
    const auto startup_cpu = cpu();
    require(SDL_Init(0),"initialize CPU SDL");
    int count = name == "one-movie" ? 1 : name == "two-videos-logo-caption" ? 4 : 8;
    std::vector<std::unique_ptr<Tile>> tiles;
    SdlScreen screen(true);
    require(screen.init(width,height,32),"initialize production offscreen screen");
    for (int i = 0; i < count; ++i) {
        bool movie = name == "one-movie" || (name == "two-videos-logo-caption" && i < 2);
        int w = movie ? width : name == "two-videos-logo-caption" ? std::max(3,(width / 7) | 1) : std::max(3,(width / 2) | 1);
        int h = movie ? height : name == "two-videos-logo-caption" ? std::max(3,(height / 7) | 1) : std::max(3,(height / 2) | 1);
        tiles.push_back(std::make_unique<Tile>(i,w,h,movie));
        tiles.back()->publish(0);
        require(screen.add_layer(tiles.back().get()),"attach replay source");
        require(tiles.back()->set_blit(movie ? "SDL" : "SRCALPHA"),"select production blit");
    }
    const auto cold_setup_ns = elapsed(startup,Clock::now());
    const auto cold_setup_cpu_ns = cpu() - startup_cpu;
    // Hashes are outside every sample and outside the cadence/deadline epoch.
    Json::Array inputs;
    for (const auto &tile : tiles) inputs.emplace_back(Json::Object{{"id",tile->id},
        {"width",int(tile->geo.w)},{"height",int(tile->geo.h)},{"input_stride",tile->input_stride},
        {"sha256",freej_edit::digest_bytes(reinterpret_cast<const std::uint8_t *>(tile->input.data()),tile->input.size() * sizeof(std::uint32_t))}});
    std::vector<Sample> captured;
    captured.reserve(1 + warmup + samples);
    const auto epoch = Clock::now();
    for (int tick = 0; tick < 1 + warmup + samples; ++tick) {
        const char *kind = tick == 0 ? "cold" : tick <= warmup ? "warmup" : "measured";
        const auto scheduled_release = paced ? epoch + Ns(period * tick) : Clock::now();
        const auto wait_begin = Clock::now();
        if (paced) std::this_thread::sleep_until(scheduled_release);
        const auto begin = Clock::now();
        const auto cpu_begin = cpu();
        const auto deadline = scheduled_release + Ns(period);
        freej_gpu::CpuReplay phases;
        freej_gpu::CpuReplay::Binding binding(phases);
        const auto prepare_begin = Clock::now();
        if (tick) for (auto &tile : tiles) if (tile->opaque) tile->publish(tick);
        const auto prepare_total = elapsed(prepare_begin,Clock::now());
        const auto controls_begin = Clock::now();
        for (auto &tile : tiles) {
            int x = tile->opaque ? 0 : (tile->id * width / 5 + tick * 3) % width - int(tile->geo.w) / 4;
            int y = tile->opaque ? 0 : (tile->id * height / 5 + tick) % height - int(tile->geo.h) / 4;
            tile->need_crop = true;
            tile->blitter->set_placement(SDL_Rect{x,y,int(tile->geo.w),int(tile->geo.h)},LayoutFit::stretch,255);
            tile->rotating = name == "one-movie" && (tick % 8 == 3 || tick % 8 == 4);
            tile->rotate = tick % 8 == 3 ? 90 : 180;
            tile->antialias = false;
        }
        const auto controls_ns = elapsed(controls_begin,Clock::now());
        const bool inject = delay_kind == "measured" ? tick == warmup + 1 : delay_kind == "warmup" && tick == 1;
        const auto delay_begin = Clock::now();
        if (inject) std::this_thread::sleep_for(Ns(delay));
        const auto delay_ns = elapsed(delay_begin,Clock::now());
        const auto clear_begin = Clock::now();
        if (name != "no-clear-feedback") screen.clear();
        const auto clear_ns = name == "no-clear-feedback" ? 0 : elapsed(clear_begin,Clock::now());
        const auto draw_begin = Clock::now();
        screen.blit_layers(false);
        const auto compose_end = Clock::now();
        FrameAccess::capture(screen,true);
        const auto complete = Clock::now();
        const auto cpu_ns = cpu() - cpu_begin;
        const auto output = FrameAccess::viewport(screen);
        require(output && output->generation == std::uint64_t(tick + 1),"observe completed CPU generation");
        const auto &p = phases.counters;
        const auto completion_ns = elapsed(begin,complete);
        const auto lateness_ns = std::max<std::int64_t>(0,elapsed(deadline,complete));
        const auto placement_ns = p[freej_gpu::CpuReplay::placement].ns;
        const auto blend_ns = p[freej_gpu::CpuReplay::blend].ns;
        const auto filters_ns = p[freej_gpu::CpuReplay::filters].ns;
        require(placement_ns > 0 && blend_ns > 0,"opt-in production timing hooks not observed");
        require(prepare_total >= filters_ns,"nested filters exceed source preparation span");
        captured.push_back({tick,kind,elapsed(epoch,scheduled_release),elapsed(epoch,begin),
            elapsed(epoch,deadline),elapsed(epoch,complete),std::int64_t(output->generation),
            p[freej_gpu::CpuReplay::filters].calls,p[freej_gpu::CpuReplay::placement].calls,
            p[freej_gpu::CpuReplay::blend].calls,inject,lateness_ns > 0,
            {prepare_total - filters_ns,filters_ns,controls_ns,placement_ns,blend_ns,
             elapsed(draw_begin,compose_end),clear_ns,elapsed(compose_end,complete),completion_ns,
             cpu_ns,paced ? elapsed(wait_begin,begin) : 0,inject ? delay_ns : 0,0,0,0,0,lateness_ns}});
    }
    // No JSON, hashing or I/O is performed during the scheduled frame loop.
    Json::Array frames;
    std::map<std::string,std::vector<std::int64_t>> distribution;
    int late = 0;
    for (const auto &sample : captured) {
        Json::Object metrics;
        for (std::size_t n = 0; n < metric_names.size(); ++n) {
            metrics[metric_names[n]] = sample.metrics[n];
            if (sample.tick > warmup) distribution[metric_names[n]].push_back(sample.metrics[n]);
        }
        if (sample.tick > warmup) late += sample.late;
        frames.emplace_back(Json::Object{{"tick",sample.tick},{"kind",sample.kind},{"clock_num",sample.tick},{"clock_den",25},
            {"release_ns",sample.release},{"begin_ns",sample.begin},{"deadline_ns",sample.deadline},
            {"complete_ns",sample.complete},{"output_generation",sample.generation},
            {"filter_calls",sample.filters},{"placement_calls",sample.placement},{"blend_calls",sample.blend},
            {"delay_injected",sample.injected},{"late",sample.late},{"metrics",metrics}});
    }
    Json::Object percentiles;
    for (auto &[key,values] : distribution) percentiles[key] = percentile(values);
    const auto final = FrameAccess::viewport(screen);
    const auto output_hash = freej_edit::digest_bytes(reinterpret_cast<const std::uint8_t *>(final->pixels.data()),final->pixels.size() * sizeof(std::uint32_t));
    screen.reset();
    return Json::Object{{"schema",1},{"scene",name},{"width",width},{"height",height},
        {"mode",paced ? "paced" : "unpaced"},{"samples",samples},{"warmup",warmup},
        {"period_ns",period},{"delay_ns",delay},{"delay_kind",delay_kind},
        {"cold_setup_ns",cold_setup_ns},{"cold_setup_cpu_ns",cold_setup_cpu_ns},
        {"inputs",inputs},{"frames",frames},{"percentiles",percentiles},{"late_frames",late},
        {"peak_rss_bytes",rss()},{"output_sha256",output_hash},
        {"percentile_method","nearest rank; measured samples only; small runs are smoke evidence"},
        {"clock","steady_clock for wall time; std::clock for process CPU; synthetic control tick/25, no JS evaluation"},
        {"stage_contract","preparation excludes nested filters; placement includes transform/crop; blend covers drawing; compose includes placement+blend; completion includes preparation through CPU materialization; do not sum overlapping fields"},
        {"unavailable",Json::Object{{"gpu_submit","synchronous CPU path has no submission queue"},
            {"presentation_wait","offscreen; cadence_wait is explicit pacing, not a display refresh measurement"},
            {"transfers","zero GPU upload/download; CPU materialization is a separately measured memory copy"},
            {"effects","zero configured effects; filters_ns measures the actual empty Layer filter path when invoked"}}}};
}
}
int main(int argc,char **argv) {
    try {
        require(argc == 11,"usage: gpu-replay-driver output.json scene width height samples warmup paced|unpaced period_us delay_us measured|warmup|none");
        const std::string scene = argv[2], mode = argv[7], delay_kind = argv[10];
        require(scene == "one-movie" || scene == "two-videos-logo-caption" || scene == "eight-translucent-tiles" || scene == "no-clear-feedback","unknown scene");
        require(mode == "paced" || mode == "unpaced","unknown pacing mode");
        require(delay_kind == "none" || delay_kind == "warmup" || delay_kind == "measured","unknown delay phase");
        int warmup = number(argv[6],0,10000);
        require(delay_kind != "warmup" || warmup > 0,"warmup delay requires a warmup frame");
        auto report = run(scene,number(argv[3],3,7680),number(argv[4],3,4320),number(argv[5],1,10000),
            warmup,mode == "paced",std::int64_t(number(argv[8],1,1000000))*1000,
            std::int64_t(number(argv[9],0,1000000))*1000,delay_kind);
        std::ofstream out(argv[1]); out << report.dump() << '\n'; out.close();
        require(bool(out),"write replay metrics"); SDL_Quit(); return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr,"gpu-replay: %s (%s)\n",error.what(),SDL_GetError()); SDL_Quit(); return 1;
    }
}
