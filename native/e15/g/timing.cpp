#include "timing.h"

namespace vitra::e15::g {
std::optional<double> elapsedGpuUs(std::uint64_t first, std::uint64_t last,
                                   const D3D11_QUERY_DATA_TIMESTAMP_DISJOINT& clock)
{
    if (clock.Disjoint || !clock.Frequency || last < first) return {};
    return double(last - first)*1e6/double(clock.Frequency);
}

bool GpuTimer::initialize(const atrium::Gpu& gpu)
{
    if (context || !gpu.device || !gpu.context) return false;
    const D3D11_QUERY_DESC clock{D3D11_QUERY_TIMESTAMP_DISJOINT}, point{D3D11_QUERY_TIMESTAMP};
    for (auto& slot : slots) {
        if (FAILED(gpu.device->CreateQuery(&clock, slot.clock.put()))) {
            slots = {};
            return false;
        }
        for (auto& query : slot.points) {
            if (FAILED(gpu.device->CreateQuery(&point, query.put()))) {
                slots = {};
                return false;
            }
        }
    }
    context = gpu.context;
    return true;
}

bool GpuTimer::start(std::uint64_t frame)
{
    if (!context || writing || count == slots.size() || !frame) return false;
    writing = &slots[(head + count) % slots.size()];
    writing->frame = frame;
    writing->invalid = false;
    writing->written = {};
    context->Begin(writing->clock.get());
    return true;
}

void GpuTimer::mark(Stage stage, bool ending)
{
    if (!writing || stage >= Stage::Count) return;
    const unsigned i = unsigned(stage)*2 + unsigned(ending);
    if (writing->written[i] || (ending && !writing->written[i - 1])) {
        writing->invalid = true;
        return;
    }
    writing->written[i] = true;
    context->End(writing->points[i].get());
}

void GpuTimer::end()
{
    if (!writing) return;
    context->End(writing->clock.get());
    writing = nullptr;
    ++count;
}

std::optional<GpuTimes> GpuTimer::poll()
{
    if (!count) return {};
    auto& slot = slots[head];
    const auto read = [&](ID3D11Query* query, auto& data) {
        return context->GetData(query, &data, sizeof(data), D3D11_ASYNC_GETDATA_DONOTFLUSH);
    };
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
    const auto status = read(slot.clock.get(), clock);
    if (status == S_FALSE) return {};
    bool valid = status == S_OK && !slot.invalid && !clock.Disjoint && clock.Frequency;
    Durations measured;
    bool any{};
    for (unsigned i = 0; valid && i < stages; ++i) {
        if (!slot.written[2*i]) continue;
        if (!slot.written[2*i + 1]) { valid = false; break; }
        UINT64 first{}, last{};
        const auto a = read(slot.points[2*i].get(), first);
        const auto b = read(slot.points[2*i + 1].get(), last);
        if (a == S_FALSE || b == S_FALSE) return {};
        measured.us[i] = elapsedGpuUs(first, last, clock);
        valid = a == S_OK && b == S_OK && measured.us[i].has_value();
        any = true;
    }
    GpuTimes result{slot.frame};
    if (valid && any) result.measured = measured;
    head = (head + 1) % unsigned(slots.size());
    --count;
    return result;
}
} // namespace vitra::e15::g
