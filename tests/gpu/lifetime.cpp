#include "gpu/device_owner.h"
#include "gpu/device_probe.h"
#include "script_thread.h"
#include <context.h>
#include <sdl_screen.h>
#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <memory>
#include <semaphore>
#include <stdexcept>
#include <string>
#include <thread>
using namespace freej_gpu;
using namespace std::chrono_literals;
namespace {
int controls=0;
struct VideoReference {
    bool active=SDL_InitSubSystem(SDL_INIT_VIDEO);
    void close() { if (active) { SDL_QuitSubSystem(SDL_INIT_VIDEO); active=false; } }
    ~VideoReference() { close(); }
};
struct ObservedScreen : SdlScreen {
    std::promise<bool> first_worker_frame;
    std::atomic<bool> reported=false;
    void show() override {
        SdlScreen::show();
        if (!DeviceOwner::is_native_thread() && !reported.exchange(true))
            first_worker_frame.set_value(true);
    }
};
void check(bool value,const char *label) {
    if (!value) throw std::runtime_error(label);
    ++controls;
}
template<class T> T pump(std::future<T>& result) {
    const auto deadline=std::chrono::steady_clock::now()+10s;
    while (result.wait_for(0s)!=std::future_status::ready) {
        SDL_PumpEvents();
        if (std::chrono::steady_clock::now()>deadline) {
            std::cerr << "native dispatch did not settle before deadline\n";
            std::quick_exit(2);
        }
        std::this_thread::yield();
    }
    return result.get();
}
}
int main() {
    try {
        check(DeviceOwner::is_native_thread(),"bootstrap thread identity");
        VideoReference video;
        if (!video.active) { std::cerr << "GPU_LIFETIME_UNAVAILABLE video-init: " << SDL_GetError() << '\n'; return 77; }
        check(video.active,"base video reference");
        {
            auto first=std::make_unique<Context>();
            auto second=std::make_unique<Context>();
            DeviceOwner a,b;
            check(a.state()==DeviceState::uninitialized,"initial state");
            const auto one=a.start(Mode::vulkan), two=b.start(Mode::vulkan);
            if (one.state==ProbeState::no_device || one.state==ProbeState::missing_loader ||
                two.state==ProbeState::no_device || two.state==ProbeState::missing_loader) {
                std::cerr << "GPU_LIFETIME_UNAVAILABLE " << one.stage << ':' << one.error << ' ' << two.stage << ':' << two.error << '\n';
                return 77;
            }
            check(a.state()==DeviceState::ready && b.state()==DeviceState::ready,"two devices ready");
            check(one.generation && two.generation>one.generation,"unique device generations");
            auto screen=std::make_unique<ObservedScreen>();
            auto worker_frame=screen->first_worker_frame.get_future();
            check(screen->init(7,5,32) && first->add_screen(screen.get()),"threaded context CPU window");
            screen.release();
            first->start_threaded();
            check(pump(worker_frame),"actual threaded Context completes native window presentation");
            second->cafudda(0.0);
            auto queued=std::async(std::launch::async,[&] {
                bool native=false;
                return a.operate(a.generation(),[&](SDL_GPUDevice *device) {
                    native=DeviceOwner::is_native_thread() && std::string(SDL_GetGPUDeviceDriver(device))=="vulkan";
                }) && native;
            });
            check(pump(queued),"worker operation dispatched to native thread");
            auto nested=std::async(std::launch::async,[&] {
                bool native=false;
                script_thread::on_owner([&] { script_thread::on_host([&] {
                    native=b.operate(b.generation(),[](auto*) {
                        if (!DeviceOwner::is_native_thread()) throw std::runtime_error("JS host bypassed native owner");
                    });
                }); });
                return native;
            });
            check(pump(nested),"JS owner to host to native dispatch cycle settles");
            DeviceOwner::cancel_dispatch_for_test(true);
            auto cancelled=std::async(std::launch::async,[&] { return a.operate(a.generation(),[](auto*) { throw std::runtime_error("cancelled callback ran"); }); });
            const bool cancellation=pump(cancelled);
            DeviceOwner::cancel_dispatch_for_test(false);
            check(!cancellation && a.state()==DeviceState::ready,"cancelled dispatch leaves owner intact");
            a.fail_window_claim_for_test();
            auto claim=std::async(std::launch::async,[&] { return a.claim_window(one.generation,7,5); });
            check(!pump(claim) && a.state()==DeviceState::failed && std::string(a.failure_stage())=="window-claim","failed window claim reaches claim and retires device");
            bool stale_called=false;
            check(!a.operate(one.generation,[&](auto*) { stale_called=true; }) && !stale_called,"failed generation cannot touch driver");
            check(a.start(Mode::vulkan).generation>two.generation && a.state()==DeviceState::ready,"explicit retry creates new generation");
            check(!a.claim_window(one.generation,7,5) && a.state()==DeviceState::ready,"stale window claim cannot use replacement");
            auto late_stop=std::async(std::launch::async,[&] { return a.request_stop(one.generation); });
            check(!late_stop.get() && a.state()==DeviceState::ready,"delayed old stop cannot retire replacement");
            auto late_retire=std::async(std::launch::async,[&] { return a.retire(); });
            check(!late_retire.get() && a.state()==DeviceState::ready,"worker retirement cannot close replacement");
            const auto stale_probe=probe_owned_for_test(a,one,{});
            check(stale_probe.observation.stage=="owner-dispatch" && !stale_probe.observation.draw_verified && a.state()==DeviceState::ready,"stale probe observation cannot use replacement");
            check(!a.operate(one.generation,[&](auto*) { stale_called=true; }) && !stale_called,"stale token rejected after retry");
            check(a.retire() && a.state()==DeviceState::uninitialized,"explicit retirement");
            first.reset();
            check(SDL_WasInit(SDL_INIT_VIDEO) && b.operate(b.generation(),[](auto *device) { (void)SDL_GetGPUDeviceDriver(device); }),"retiring one owner/context preserves another");
            // Both worker probes queue whole isolated lifetimes. Native pumping
            // drains them without entering the JS owner or holding engine locks.
            auto probe_a=std::async(std::launch::async,[] { return probe(Mode::vulkan); });
            auto probe_b=std::async(std::launch::async,[] { return probe(Mode::vulkan); });
            const auto result_a=pump(probe_a),result_b=pump(probe_b);
            check(result_a.observation.draw_verified && result_b.observation.draw_verified &&
                result_a.observation.generation!=result_b.observation.generation,"concurrent isolated probes");
            check(b.operate(b.generation(),[](auto*) {}),"live owner survives isolated probes");
            second->cafudda(0.0);
            second.reset();
            check(b.retire(),"second owner retirement");
        }
        {
            DeviceOwner owner;
            auto initial=owner.start(Mode::vulkan);
            check(owner.state()==DeviceState::ready,"submission device ready");
            const auto generation=owner.generation();
            std::binary_semaphore submitted{0},stopped{0};
            std::atomic<bool> stop_observed=false;
            std::jthread stopper([&] {
                if (submitted.try_acquire_for(5s)) {
                    stop_observed=owner.request_stop(generation) && owner.state()==DeviceState::retiring;
                }
                stopped.release();
            });
            const auto result=probe_owned_for_test(owner,std::move(initial),[&] {
                submitted.release();
                if (!stopped.try_acquire_for(5s)) throw std::runtime_error("stop barrier timeout");
            });
            stopper.join();
            check(stop_observed && result.observation.stage=="cancelled" && !result.observation.draw_verified,"stop after actual GPU submission discards result");
            check(owner.state()==DeviceState::failed && !owner.operate(generation,[](auto*) {}),"submission resources retired before reuse");
            check(owner.start(Mode::vulkan).generation>generation,"retry boundary after cancellation");
            check(owner.retire(),"cancelled owner teardown");
        }
        for (int n=0;n<3;++n) {
            const auto result=probe(Mode::vulkan);
            check(result.observation.draw_verified,"repeated construction and destruction");
        }
        video.close();
        check(!SDL_WasInit(SDL_INIT_VIDEO),"owned references balanced before SDL shutdown");
        auto no_events=std::async(std::launch::async,[] { return DeviceOwner::dispatch([] { throw std::runtime_error("worker inline SDL callback ran"); }); });
        check(!no_events.get(),"worker dispatch rejected after event shutdown");
        std::cout << controls << " lifetime controls passed; no outstanding workers or device owners\n";
    } catch (const std::exception &failure) {
        std::cerr << failure.what() << '\n'; return 1;
    }
}
