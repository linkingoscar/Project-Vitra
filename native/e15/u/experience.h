#pragma once

#include "../contracts.h"
#include <windows.h>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace vitra::e15::u {

// UI projections only. The host supplies committed values, never credentials,
// taskbar handles, frame data or a second settings store.
using Id = std::uint64_t;
enum class Shortcut { Network, Sound, Power, Mute, Quieter, Louder };

struct Display {
    Context context;
    std::wstring name;
    bool writable{};
    bool canUndoReset{}; // I confirms the current one-step undo is this screen's reset
};

struct Snapshot {
    Display here;
    std::vector<Display> others;
    std::vector<Placement> committed;
    RECT work{}; // host-confirmed physical pixels, clear of Dock and reserved edges
    unsigned dpi{96};
    bool fresh{}, suspended{}; // fresh excludes legacy, broken and isolated profiles
    ShellStatus system;
    bool dockHandoff{}; // host confirms access to tray, recovery and control center
    std::wstring app, time, date, power, network, sound, captureStatus;
    Id audioEndpoint{}; // nonzero only for a controllable, current endpoint
    std::wstring recoveryStatus;
    Id recoveryOperation{};
};

struct Intent {
    Command command;
    std::optional<bool> visible; // desired value for Update / initial TopBar
    bool tray{}; // RevealTaskbar: I verifies visibility, then opens TrayOrganizer
    // Reset has target 0. Recheck the preview against R's draft before apply.
    std::optional<Placement> reset;
};

struct Routes {
    // On the UI thread, validate again before execution. nullopt queues an
    // ordinary action for reply(). Post snapshot changes after returning.
    // Protective actions bypass the queue and retain the host's own receipts.
    std::function<std::optional<Result>(Intent)> route;
    // Release only the identified manual reveal. I owns its token and all
    // tray-menu tokens. Never hide anything in a release callback.
    std::function<void(Command)> release;
    std::function<Result(Shortcut, Context, Id endpoint)> shortcut;
    bool shellAvailable{}, dockMoveAvailable{};
    // Compute one default placement on a disposable draft. Never commit here.
    std::function<std::optional<Placement>(Context, Id)> preview;
};

class Experience {
public:
    Experience();
    ~Experience();
    Experience(const Experience&) = delete;
    Experience& operator=(const Experience&) = delete;

    // Create hidden, then let the host check both windows for exclusion
    // before update() can show either. Never activate a surface on startup.
    bool create(HWND owner, Routes routes);
    void update(Snapshot state);
    bool current(Command original) const; // recheck before dispatch of queued work
    bool reply(Command original, Result result);
    bool openCenter(HWND returnTo = nullptr); // Dock / V menu, even with the bar off
    bool focusBar(HWND returnTo = nullptr);
    void dismiss();
    HWND bar() const;
    HWND panel() const;
    HWND timeButton() const; // local calendar anchor and Esc return target

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace vitra::e15::u
