#include "host.h"

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iterator>

namespace {
std::atomic_flag inUse{};

static_assert(sizeof(VgDockStyle) == 36 && offsetof(VgDockStyle, theme) == 24 &&
              offsetof(VgDockStyle, edge) == 28 && offsetof(VgDockStyle, window_behavior) == 32);
bool validStyle(const VgDockStyle& s)
{
    return s.alignment <= 2 && s.icon_dip >= 32 && s.icon_dip <= 64 &&
           s.spacing >= 8 && s.spacing <= 28 && s.margin >= 4 && s.margin <= 48 &&
           s.intensity <= 100 && s.visibility <= VG_DOCK_AVOID && s.theme <= 2 &&
           s.edge <= 3 && s.window_behavior <= 2;
}

bool valid(const VgCmd& cmd)
{
    constexpr auto flags = VG_ALLOW | VG_PAUSE | VG_DEMO | VG_HIDE | VG_REDUCED | VG_RESUME;
    if (cmd.op < VG_SYNC || cmd.op > VG_INHIBIT || !cmd.seq || cmd.reserved ||
        cmd.preset > VG_FROST || (cmd.tint_rgb & 0xff000000u) ||
        (cmd.op != VG_SYNC ? cmd.flags != 0 : (cmd.flags & ~flags) != 0)) return false;
    const auto range = [](float v, float high = 1.f) {
        return std::isfinite(v) && v >= 0 && v <= high;
    };
    return range(cmd.transparency) && range(cmd.blur) && range(cmd.refraction, 24) &&
           range(cmd.highlight) && range(cmd.dispersion) && range(cmd.radius, 64) &&
           range(cmd.edge, 24) && (cmd.edge >= 1 || cmd.op == VG_INHIBIT || cmd.op == VG_RETRY) &&
           range(cmd.shadow);
}

template<class F> int32_t boundary(F operation) noexcept
{
    try { return operation(); }
    catch (...) { return VG_FAILED; }
}
} // namespace

void VgHost::start()
{
    ui = std::thread([this] {
        int code = 1;
        try { code = vitra::runDesktop(*this); } catch (...) {}
        finish(code);
    });
}

void VgHost::attach(HWND input)
{
    std::lock_guard guard(mutex);
    window = input;
}

void VgHost::wake()
{
    HWND target;
    {
        std::lock_guard guard(mutex);
        target = window;
    }
    if (target) PostMessageW(target, dispatch, 0, 0);
}

void VgHost::publish(uint64_t epoch, uint32_t state, uint32_t blockers, uint32_t reason, HRESULT hr)
{
    std::lock_guard guard(mutex);
    if (epoch != snapshot.epoch) {
        preview.reset();
        action.reset();
        editing.reset();
        delivered.reset();
        editResult.reset();
        finalEdit = 0;
    }
    snapshot = {sizeof(VgEvent), VG_STATE, 0, epoch, hr, state, blockers, reason};
    dirty = true;
    changed.notify_one();
}

void VgHost::intent(uint32_t reason)
{
    std::lock_guard guard(mutex);
    if (stopping) return;
    action = snapshot;
    action->kind = VG_INTENT;
    action->reason = reason;
    changed.notify_one();
}

int VgHost::defaults(const VgCmd& clear, const VgCmd& frost)
{
    std::lock_guard guard(mutex);
    presets = {clear, frost};
    return VG_OK;
}

std::optional<VgCmd> VgHost::defaults(uint32_t preset)
{
    std::lock_guard guard(mutex);
    if (preset > VG_FROST || !presets[preset].size || stopping || control || action || finalEdit) return {};
    return presets[preset];
}

int VgHost::saveStyle(const VgDockStyle& style)
{
    if (!dock || !validStyle(style)) return VG_INVALID;
    {
        std::lock_guard guard(mutex);
        if (stopping) return VG_CLOSING;
        dock->savedStyle = style;
        dock->visibility.select(style.visibility);
    }
    wake();
    return VG_OK;
}

std::optional<VgDockStyle> VgHost::takeStyle()
{
    std::lock_guard guard(mutex);
    if (!dock) return {};
    return std::exchange(dock->savedStyle, std::nullopt);
}

bool VgHost::editMaterial(uint32_t reason, const VgCmd& values, const VgDockStyle* style)
{
    std::lock_guard guard(mutex);
    if (style && (!dock || !validStyle(*style))) return false;
    const bool solid = style && snapshot.state == VG_SOLID && !(snapshot.blockers & ~VG_MANUAL);
    if (stopping || (!solid && (snapshot.state != VG_LIVE || snapshot.blockers)) || finalEdit ||
        reason < VG_EDIT_PREVIEW || reason > (style ? VG_EDIT_VISIBILITY : VG_EDIT_UNDO) ||
        !valid(values)) return false;
    // There is one replaceable preview. A terminal action supersedes it
    // and bars further updates until the matching result is consumed.
    editing = Edit{++nextEdit, reason, values, style ? *style : VgDockStyle{}};
    if (reason != VG_EDIT_PREVIEW) finalEdit = nextEdit;
    changed.notify_one();
    return true;
}

int VgHost::readMaterial(uint64_t ticket, VgCmd& values, VgDockStyle* style)
{
    std::lock_guard guard(mutex);
    if (!delivered || ticket != delivered->ticket) return VG_EXPIRED;
    if (style) *style = delivered->style;
    values = delivered->values;
    delivered.reset();
    return VG_OK;
}

int VgHost::finishMaterial(uint64_t ticket, bool success)
{
    {
        std::lock_guard guard(mutex);
        if (!ticket || ticket != finalEdit || editResult) return VG_EXPIRED;
        editResult = success;
    }
    wake();
    return VG_OK;
}

std::optional<bool> VgHost::takeMaterialResult()
{
    std::lock_guard guard(mutex);
    if (editResult) finalEdit = 0;
    return std::exchange(editResult, std::nullopt);
}

// Called with the mutex held. Unlike status notifications, terminal replies
// have reserved capacity and cannot be overwritten by previews or a later state.
void VgHost::receipt(uint64_t seq, uint32_t kind, uint32_t reason, HRESULT hr)
{
    auto& event = replies[(head + count++) % replies.size()];
    event = snapshot;
    event.seq = seq;
    event.kind = kind;
    event.reason = reason;
    event.hr = hr;
    changed.notify_all();
}

void VgHost::rejectPending()
{
    if (control) receipt(control->seq, VG_REJECTED, VG_REVOKED, E_ABORT);
    control.reset();
    preview.reset();
    dispatched = false;
}

int VgHost::submit(const VgCmd& cmd, const VgDockStyle* style)
{
    if (!valid(cmd)) return VG_INVALID;
    if (style && (!dock || !validStyle(*style) || (cmd.op != VG_APPLY && cmd.op != VG_PREVIEW)))
        return VG_INVALID;
    std::shared_ptr<winrt::handle> cancel;
    bool notify = true;
    {
        std::lock_guard guard(mutex);
        if (stopping) return VG_CLOSING;
        if (cmd.seq <= lastSeq || (cmd.op != VG_INHIBIT &&
            (!snapshot.epoch || cmd.epoch != snapshot.epoch))) return VG_EXPIRED;
        if (cmd.op == VG_INHIBIT) {
            if ((control && control->op == VG_INHIBIT) || count >= replies.size() - 1) return VG_BUSY;
            rejectPending();
            action.reset();
            cancel = cancellation.lock();
            control = cmd;
        } else if (cmd.op == VG_PREVIEW) {
            if (control && control->op == VG_INHIBIT) return VG_BUSY;
            notify = !preview && !control;
            preview = cmd;
        } else {
            if (control || count >= replies.size() - 2) return VG_BUSY;
            preview.reset();
            control = cmd;
        }
        // Bind both copies under the queue lock. Replacing a preview cannot
        // pair an older material with a newer layout, or vice versa.
        auto& target = cmd.op == VG_PREVIEW ? previewStyle : controlStyle;
        if (style) target = *style;
        else target.reset();
        lastSeq = cmd.seq;
    }
    if (cancel) SetEvent(cancel->get());
    if (notify) wake();
    return VG_OK;
}

std::optional<VgCmd> VgHost::next(std::optional<VgDockStyle>* style)
{
    std::lock_guard guard(mutex);
    if (stopping || dispatched) return {};
    if (control) {
        if (style) *style = controlStyle;
        dispatched = true;
        return control;
    }
    if (style) *style = preview ? previewStyle : std::nullopt;
    return std::exchange(preview, std::nullopt);
}

std::shared_ptr<winrt::handle> VgHost::arm(uint64_t seq)
{
    auto signal = std::make_shared<winrt::handle>(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    winrt::check_bool(signal->get());
    std::lock_guard guard(mutex);
    if (stopping || !control || control->seq != seq) return {};
    cancellation = signal;
    return signal;
}

void VgHost::complete(uint64_t seq, uint32_t kind, uint32_t reason, HRESULT hr)
{
    bool pending;
    {
        std::lock_guard guard(mutex);
        if (!control || control->seq != seq) return; // Already preempted.
        receipt(seq, kind, reason, hr);
        control.reset();
        dispatched = false;
        pending = preview.has_value();
    }
    if (pending) wake();
}

void VgHost::visibilityChanged()
{
    std::lock_guard guard(mutex);
    if (stopping || !dock || dock->activityPending) return;
    dock->activityPending = true;
    changed.notify_one();
}

bool VgHost::activity(uint32_t flags)
{
    auto& state = dock->visibility;
    const auto before = state.sample.load();
    const bool retract = state.activity(flags);
    if (before != state.sample.load()) visibilityChanged();
    return retract;
}

int VgHost::poll(uint32_t timeout, VgEvent& out)
{
    std::unique_lock lock(mutex);
    if (!changed.wait_for(lock, std::chrono::milliseconds(timeout),
        [&] { return count || dirty || action || editing || stopping ||
                     (dock && (dock->changed || dock->pending || dock->activityPending)); }))
        return VG_TIMEOUT;
    if (count) {
        out = replies[head];
        head = (head + 1) % replies.size();
        --count;
    } else if (dirty) {
        out = snapshot;
        dirty = false;
    } else if (action) {
        out = *action;
        action.reset();
    } else if (!stopping && editing) {
        delivered = std::exchange(editing, std::nullopt);
        out = snapshot;
        out.kind = VG_MATERIAL;
        out.seq = delivered->ticket;
        out.reason = delivered->reason;
    } else if (!stopping && dock && dock->pending) {
        out = snapshot;
        out.kind = VG_DOCK_EDIT;
        out.reason = dock->edits.front();
        --dock->pending;
        std::move(dock->edits.begin() + 1, dock->edits.begin() + 1 + dock->pending, dock->edits.begin());
    } else if (!stopping && dock && dock->changed) {
        dock->changed = false;
        out = snapshot;
        out.kind = VG_DOCK_CHANGED;
        out.reason = 0;
    } else if (!stopping && dock && dock->activityPending) {
        dock->activityPending = false;
        out = snapshot;
        out.kind = VG_DOCK_ACTIVITY;
        out.reason = 0;
    } else return VG_CLOSING;
    return VG_OK;
}

bool VgHost::closing()
{
    std::lock_guard guard(mutex);
    return stopping;
}

void VgHost::finish(int code)
{
    std::lock_guard guard(mutex);
    window = nullptr;
    rejectPending();
    action.reset();
    dirty = false;
    stopping = true;
    receipt(0, VG_CLOSED, VG_SHUTDOWN, code ? E_FAIL : S_OK);
}

int VgHost::stop(uint32_t timeout)
{
    const auto start = GetTickCount64();
    std::unique_lock lock(mutex);
    if (!stopping) {
        stopping = true;
        rejectPending();
        action.reset();
        auto cancel = cancellation.lock();
        lock.unlock();
        if (cancel) SetEvent(cancel->get());
        changed.notify_all();
        wake();
    } else lock.unlock();
    if (!ui.joinable()) return VG_OK;
    // The final event can be delivered before thread-local destructors finish.
    // A timeout always leaves the thread and its owning host intact.
    const auto elapsed = GetTickCount64() - start;
    const DWORD remaining = elapsed >= timeout ? 0 : timeout - DWORD(elapsed);
    const auto wait = WaitForSingleObject(ui.native_handle(), remaining);
    if (wait == WAIT_TIMEOUT) return VG_TIMEOUT;
    if (wait != WAIT_OBJECT_0) return VG_FAILED;
    ui.join();
    return VG_OK;
}

void VgHost::inventory(const VgDockInventory& next)
{
    std::lock_guard guard(mutex);
    if (!dock || stopping) return;
    dock->inventory = next;
    dock->changed = true;
    changed.notify_one();
}

bool VgHost::edit(uint32_t reason)
{
    std::lock_guard guard(mutex);
    if (!dock || stopping || dock->pending == dock->edits.size()) return false;
    dock->edits[dock->pending++] = reason;
    changed.notify_one();
    return true;
}

static bool customSlot(uint64_t app) { return app >= 16 && app <= 55; }

static bool validPin(const VgDockPin& pin)
{
    return customSlot(pin.app) && pin.label[0] && !pin.label[63] &&
           pin.source[0] && !pin.source[1023] && (pin.target[0] || pin.model[0]) &&
           !pin.target[1023] && !pin.args[2047] && !pin.workdir[1023] && !pin.model[131];
}

bool VgHost::propose(const VgDockPin& pin)
{
    std::lock_guard guard(mutex);
    if (!dock || stopping || !validPin(pin) || dock->pending == dock->edits.size()) return false;
    // Only the UI can propose a binding. A scene that contains a numeric ID
    // alone cannot supply a path or introduce a new launchable application.
    if (!dock->bindings.emplace(pin.app, pin).second) return false;
    dock->edits[dock->pending++] = 0x300 + uint32_t(pin.app);
    changed.notify_one();
    return true;
}

bool VgHost::repair(const VgDockPin& expected, const VgDockPin& candidate)
{
    std::lock_guard guard(mutex);
    if (!dock || stopping || dock->repair || dock->pending || expected.app != candidate.app ||
        !validPin(candidate) || !std::memcmp(&candidate, &expected, sizeof(expected))) return false;
    const auto it = dock->bindings.find(expected.app);
    if (it == dock->bindings.end() || std::memcmp(&it->second, &expected, sizeof(expected))) return false;
    // A tentative path never replaces the active launch record.
    dock->repair = std::make_unique<Dock::Repair>();
    dock->repair->expected = expected;
    dock->repair->proposed = candidate;
    dock->edits[dock->pending++] = VG_DOCK_REPAIR + uint32_t(candidate.app);
    changed.notify_one();
    return true;
}

int VgHost::readRepair(uint64_t app, bool undo, VgDockPin& out)
{
    std::lock_guard guard(mutex);
    if (!dock || stopping) return VG_CLOSING;
    const auto current = dock->bindings.find(app);
    auto& pending = dock->repair;
    if (undo) {
        if (pending || !dock->archivedRepair || dock->archived.app != app ||
            current == dock->bindings.end()) return VG_INVALID;
        pending = std::make_unique<Dock::Repair>();
        pending->expected = current->second;
        pending->proposed = dock->archived;
        pending->undo = true;
    }
    if (!pending || pending->proposed.app != app || pending->delivered) return VG_INVALID;
    if (current == dock->bindings.end() ||
        std::memcmp(&current->second, &pending->expected, sizeof(VgDockPin))) {
        pending.reset();
        return VG_EXPIRED;
    }
    pending->delivered = true;
    out = pending->proposed;
    return VG_OK;
}

int VgHost::finishRepair(uint64_t app, bool commit)
{
    std::lock_guard guard(mutex);
    if (!dock || stopping) return VG_CLOSING;
    auto& pending = dock->repair;
    if (!pending || !pending->delivered || pending->proposed.app != app) return VG_INVALID;
    if (commit) {
        const auto it = dock->bindings.find(app);
        if (it == dock->bindings.end() || std::memcmp(&it->second, &pending->expected, sizeof(VgDockPin))) {
            pending.reset();
            return VG_EXPIRED;
        }
        SecureZeroMemory(&dock->archived, sizeof(VgDockPin));
        dock->archivedRepair = !pending->undo;
        if (dock->archivedRepair) dock->archived = pending->expected;
        it->second = pending->proposed;
        dock->bindingChanged = true;
        dock->scene.reset(); // Discard any scene built against the old binding.
    }
    pending.reset();
    return VG_OK;
}

bool VgHost::takeBindingChange()
{
    std::lock_guard guard(mutex);
    return dock && std::exchange(dock->bindingChanged, false);
}

int VgHost::readPin(uint64_t app, VgDockPin& out)
{
    std::lock_guard guard(mutex);
    if (!dock || stopping) return VG_CLOSING;
    const auto it = dock->bindings.find(app);
    if (it == dock->bindings.end()) return VG_INVALID;
    out = it->second;
    return VG_OK;
}

int VgHost::forgetPin(uint64_t app)
{
    std::lock_guard guard(mutex);
    if (!dock || stopping) return VG_CLOSING;
    if (auto it = dock->bindings.find(app); it != dock->bindings.end()) {
        SecureZeroMemory(&it->second, sizeof(VgDockPin));
        dock->bindings.erase(it);
    }
    return VG_OK;
}

int VgHost::archivePin(uint64_t app)
{
    std::lock_guard guard(mutex);
    if (!dock || stopping) return VG_CLOSING;
    const auto it = dock->bindings.find(app);
    if (app && it == dock->bindings.end()) return VG_INVALID;
    dock->archivedRepair = false;
    SecureZeroMemory(&dock->archived, sizeof(VgDockPin));
    if (app) {
        dock->archived = it->second;
        SecureZeroMemory(&it->second, sizeof(VgDockPin));
        dock->bindings.erase(it);
    }
    return VG_OK;
}

int VgHost::restorePin(uint64_t app, VgDockPin& out)
{
    std::lock_guard guard(mutex);
    if (!dock || stopping) return VG_CLOSING;
    if (!customSlot(app) || dock->archivedRepair || dock->archived.app != app) return VG_INVALID;
    // A new proposal can already own the freed slot. Never replace it, even
    // if its label matches. Keep the archive until the disk commit succeeds.
    if (!dock->bindings.emplace(app, dock->archived).second) return VG_BUSY;
    out = dock->archived;
    return VG_OK;
}

// A token is meaningful only for its own application in the exact inventory
// used to build this scene. The UI checks live process identity before switching.
static bool boundCycle(const VgDockInventory& inventory, const VgDockItem& tile)
{
    if (inventory.count > std::size(inventory.windows)) return false;
    uint32_t members{}, active{};
    uint64_t first{};
    bool found{};
    for (uint32_t i = 0; i < inventory.count; ++i) {
        const auto& window = inventory.windows[i];
        if (window.token == tile.cycle_token) {
            if (found || window.app != tile.app || window.active) return false;
            found = true;
        }
        if (window.app == tile.app) {
            if (members == 0) first = window.token;
            ++members;
            if (window.active) ++active;
        }
    }
    return found && members == tile.count && active <= 1 && bool(tile.flags & 2) == bool(active)
        && (active || first == tile.cycle_token);
}

static bool boundScene(const VgHost::Dock& dock, const VgDockScene& scene, bool initial)
{
    size_t count{};
    for (uint32_t i = 0; i < scene.count; ++i) {
        const auto& tile = scene.items[i];
        if (tile.cycle_token && !boundCycle(dock.inventory, tile)) return false;
        if (!customSlot(tile.app)) continue;
        const auto it = dock.bindings.find(tile.app);
        if (it == dock.bindings.end() || !std::equal(std::begin(tile.label), std::end(tile.label),
                                                     std::begin(it->second.label))) return false;
        ++count;
    }
    return !initial || count == dock.bindings.size();
}

int VgHost::readDock(VgDockInventory& out)
{
    std::lock_guard guard(mutex);
    if (!dock) return VG_INVALID;
    if (stopping) return VG_CLOSING;
    out = dock->inventory;
    return VG_OK;
}

int VgHost::setDock(const VgDockScene& scene)
{
    {
        std::lock_guard guard(mutex);
        if (!dock) return VG_INVALID;
        if (stopping) return VG_CLOSING;
        if (scene.reserved == VG_DOCK_ROLLBACK) dock->rollback = true;
        if (scene.revision != dock->inventory.revision) return VG_EXPIRED;
        if (!boundScene(*dock, scene, false)) return VG_INVALID;
        dock->scene = scene;
        if (dock->rollback) dock->scene->reserved = VG_DOCK_ROLLBACK;
    }
    wake();
    return VG_OK;
}

std::optional<VgDockScene> VgHost::takeScene()
{
    std::lock_guard guard(mutex);
    if (!dock || stopping) return {};
    if (dock->scene && dock->scene->reserved == VG_DOCK_ROLLBACK) dock->rollback = false;
    return std::exchange(dock->scene, std::nullopt);
}

static bool validDock(const VgDockScene& scene, bool initial)
{
    if (scene.size != sizeof(scene) || !scene.count || scene.count > 40 ||
        scene.reserved > VG_DOCK_ROLLBACK || (initial && (scene.revision || scene.reserved))) return false;
    bool pinned = false;
    for (uint32_t i = 0; i < scene.count; ++i) {
        const auto& item = scene.items[i];
        const bool fixed = item.flags & 1;
        if (!item.app || (item.app > 8 && item.app < 256 && !customSlot(item.app)) ||
            (customSlot(item.app) && !fixed) || (fixed && item.app >= 256) ||
            (item.flags & ~3u) || item.count > 128 || item.label[63] ||
            (item.cycle_token && item.count < 2) ||
            (initial && (!fixed || item.count))) return false;
        pinned |= fixed;
        for (uint32_t j = 0; j < i; ++j) if (scene.items[j].app == item.app) return false;
    }
    return pinned;
}

static int32_t createHost(uint32_t abi, VgHost** out, const VgDockScene* initial,
                          const VgDockPin* pins = nullptr, uint32_t count = 0)
{
    if (!out) return VG_INVALID;
    *out = nullptr;
    if (abi != VG_ABI_VERSION) return VG_VERSION;
    if (initial && initial->version != VG_DOCK_VERSION) return VG_VERSION;
    if (initial && !validDock(*initial, true)) return VG_INVALID;
    if (count > 40 || (count && (!pins || !initial))) return VG_INVALID;
    for (uint32_t i = 0; i < count; ++i) {
        if (!validPin(pins[i])) return VG_INVALID;
        for (uint32_t j = 0; j < i; ++j) if (pins[j].app == pins[i].app) return VG_INVALID;
    }
    if (inUse.test_and_set()) return VG_BUSY;
    return boundary([&] {
        try {
            auto host = std::make_unique<VgHost>();
            if (initial) {
                host->dock = std::make_unique<VgHost::Dock>();
                for (uint32_t i = 0; i < count; ++i)
                    host->dock->bindings.emplace(pins[i].app, pins[i]);
                if (!boundScene(*host->dock, *initial, true)) {
                    inUse.clear();
                    return VG_INVALID;
                }
                host->dock->scene = *initial;
            }
            host->start();
            *out = host.release();
            return VG_OK;
        } catch (...) {
            inUse.clear();
            throw;
        }
    });
}

extern "C" int32_t __cdecl vg_create(uint32_t abi, VgHost** out)
{
    return createHost(abi, out, nullptr);
}

extern "C" int32_t __cdecl vg_create_dock(uint32_t abi, const VgDockScene* initial, VgHost** out)
{
    if (!initial) return VG_INVALID;
    return createHost(abi, out, initial);
}

extern "C" int32_t __cdecl vg_create_dock_with_pins(uint32_t abi, const VgDockScene* initial,
                                                      const VgDockPin* pins, uint32_t count, VgHost** out)
{
    if (!initial) return VG_INVALID;
    return createHost(abi, out, initial, pins, count);
}

extern "C" int32_t __cdecl vg_dock_pin(VgHost* host, uint64_t app, VgDockPin* out)
{
    if (!host || !out || !customSlot(app)) return VG_INVALID;
    return boundary([&] { return host->readPin(app, *out); });
}

extern "C" int32_t __cdecl vg_dock_forget_pin(VgHost* host, uint64_t app)
{
    if (!host || !customSlot(app)) return VG_INVALID;
    return boundary([&] { return host->forgetPin(app); });
}

extern "C" int32_t __cdecl vg_dock_archive_pin(VgHost* host, uint64_t app)
{
    if (!host || (app && !customSlot(app))) return VG_INVALID;
    return boundary([&] { return host->archivePin(app); });
}

extern "C" int32_t __cdecl vg_dock_restore_pin(VgHost* host, uint64_t app, VgDockPin* out)
{
    if (!host || !out || !customSlot(app)) return VG_INVALID;
    return boundary([&] { return host->restorePin(app, *out); });
}

extern "C" int32_t __cdecl vg_dock_read_repair(VgHost* host, uint64_t app, uint32_t undo, VgDockPin* out)
{
    if (!host || !customSlot(app) || !out || undo > 1) return VG_INVALID;
    return boundary([&] { return host->readRepair(app, undo != 0, *out); });
}

extern "C" int32_t __cdecl vg_dock_finish_repair(VgHost* host, uint64_t app, uint32_t commit)
{
    if (!host || !customSlot(app) || commit > 1) return VG_INVALID;
    return boundary([&] { return host->finishRepair(app, commit != 0); });
}

extern "C" int32_t __cdecl vg_dock_read(VgHost* host, VgDockInventory* out)
{
    if (!host || !out || out->size != sizeof(*out)) return VG_INVALID;
    if (out->version != VG_DOCK_VERSION) return VG_VERSION;
    return boundary([&] { return host->readDock(*out); });
}

extern "C" int32_t __cdecl vg_dock_set(VgHost* host, const VgDockScene* scene)
{
    if (!host || !scene) return VG_INVALID;
    if (scene->version != VG_DOCK_VERSION) return VG_VERSION;
    if (!validDock(*scene, false)) return VG_INVALID;
    return boundary([&] { return host->setDock(*scene); });
}

extern "C" int32_t __cdecl vg_material_defaults(VgHost* host, const VgCmd* clear, const VgCmd* frost)
{
    if (!host || !clear || !frost || clear->size != sizeof(VgCmd) || frost->size != sizeof(VgCmd) ||
        clear->preset != VG_CLEAR || frost->preset != VG_FROST || !valid(*clear) || !valid(*frost))
        return VG_INVALID;
    return boundary([&] { return host->defaults(*clear, *frost); });
}

extern "C" int32_t __cdecl vg_material_read(VgHost* host, uint64_t ticket, VgCmd* out)
{
    if (!host || !out || out->size != sizeof(VgCmd)) return VG_INVALID;
    return boundary([&] { return host->readMaterial(ticket, *out); });
}

extern "C" int32_t __cdecl vg_material_finish(VgHost* host, uint64_t ticket, uint32_t success)
{
    if (!host || success > 1) return VG_INVALID;
    return boundary([&] { return host->finishMaterial(ticket, success != 0); });
}

extern "C" int32_t __cdecl vg_settings_read(VgHost* host, uint64_t ticket, VgCmd* out, VgDockStyle* style)
{
    if (!host || !out || !style || out->size != sizeof(VgCmd)) return VG_INVALID;
    return boundary([&] { return host->readMaterial(ticket, *out, style); });
}

extern "C" int32_t __cdecl vg_settings_submit(VgHost* host, const VgCmd* cmd, const VgDockStyle* style)
{
    if (!host || !cmd || !style || cmd->size != sizeof(VgCmd)) return VG_INVALID;
    return boundary([&] { return host->submit(*cmd, style); });
}

extern "C" int32_t __cdecl vg_dock_style(VgHost* host, const VgDockStyle* saved)
{
    if (!host || !saved) return VG_INVALID;
    return boundary([&] { return host->saveStyle(*saved); });
}

extern "C" int32_t __cdecl vg_submit(VgHost* host, const VgCmd* cmd)
{
    if (!host || !cmd || cmd->size != sizeof(VgCmd)) return VG_INVALID;
    return boundary([&] { return host->submit(*cmd); });
}

extern "C" int32_t __cdecl vg_poll(VgHost* host, uint32_t timeout, VgEvent* out)
{
    if (!host || !out || out->size != sizeof(VgEvent)) return VG_INVALID;
    return boundary([&] { return host->poll(timeout, *out); });
}

extern "C" int32_t __cdecl vg_stop(VgHost* host, uint32_t timeout)
{
    if (!host) return VG_INVALID;
    return boundary([&] { return host->stop(timeout); });
}

extern "C" int32_t __cdecl vg_destroy(VgHost** host)
{
    if (!host || !*host) return VG_INVALID;
    if (!(*host)->stopped()) return VG_BUSY;
    return boundary([&] {
        delete *host;
        *host = nullptr;
        inUse.clear();
        return VG_OK;
    });
}
