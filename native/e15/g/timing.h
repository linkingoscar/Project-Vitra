#pragma once
#include "render/gpu.h"
#include <array>
#include <chrono>
#include <cstdint>
#include <optional>

namespace vitra::e15::g {

// Attach the result to the same frame/layer/epoch as the FrameSample.
// Nested costs (e.g. mips within backdrop preparation) must not be added.
enum class Stage : unsigned { Source, Copy, Backdrop, Prepare, Mips, Draw, Upload, Present, Wait, Count };
inline constexpr unsigned stages = unsigned(Stage::Count);
struct Durations {
    std::array<std::optional<double>, stages> us{};
    auto operator[](Stage stage) const { return us[unsigned(stage)]; }
};

inline std::uint64_t nowUs()
{
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

struct CpuTimes {
    Durations measured;
    void record(Stage stage, std::uint64_t start, std::uint64_t end)
    {
        if (stage >= Stage::Count) return;
        auto& value = measured.us[unsigned(stage)];
        if (end < start) value.reset();
        else value = double(end - start);
    }
};

struct GpuTimes {
    std::uint64_t frame{};
    std::optional<Durations> measured; // invalid/disjoint is missing, never a zero duration
};

std::optional<double> elapsedGpuUs(std::uint64_t first, std::uint64_t last,
                                   const D3D11_QUERY_DATA_TIMESTAMP_DISJOINT& clock);

// Optional per-device, per-layer render-thread observer. Call poll on later
// frames. If start fails, skip instrumentation for that frame and keep drawing.
// Balance start/end even on busy or failure. Destroy on session/device loss.
class GpuTimer final {
public:
    GpuTimer() = default;
    GpuTimer(const GpuTimer&) = delete;
    GpuTimer& operator=(const GpuTimer&) = delete;
    bool initialize(const atrium::Gpu& gpu);
    bool start(std::uint64_t frame);
    void mark(Stage stage, bool ending);
    void end();
    std::optional<GpuTimes> poll(); // empty while pending or no outstanding frame
private:
    struct Slot {
        winrt::com_ptr<ID3D11Query> clock;
        std::array<winrt::com_ptr<ID3D11Query>, stages*2> points;
        std::array<bool, stages*2> written{};
        std::uint64_t frame{};
        bool invalid{};
    };
    std::array<Slot, 4> slots;
    winrt::com_ptr<ID3D11DeviceContext> context;
    unsigned head{}, count{};
    Slot* writing{};
};

} // namespace vitra::e15::g
