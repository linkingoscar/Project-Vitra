#pragma once

#include "e15/contracts.h"
#include <windows.h>
#include <functional>
#include <memory>
#include <string>

namespace vitra::e15 {

// UI callbacks must enqueue intents, never re-enter update or destroy the
// session from a window callback. id zero is reserved for the popup.
struct WidgetRoutes {
    std::function<void()> pin, stopCapture, timeChanged;
    std::function<void(std::uint64_t)> hide;
    std::function<void(std::uint64_t, FrameSample)> sample;
    std::function<void()> exclusionFailed;
};

// Owned by one screen's STA. Existing host GDI+ startup must outlive this.
class Widgets final {
public:
    Widgets();
    ~Widgets();
    Widgets(const Widgets&) = delete;
    Widgets& operator=(const Widgets&) = delete;

    bool create(HWND owner, WidgetRoutes routes);
    bool update(Context ctx, RECT work, unsigned dpi, std::span<const Placement> items,
                bool topBar, bool suspended, bool requireExclusion);
    bool openCalendar(HWND anchor, HWND returnTo);
    void dismiss();
    bool excluded() const;
    std::wstring time() const;
    std::wstring date() const;
    void refresh();
    void suspend();
    void shutdown();

    HWND popup() const;
    HWND window(std::uint64_t id) const;
    unsigned subscriptions() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace vitra::e15
