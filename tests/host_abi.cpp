// Real UI and render threads, linked only to the scripted consent and frame source.
#include "host.h"
#include <windows.h>

#include <array>
#include <cstdio>
#include <initializer_list>
#include <limits>
#include <memory>
#include <stdexcept>

namespace {

void require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

void cycleProtocol()
{
    // Exercise the public ABI against a deterministic inventory, without
    // creating any real windows or allowing a live scan to race the fixture.
    VgHost host;
    host.dock = std::make_unique<VgHost::Dock>();
    constexpr uint64_t token = 0x100000001ull;
    struct CycleData {
        VgDockInventory inventory{sizeof(VgDockInventory), VG_DOCK_VERSION, 3, 0, 5};
        VgDockScene scene{sizeof(VgDockScene), VG_DOCK_VERSION, 1, 0, 5};
    };
    const auto data = std::make_unique<CycleData>();
    auto& [inventory, scene] = *data;
    inventory.windows[0] = {1, 7, 1};
    inventory.windows[1] = {2, 8};
    inventory.windows[2] = {1, token};
    host.inventory(inventory);
    auto& tile = scene.items[0];
    tile.app = 1;
    tile.flags = 3;
    tile.count = 2;
    tile.cycle_token = token;
    require(vg_dock_set(&host, &scene) == VG_OK, "valid cycle target rejected");
    scene.version = 0x00020000u;
    require(vg_dock_set(&host, &scene) == VG_VERSION, "old Dock ABI accepted");
    scene.version = VG_DOCK_VERSION;
    for (auto invalid : {7ull, 8ull, 9ull}) {
        tile.cycle_token = invalid;
        require(vg_dock_set(&host, &scene) == VG_INVALID, "foreign, active or unknown token accepted");
    }
    tile.cycle_token = token;
    tile.count = 1;
    require(vg_dock_set(&host, &scene) == VG_INVALID, "single window offered a cycle target");
    const auto accepted = host.takeScene();
    require(accepted && accepted->items[0].cycle_token == token && accepted->items[0].count == 2,
            "invalid target replaced the approved scene");
    ++inventory.revision;
    inventory.windows[0].active = 0;
    host.inventory(inventory);
    tile.count = 2;
    require(vg_dock_set(&host, &scene) == VG_EXPIRED, "stale window cycle accepted");
    scene.revision = inventory.revision;
    tile.flags = 1;
    require(vg_dock_set(&host, &scene) == VG_INVALID, "background group skipped its top window");
    tile.cycle_token = 7;
    require(vg_dock_set(&host, &scene) == VG_OK, "background group target rejected");
    std::puts("Dock cycle ABI: 64-bit targets, inventory binding and expiry passed");
}

void visibilityProtocol()
{
    VgHost host;
    for (auto* missing : {static_cast<VgHost*>(nullptr), &host}) {
        require(vg_dock_activity(missing) == VG_DOCK_BLOCKED &&
                vg_dock_visibility_reply(missing, VG_DOCK_BLOCKED, 1) == VG_INVALID,
                "visibility accepted a missing or non-Dock host");
    }
    host.dock = std::make_unique<VgHost::Dock>();
    auto& ui = host.dock->visibility;
    require(vg_dock_activity(&host) == VG_DOCK_BLOCKED && ui.mode() == VG_DOCK_FLOAT,
            "Dock did not start blocked in floating mode");
    auto selectMode = [&](uint32_t mode) {
        VgDockStyle selected = VG_DOCK_STYLE_DEFAULT;
        selected.visibility = mode;
        return vg_dock_style(&host, &selected);
    };
    require(selectMode(VG_DOCK_MODE) == VG_INVALID &&
            vg_dock_activity(&host) == VG_DOCK_BLOCKED, "invalid visibility mode changed state");
    require(selectMode(VG_DOCK_FLOAT) == VG_OK && !ui.activity(0) &&
            vg_dock_visibility_reply(&host, vg_dock_activity(&host), 1) == VG_OK &&
            !ui.activity(0), "floating Dock retracted");

    require(selectMode(VG_DOCK_AUTO) == VG_OK && ui.mode() == VG_DOCK_AUTO &&
            !ui.activity(0), "mode change reused a previous retract request");
    const auto away = vg_dock_activity(&host);
    require(vg_dock_visibility_reply(&host, away, 2) == VG_INVALID &&
            !ui.activity(0),
            "invalid visibility reply changed state");
    require(vg_dock_visibility_reply(&host, away, 1) == VG_OK && ui.activity(0),
            "current auto-hide reply did not retract");
    require(!ui.activity(VG_DOCK_NEAR), "pointer entry did not reveal immediately");
    const auto nearSample = vg_dock_activity(&host);
    require((nearSample & VG_DOCK_NEAR) &&
            vg_dock_visibility_reply(&host, nearSample, 1) == VG_OK && !ui.activity(VG_DOCK_NEAR),
            "retract reply hid the Dock during interaction");
    // Returning to identical activity flags still starts a fresh delay.
    require(!ui.activity(0) && vg_dock_activity(&host) != away &&
            vg_dock_visibility_reply(&host, away, 1) == VG_EXPIRED && !ui.activity(0),
            "stale reply retracted the Dock after pointer exit");

    require(selectMode(VG_DOCK_AVOID) == VG_OK && ui.mode() == VG_DOCK_AVOID &&
            !ui.activity(VG_DOCK_MAXIMIZED), "maximized-window mode did not await a reply");
    const auto maximized = vg_dock_activity(&host);
    require((maximized & VG_DOCK_MAXIMIZED) &&
            vg_dock_visibility_reply(&host, maximized, 1) == VG_OK && ui.activity(VG_DOCK_MAXIMIZED) &&
            vg_dock_visibility_reply(&host, maximized, 0) == VG_OK && !ui.activity(VG_DOCK_MAXIMIZED),
            "maximized-window decision did not follow current reply");
    require(!ui.activity(VG_DOCK_BLOCKED) &&
            vg_dock_visibility_reply(&host, vg_dock_activity(&host), 1) == VG_OK &&
            !ui.activity(VG_DOCK_BLOCKED), "blocked Dock accepted retraction");
    std::puts("Dock visibility ABI: modes, interaction and generation checks passed");
    VgEvent event{sizeof(VgEvent)};
    host.activity(VG_DOCK_NEAR);
    host.activity(0);
    require(host.poll(0, event) == VG_OK && event.kind == VG_DOCK_ACTIVITY &&
            host.poll(0, event) == VG_TIMEOUT, "activity transitions did not coalesce");
    for (int i = 0; i != 50; ++i) host.activity(0);
    require(host.poll(0, event) == VG_TIMEOUT, "idle visibility woke the controller");
    host.visibilityChanged();
    require(host.poll(0, event) == VG_OK && event.kind == VG_DOCK_ACTIVITY,
            "mode selection did not wake the controller");
    std::puts("Dock activity: coalesced transitions, unchanged samples=50 idle events=0");
}

void pinUndoProtocol()
{
    VgHost host;
    host.dock = std::make_unique<VgHost::Dock>();
    const auto pins = std::make_unique<std::array<VgDockPin, 2>>();
    auto& [pin, copy] = *pins;
    pin.app = 16;
    pin.label[0] = pin.source[0] = pin.target[0] = 'A';
    pin.args[0] = '1';
    require(host.edit(VG_DOCK_UNDO), "empty Ctrl+Z rejected at queue");
    VgEvent event{sizeof(VgEvent)};
    require(host.poll(0, event) == VG_OK && event.kind == VG_DOCK_EDIT && event.reason == VG_DOCK_UNDO &&
            vg_dock_restore_pin(&host, 16, &copy) == VG_INVALID, "empty undo exposed a binding");
    require(host.propose(pin) && vg_dock_archive_pin(&host, 16) == VG_OK &&
            vg_dock_pin(&host, 16, &copy) == VG_INVALID &&
            vg_dock_restore_pin(&host, 17, &copy) == VG_INVALID, "unpin retained a live action");
    pin.args[0] = '2';
    require(host.propose(pin) && vg_dock_restore_pin(&host, 16, &copy) == VG_BUSY &&
            vg_dock_pin(&host, 16, &copy) == VG_OK && copy.args[0] == '2', "undo stole a reused slot");
    // A failed proposal and a failed disk write both leave the old undo valid.
    for (int i = 0; i < 2; ++i)
        require(vg_dock_forget_pin(&host, 16) == VG_OK &&
                vg_dock_restore_pin(&host, 16, &copy) == VG_OK && copy.args[0] == '1',
                "failed change consumed the previous binding");
    require(vg_dock_archive_pin(&host, 0) == VG_OK && vg_dock_forget_pin(&host, 16) == VG_OK &&
            vg_dock_restore_pin(&host, 16, &copy) == VG_INVALID, "replayed consumed pin undo");
    std::puts("Dock pin undo ABI: empty history, approved bindings, collisions and retry passed");
}

void repairProtocol()
{
    VgHost host;
    host.dock = std::make_unique<VgHost::Dock>();
    const auto pins = std::make_unique<std::array<VgDockPin, 3>>();
    auto& [pin, out, candidate] = *pins;
    pin.app = 16;
    pin.label[0] = pin.source[0] = pin.target[0] = 'A';
    pin.args[0] = 'X';
    candidate = pin;
    candidate.args[0] = 'x';
    VgEvent event{sizeof(VgEvent)};
    require(host.propose(pin) && host.poll(0, event) == VG_OK, "fixture pin");
    require(!host.repair(candidate, pin) && !host.repair(pin, pin), "outdated or unchanged binding");
    for (const auto commit : {0u, 1u}) {
        require(host.repair(pin, candidate) && !host.repair(pin, candidate) &&
                host.poll(0, event) == VG_OK && event.reason == VG_DOCK_REPAIR + pin.app,
                "repair queue ownership");
        require(vg_dock_finish_repair(&host, 16, 1) == VG_INVALID &&
                vg_dock_read_repair(&host, 17, 0, &out) == VG_INVALID &&
                vg_dock_read_repair(&host, 16, 0, &out) == VG_OK && out.args[0] == 'x' &&
                vg_dock_read_repair(&host, 16, 0, &out) == VG_INVALID &&
                vg_dock_pin(&host, 16, &out) == VG_OK && out.args[0] == 'X',
                "tentative binding escaped before disk commit");
        require(vg_dock_finish_repair(&host, 16, commit) == VG_OK &&
                vg_dock_pin(&host, 16, &out) == VG_OK && out.args[0] == (commit ? 'x' : 'X') &&
                host.takeBindingChange() == bool(commit) && !host.takeBindingChange(),
                "repair rollback or single publication");
    }
    require(vg_dock_restore_pin(&host, 16, &out) == VG_INVALID, "removal undo exposed repair archive");
    for (const auto commit : {0u, 1u}) {
        require(vg_dock_read_repair(&host, 16, 1, &out) == VG_OK && out.args[0] == 'X' &&
                vg_dock_finish_repair(&host, 16, commit) == VG_OK &&
                vg_dock_pin(&host, 16, &out) == VG_OK && out.args[0] == (commit ? 'X' : 'x'),
                "failed undo lost the original binding");
    }
    require(vg_dock_read_repair(&host, 16, 1, &out) == VG_INVALID, "repair undo replayed");
    std::puts("Dock repair: exact approvals, staging, rollback and one-shot undo passed");
}

void settingsProtocol()
{
    VgHost host;
    VgDockStyle style = VG_DOCK_STYLE_DEFAULT;
    VgCmd cmd{sizeof(VgCmd), VG_APPLY, 1, 1, 0, VG_CLEAR, .9f, .1f, 12.f, .8f, .2f, 27.f, 21.f};
    require(vg_dock_style(&host, &style) == VG_INVALID && vg_settings_submit(&host, &cmd, &style) == VG_INVALID,
            "non-Dock host accepted a layout");
    host.dock = std::make_unique<VgHost::Dock>();
    require(vg_dock_style(&host, &style) == VG_OK && host.takeStyle()->icon_dip == 44 && !host.takeStyle(),
            "invalid startup style delivery");
    style.theme = 2;
    style.edge = 3;
    style.window_behavior = 2;
    style.visibility = VG_DOCK_AUTO;
    host.publish(1, VG_SOLID, VG_MANUAL);
    VgEvent event{sizeof(VgEvent)};
    require(host.poll(0, event) == VG_OK && host.editMaterial(VG_EDIT_PREVIEW, cmd, &style) &&
            host.poll(0, event) == VG_OK && event.kind == VG_MATERIAL, "solid Dock could not edit layout");
    VgCmd out{sizeof(VgCmd)};
    VgDockStyle input{};
    require(vg_settings_read(&host, event.seq, &out, &input) == VG_OK && input.visibility == VG_DOCK_AUTO && input.theme == 2 &&
            input.edge == 3 && input.window_behavior == 2 &&
            host.dock->visibility.mode() == VG_DOCK_FLOAT, "preview changed the saved visibility");
    cmd.op = VG_SYNC;
    cmd.flags = VG_ALLOW | VG_RESUME;
    require(vg_settings_submit(&host, &cmd, &style) == VG_INVALID, "settings could request capture");
    cmd.op = VG_PREVIEW;
    cmd.flags = 0;
    for (auto bad : {VgDockStyle{3, 44, 18, 12, 100, 0}, VgDockStyle{0, 65, 18, 12, 100, 0},
                     VgDockStyle{0, 44, 7, 12, 100, 0}, VgDockStyle{0, 44, 18, 49, 100, 0},
                     VgDockStyle{0, 44, 18, 12, 101, 0}, VgDockStyle{0, 44, 18, 12, 100, 3},
                     VgDockStyle{0, 44, 18, 12, 100, 0, 3}, VgDockStyle{0, 44, 18, 12, 100, 0, 0, 4},
                     VgDockStyle{0, 44, 18, 12, 100, 0, 0, 0, 3}}) {
        require(vg_settings_submit(&host, &cmd, &bad) == VG_INVALID &&
                vg_dock_style(&host, &bad) == VG_INVALID, "invalid style crossed ABI");
    }
    require(vg_settings_submit(&host, &cmd, &style) == VG_OK, "first settings preview");
    ++cmd.seq;
    style.icon_dip = 52;
    cmd.blur = .27f;
    require(vg_settings_submit(&host, &cmd, &style) == VG_OK, "second settings preview");
    std::optional<VgDockStyle> delivered;
    const auto latest = host.next(&delivered);
    require(latest && latest->seq == 2 && latest->blur == .27f && delivered && delivered->icon_dip == 52 &&
            !host.next(), "optics and geometry did not coalesce together");
    host.publish(2, VG_HIDDEN, VG_LOCKED);
    require(!host.editMaterial(VG_EDIT_APPLY, cmd, &style) &&
            vg_settings_submit(&host, &cmd, &style) == VG_EXPIRED, "lock accepted stale settings");
    std::puts("Settings ABI: validation, paired previews, solid editing and lock passed");
}

void materialProtocol()
{
    // Drive the editor side directly, then consume its messages through the C ABI.
    // There is no UI thread here, so every coalescing boundary is deterministic.
    VgHost host;
    uint64_t epoch = 0x100000001ull;
    VgCmd clear{sizeof(VgCmd), VG_APPLY, 41, epoch, 0, VG_CLEAR, 0.9f, 0.1f, 12.f,
                0.8f, 0.2f, 38.f, 21.f, 0.5f, 0xabcdef, 0};
    auto frost = clear;
    frost.preset = VG_FROST;
    frost.refraction = frost.dispersion = 0.f;
    auto invalid = clear;
    invalid.blur = std::numeric_limits<float>::quiet_NaN();
    require(!host.defaults(VG_CLEAR) &&
            vg_material_defaults(&host, &frost, &clear) == VG_INVALID &&
            vg_material_defaults(&host, &invalid, &frost) == VG_INVALID &&
            vg_material_defaults(&host, &clear, &frost) == VG_OK, "invalid material defaults contract");
    auto draft = clear;
    clear.blur = 0.6f;
    const auto defaults = host.defaults(VG_CLEAR);
    require(defaults && defaults->blur == draft.blur && host.defaults(VG_FROST) &&
            !host.editMaterial(VG_EDIT_PREVIEW, draft), "borrowed defaults or edited a solid panel");

    VgEvent event{sizeof(VgEvent)};
    const auto publish = [&](uint32_t blockers = 0) {
        host.publish(epoch, VG_LIVE, blockers);
        require(vg_poll(&host, 0, &event) == VG_OK && event.kind == VG_STATE &&
                event.epoch == epoch && event.blockers == blockers, "missing material session state");
    };
    const auto receive = [&](uint32_t reason) {
        require(vg_poll(&host, 0, &event) == VG_OK && event.kind == VG_MATERIAL && event.seq &&
                event.epoch == epoch && event.state == VG_LIVE && event.reason == reason,
                "missing or misrouted material event");
        return event.seq;
    };
    publish(VG_FULLSCREEN);
    require(!host.editMaterial(VG_EDIT_PREVIEW, draft), "blocked panel accepted a preview");
    publish();
    require(!host.editMaterial(0, draft) && !host.editMaterial(VG_EDIT_PREVIEW, invalid),
            "accepted invalid material action or values");
    for (int i = 0; i <= 100; ++i) {
        draft.blur = float(i) / 100.f;
        require(host.editMaterial(VG_EDIT_PREVIEW, draft), "dropped preview before coalescing");
    }
    const auto preview = receive(VG_EDIT_PREVIEW);
    VgCmd out{};
    require(vg_material_read(&host, preview, &out) == VG_INVALID, "accepted unsized edit output");
    out.size = sizeof(out);
    draft.blur = 0.2f;
    require(vg_material_read(&host, preview + 1, &out) == VG_EXPIRED &&
            vg_material_read(&host, preview, &out) == VG_OK && out.blur == 1.f &&
            out.tint_rgb == draft.tint_rgb && vg_material_read(&host, preview, &out) == VG_EXPIRED &&
            vg_material_finish(&host, preview, 1) == VG_EXPIRED &&
            vg_poll(&host, 0, &event) == VG_TIMEOUT, "preview was not a single owned, one-shot copy");

    for (auto reason : {VG_EDIT_APPLY, VG_EDIT_CANCEL, VG_EDIT_UNDO}) {
        const bool success = reason != VG_EDIT_APPLY;
        require(host.editMaterial(VG_EDIT_PREVIEW, draft) && host.editMaterial(reason, frost) &&
                !host.editMaterial(VG_EDIT_PREVIEW, draft) && !host.editMaterial(VG_EDIT_CANCEL, draft) &&
                !host.defaults(VG_CLEAR), "terminal edit failed to fence subsequent edits");
        const auto ticket = receive(reason);
        require(ticket != preview && vg_material_read(&host, ticket, &out) == VG_OK &&
                out.preset == VG_FROST && vg_poll(&host, 0, &event) == VG_TIMEOUT,
                "terminal edit did not supersede the queued preview");
        require(vg_material_finish(&host, preview, 1) == VG_EXPIRED &&
                vg_material_finish(&host, ticket, 2) == VG_INVALID &&
                vg_material_finish(&host, ticket, success) == VG_OK &&
                vg_material_finish(&host, ticket, !success) == VG_EXPIRED &&
                !host.editMaterial(VG_EDIT_PREVIEW, draft), "stale or duplicate terminal reply accepted");
        const auto result = host.takeMaterialResult();
        require(result && *result == success && !host.takeMaterialResult() && host.defaults(VG_CLEAR),
                "terminal result missing, repeated or left editor blocked");
    }

    // A session transition can race polling, reading the payload or dispatching a result.
    require(host.editMaterial(VG_EDIT_APPLY, draft), "failed to queue old-session apply");
    draft.epoch = ++epoch;
    publish();
    require(vg_poll(&host, 0, &event) == VG_TIMEOUT && host.editMaterial(VG_EDIT_CANCEL, draft),
            "queued edit survived session change");
    const auto stale = receive(VG_EDIT_CANCEL);
    draft.epoch = ++epoch;
    publish();
    require(vg_material_read(&host, stale, &out) == VG_EXPIRED &&
            host.editMaterial(VG_EDIT_APPLY, draft), "delivered edit survived session change");
    const auto current = receive(VG_EDIT_APPLY);
    require(vg_material_read(&host, current, &out) == VG_OK &&
            vg_material_finish(&host, stale, 1) == VG_EXPIRED &&
            vg_material_finish(&host, current, 1) == VG_OK, "stale reply completed a new edit");
    ++epoch;
    publish();
    require(!host.takeMaterialResult() && host.defaults(VG_CLEAR), "old result reached a new session");
    std::puts("Material ABI: owned previews, coalescing, terminal replies and epoch expiry passed");
}

HWND ownWindow(const wchar_t* type)
{
    HWND window{};
    while ((window = FindWindowExW(nullptr, window, type, nullptr))) {
        DWORD pid{};
        GetWindowThreadProcessId(window, &pid);
        if (pid == GetCurrentProcessId()) return window;
    }
    return nullptr;
}

VgEvent next(VgHost* host, bool skipState = true)
{
    const auto end = GetTickCount64() + 5000;
    do {
        VgEvent e{};
        e.size = sizeof(e);
        const auto rc = vg_poll(host, 250, &e);
        if (rc == VG_TIMEOUT) continue;
        require(rc == VG_OK && e.size == sizeof(e), "event poll failed");
        std::printf("kind=%u seq=%llu epoch=%llu state=%u blockers=%u reason=%u hr=0x%08X\n",
                    e.kind, e.seq, e.epoch, e.state, e.blockers, e.reason, unsigned(e.hr));
        if (!skipState || e.kind != VG_STATE || e.seq != 0) return e;
    } while (GetTickCount64() < end);
    throw std::runtime_error("missing host event");
}

void exercise(VgHost* host)
{
    VgEvent badOutput{};
    require(vg_poll(host, 0, &badOutput) == VG_INVALID, "accepted missing output size");
    const auto initial = next(host, false);
    require(initial.kind == VG_STATE && !initial.seq && initial.state == VG_SOLID && initial.epoch,
            "host must start solid");
    const auto panel = ownWindow(L"VitraDesktopPanel");
    const auto surface = ownWindow(L"VitraDesktopSurface");
    if (!panel || !surface) throw std::runtime_error("missing host windows at startup");
    const auto prompts = [&] { return reinterpret_cast<UINT_PTR>(GetPropW(panel, L"TestConsentRequests")); };
    require(!IsWindowVisible(surface) && !prompts(), "startup requested capture");
    auto* running = host;
    require(vg_destroy(&running) == VG_BUSY && running == host, "destroyed a running host");

    uint64_t seq{};
    auto epoch = initial.epoch;
    const auto command = [&](uint32_t op, uint32_t flags = 0) -> VgCmd {
        return {sizeof(VgCmd), op, ++seq, epoch, flags, VG_CLEAR, 0.9f, 0.1f, 12.f,
                0.8f, 0.2f, 38.f, 21.f, 0.5f, 0xabcdef, 0};
    };
    const auto submit = [&](VgCmd cmd, int expected = VG_OK) {
        const auto rc = vg_submit(host, &cmd);
        if (rc != expected)
            std::fprintf(stderr, "op=%u seq=%llu epoch=%llu returned %d, expected %d\n",
                         cmd.op, cmd.seq, cmd.epoch, rc, expected);
        require(rc == expected, "unexpected command admission");
        return cmd.seq;
    };
    auto invalid = command(VG_APPLY);
    --invalid.size;
    submit(invalid, VG_INVALID);
    invalid = command(VG_SYNC);
    invalid.refraction = std::numeric_limits<float>::quiet_NaN();
    submit(invalid, VG_INVALID);
    invalid = command(VG_PREVIEW);
    invalid.tint_rgb |= 0xff000000u;
    submit(invalid, VG_INVALID);
    invalid = command(VG_APPLY);
    invalid.reserved = 1;
    submit(invalid, VG_INVALID);
    submit(command(VG_PREVIEW, VG_ALLOW), VG_INVALID);

    const auto start = submit(command(VG_SYNC, VG_ALLOW | VG_RESUME));
    const auto active = next(host);
    require(active.seq == start && active.kind == VG_APPLIED && active.state == VG_LIVE &&
            IsWindowVisible(surface) && prompts() == 1, "acknowledged before first presentation");
    epoch = active.epoch;

    // Preview is lossy. The next terminal event must belong to the committed material.
    for (float blur : {0.3f, 0.8f}) {
        auto preview = command(VG_PREVIEW);
        preview.blur = blur;
        submit(preview);
    }
    auto apply = command(VG_APPLY);
    apply.preset = VG_FROST;
    submit(apply);
    const auto applied = next(host);
    require(applied.kind == VG_APPLIED && applied.seq == apply.seq && applied.state == VG_LIVE,
            "preview leaked a receipt or displaced APPLY");

    const auto pending = submit(command(VG_APPLY));
    auto revoke = command(VG_INHIBIT);
    revoke.epoch = initial.epoch;
    submit(revoke);
    const auto first = next(host);
    const auto second = next(host);
    const auto& ordinary = first.seq == pending ? first : second;
    const auto& paused = first.seq == pending ? second : first;
    // A fast renderer can finish before INHIBIT is admitted, but never after quiescence.
    require(ordinary.seq == pending && (ordinary.kind == VG_REJECTED ||
            (ordinary.kind == VG_APPLIED && first.seq == pending)), "lost or late ordinary receipt");
    require(paused.seq == revoke.seq && paused.kind == VG_QUIESCED && paused.epoch > epoch &&
            paused.state == VG_SOLID && (paused.blockers & VG_MANUAL) && !IsWindowVisible(surface),
            "inhibit failed to retire the session");

    submit(command(VG_SYNC, VG_ALLOW | VG_RESUME), VG_EXPIRED);
    epoch = paused.epoch;
    const auto retry = submit(command(VG_RETRY));
    const auto rejected = next(host);
    require(rejected.seq == retry && rejected.kind == VG_REJECTED && prompts() == 1,
            "retry cleared the pause latch");
    const auto resume = submit(command(VG_SYNC, VG_ALLOW | VG_RESUME));
    const auto resumed = next(host);
    require(resumed.seq == resume && resumed.kind == VG_APPLIED && prompts() == 2,
            "explicit resume did not request fresh consent");
    epoch = resumed.epoch;
    const auto rebuild = submit(command(VG_RETRY));
    const auto rebuilt = next(host);
    require(rebuilt.seq == rebuild && rebuilt.kind == VG_APPLIED && rebuilt.state == VG_LIVE &&
            rebuilt.epoch > epoch && prompts() == 2, "authorized retry did not rebuild the source");
    epoch = rebuilt.epoch;
    const auto hide = submit(command(VG_SYNC, VG_DEMO | VG_HIDE));
    const auto hidden = next(host);
    require(hidden.seq == hide && hidden.kind == VG_QUIESCED && hidden.state == VG_HIDDEN &&
            (hidden.blockers & VG_PRESENTATION) && !IsWindowVisible(surface) && !IsWindowVisible(panel),
            "presentation mode did not retire both layers");
    epoch = hidden.epoch;
    const auto blocked = submit(command(VG_RETRY));
    const auto stillHidden = next(host);
    require(stillHidden.seq == blocked && stillHidden.kind == VG_REJECTED && prompts() == 2,
            "retry bypassed presentation mode");
    const auto staleResume = submit(command(VG_SYNC, VG_ALLOW | VG_RESUME));
    const auto refused = next(host);
    require(refused.seq == staleResume && refused.kind == VG_REJECTED && prompts() == 2 &&
            (refused.blockers & VG_PRESENTATION), "SYNC bypassed the presentation latch");
    SendMessageW(panel, WM_KEYDOWN, VK_F4, 0);
    VgEvent left{};
    do { left = next(host, false); } while (left.epoch <= epoch);
    require(!(left.blockers & VG_PRESENTATION) && (left.blockers & VG_MANUAL) && prompts() == 2,
            "ending presentation resumed capture");
    epoch = left.epoch;
    const auto ask = submit(command(VG_SYNC, VG_ALLOW | VG_RESUME));
    const auto denied = next(host);
    require(denied.seq == ask && denied.kind == VG_REJECTED && denied.reason == VG_DENIED &&
            denied.state == VG_SOLID && prompts() == 3 && !IsWindowVisible(surface),
            "declined request opened a source");
}

} // namespace

int main()
{
    VgHost* host{};
    try {
        cycleProtocol();
        visibilityProtocol();
        pinUndoProtocol();
        repairProtocol();
        settingsProtocol();
        materialProtocol();
        require(vg_create(VG_ABI_VERSION + 1, &host) == VG_VERSION && !host, "ABI version mismatch");
        VgDockScene scene{sizeof(VgDockScene), VG_DOCK_VERSION, 1};
        scene.items[0].app = 16;
        scene.items[0].flags = 1;
        scene.items[0].label[0] = 'A';
        require(vg_create_dock(VG_ABI_VERSION, &scene, &host) == VG_INVALID && !host,
                "unbound application ID was launchable");
        const auto pin = std::make_unique<VgDockPin>();
        pin->app = 16;
        pin->label[0] = 'B';
        pin->source[0] = pin->target[0] = 'X';
        require(vg_create_dock_with_pins(VG_ABI_VERSION, &scene, pin.get(), 1, &host) == VG_INVALID && !host,
                "unmatched launch label accepted");
        pin->label[0] = 'A';
        pin->args[2047] = '!';
        require(vg_create_dock_with_pins(VG_ABI_VERSION, &scene, pin.get(), 1, &host) == VG_INVALID && !host,
                "unterminated arguments accepted");
        require(vg_create(VG_ABI_VERSION, &host) == VG_OK && host, "create failed");
        exercise(host);
        const auto rc = vg_stop(host, 0);
        require(rc == VG_OK || rc == VG_TIMEOUT, "nonblocking stop failed");
        if (rc == VG_TIMEOUT) require(vg_stop(host, 5000) == VG_OK, "stop did not finish");
        require(!ownWindow(L"VitraDesktopPanel") && !ownWindow(L"VitraDesktopSurface"),
                "window survived stop");
        require(vg_destroy(&host) == VG_OK && !host, "destroy did not clear the handle");
        // Stop before the UI is necessarily attached. No stale HWND may survive.
        require(vg_create(VG_ABI_VERSION, &host) == VG_OK && host, "second lifecycle failed");
        require(vg_stop(host, 5000) == VG_OK && vg_destroy(&host) == VG_OK && !host,
                "shutdown during startup failed");
        std::puts("Host ABI: validation, first presentation, previews, inhibit, resume and shutdown passed");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Host ABI: %s\n", e.what());
        if (host && vg_stop(host, 5000) == VG_OK) vg_destroy(&host);
        return 1;
    }
}
