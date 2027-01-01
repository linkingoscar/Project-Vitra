#pragma once

#include "e15/contracts.h"
#include "dock/theme.h"
#include "capture/capture_area.h"
#include "capture/last_frame.h"
#include <optional>

namespace vitra::e15::g {

// The host supplies its live decision on every operation. No source, grant,
// device, texture or window is stored by the redraw adapter.
struct Backdrop {
    Context source{};
    bool allowed{}, excluded{}, seeded{}, coversView{};
};

struct Appearance {
    theme::Colors colors{};
    Material material{Material::Solid};
    VgCmd params{};
};

// Resolve on the UI thread. Only the host may select a non-solid path,
// after checking protection and coverage of the full padded view.
Appearance resolve(Context current, Style style, VgCmd shared, Backdrop live);

// Keep the Dock's existing strip. Other subscribers can use just the aligned
// filter footprint; I may share a covering cache on the same source.
CaptureArea region(const Geometry& geometry, SIZE extent, bool dockStrip);

struct LayerState {
    Context context{};
    Geometry geometry{};
    Appearance look{};
    std::uint64_t dataVersion{}; // e.g. advance on TimeView::takeChange()
};

struct Plan {
    std::uint64_t frame{};
    Reason reasons{};
    RECT dirty{}; // includes both shadow extents in host coordinates
    bool clearOld{}; // hide the old visual immediately, even if the next submission fails
    bool draw() const { return reasons != Reason::Idle; }
};

enum class Outcome { Skipped, Busy, Failed, Submitted };

// One per layer/instance on its owning thread. Serial attempts. Frame identity
// guards against late completion; cancel before changing owner or hiding.
// Never use a sample as a command receipt or a physical display timestamp.
class LayerTrace {
public:
    explicit LayerTrace(Layer kind) : layer(kind) {}
    Plan begin(const LayerState& target, CopyResult copy = {}, Reason extra = Reason::Idle,
               bool command = false);
    std::optional<FrameSample> finish(std::uint64_t frame, Context current, std::uint64_t timeUs, Outcome outcome);
    RECT cancel();
private:
    Layer layer;
    std::uint64_t serial{};
    std::optional<LayerState> shown;
    LayerState pending{};
    Plan active{};
    Reason retry{};
    std::uint64_t bytes{};
};

} // namespace vitra::e15::g
