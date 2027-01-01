#pragma once
#include "../contracts.h"
#include "displays.h"
#include "lume_snap_geometry.h"
#include "zen_widget.h"
#include <functional>

namespace vitra::e15::r {

// Only confirmed work areas, in physical pixels. No monitor handles, fallback
// routes, suggested historical identities or capture state enter the draft.
struct Area {
    uint64_t key;
    RECT work;
    UINT dpi;
    std::wstring label;
    RECT pixels(const Placement& item) const;
    bool contains(const Placement& item) const;
};

struct Receipt {
    Command command;
    Result result;
    uint64_t revision;
};

// Synchronous UI-thread boundary. I must revalidate identity, destination
// readiness, permissions and revision under its lock. Spans are borrowed.
// A successful receipt advances the revision exactly once.
using Items = std::span<const Placement>;
using Commit = std::function<Receipt(Command, Items before, Items after)>;

class Editor {
public:
    explicit Editor(Commit writer) : commit(std::move(writer)) {}
    Result load(Context context, const dock::DisplayTopology& scan, Items items,
                uint32_t version = contractVersion);
    void invalidate(); // Before F4, suspension, route/work area loss or editor teardown
    bool active() const { return ready && !writing; }
    Context context() const { return base; }
    Items draft() const { return pending; }
    Items saved() const { return baseline; }
    const std::vector<Area>& areas() const { return screens; }
    const Area* area(uint64_t screen) const;
    const Placement* find(uint64_t id) const;
    bool dirty() const { return pending != baseline; }
    bool canUndo() const { return active() && !drag && !dirty() && previous.has_value(); }

    // The host allocates IDs. Passing a source duplicates its appearance.
    bool add(uint64_t id, Surface kind, uint64_t screen, uint64_t source = 0);
    bool remove(uint64_t id);
    bool lock(uint64_t id);
    bool show(uint64_t id);
    bool material(uint64_t id, Style style);
    bool reset(uint64_t id);
    bool transfer(uint64_t id, uint64_t screen);
    bool nudge(uint64_t id, int dxDip, int dyDip, bool snap = true);
    bool scale(uint64_t id, int percent);

    // Host widget windows may also forward physical pointer samples directly.
    bool begin(uint64_t id, POINT cursor, std::optional<zen::Corner> corner);
    bool update(POINT cursor, bool snap = true);
    bool dragging() const { return drag.has_value(); }
    void end(bool keep);
    void cancel();
    Result apply();
    Result undo();

private:
    using Layout = std::vector<Placement>;
    struct Drag {
        Placement start;
        POINT cursor;
        std::optional<zen::Corner> corner;
        std::optional<zen::CornerDrag> resize;
        lume::widget::SnapState snap;
    };
    Commit commit;
    Context base{};
    uint64_t sequence{};
    bool ready{}, writing{};
    std::vector<Area> screens;
    Layout baseline, pending;
    std::optional<Layout> previous;
    std::optional<Drag> drag;
    Placement* editable(uint64_t id);
    bool position(Placement& p, const Area& target, double x, double y,
                  lume::widget::SnapState* snap) const;
    bool resize(Placement& p, const Placement& start, int percent, zen::Corner corner) const;
    Result submit(Action action);
};

} // namespace vitra::e15::r
