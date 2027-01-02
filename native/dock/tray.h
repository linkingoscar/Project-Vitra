#pragma once

#include <windows.h>
#include <shellapi.h>
#include <optional>
#include <string>

namespace vitra::dock {

// Owned by the UI thread. This manages only the notification icon for the
// supplied Dock window. The test supplies a recorder instead of Explorer.
class Tray {
public:
    enum class Action { None, Focus, Menu };
    struct Event {
        Action action{};
        POINT point{};
    };
    static constexpr UINT callback = WM_APP + 33;
    static bool isShellRestart(UINT msg);
    static constexpr UINT_PTR retryTimer = 0x5654;
    using Notify = bool (*)(DWORD, NOTIFYICONDATAW&);

    explicit Tray(Notify send = nullptr);
    ~Tray() { stop(); }
    Tray(const Tray&) = delete;
    Tray& operator=(const Tray&) = delete;

    void start(HWND owner);
    bool ready() const { return registered && version4; }
    void status(bool live, bool frost, bool presenting = false);
    void groupStatus(const std::wstring& text);
    void stop();
    std::optional<Event> handle(UINT msg, WPARAM w, LPARAM l);

private:
    static constexpr UINT id = 1;
    enum class Mode { Solid, Clear, Frost, Presentation };
    Notify notify;
    HWND window{};
    UINT retryMs{1000};
    Mode mode{Mode::Solid};
    std::wstring group;
    // Keep ownership for NIM_DELETE even when Explorer no longer confirms
    // the entry. A legacy registration still supports keyboard/mouse input.
    bool owned{}, registered{}, version4{}, waiting{};

    NOTIFYICONDATAW data() const;
    void install();
    void update();
    void schedule();
    void cancel();
    POINT menuPoint(WPARAM w) const;
};

} // namespace vitra::dock
