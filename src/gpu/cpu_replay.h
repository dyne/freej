#pragma once
#include <array>
#include <chrono>
#include <cstdint>

namespace freej_gpu {
// Private, opt-in observation. The binding is borrowed on the calling thread;
// ordinary playback neither reads clocks nor emits metrics when it is absent.
struct CpuReplay {
    enum Phase { filters, placement, blend, count };
    struct Counter { std::int64_t ns = 0, calls = 0; };
    std::array<Counter, count> counters{};
    inline static thread_local CpuReplay *active = nullptr;
    struct Binding {
        CpuReplay *previous = active;
        explicit Binding(CpuReplay &value) { active = &value; }
        ~Binding() { active = previous; }
        Binding(const Binding &) = delete;
        Binding &operator=(const Binding &) = delete;
    };
    class Measure {
        CpuReplay *owner_ = active;
        Phase phase_;
        std::chrono::steady_clock::time_point start_{};
    public:
        explicit Measure(Phase phase) : phase_(phase) {
            if (owner_) start_ = std::chrono::steady_clock::now();
        }
        void finish() {
            if (!owner_) return;
            auto &counter = owner_->counters[phase_];
            counter.ns += std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - start_).count();
            ++counter.calls;
            owner_ = nullptr;
        }
        ~Measure() { finish(); }
        Measure(const Measure &) = delete;
        Measure &operator=(const Measure &) = delete;
    };
};
}
