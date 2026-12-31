#pragma once

#include <windows.h>
#include "launch.h"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace vitra::dock {

struct Window {
    std::uint64_t app, token;
    std::wstring label, title;
    bool active;
};

// A snapshot for native icon extraction. The worker must check HWND/PID and
// the UI must still match the token when accepting the result.
struct IconSource {
    std::uint64_t app, token;
    HWND hwnd;
    DWORD pid;
    std::wstring file{};
    // Optional cosmetic override. Never used to identify or launch an app.
    enum class Style { Application, Pack, Calendar, Clock } style{Style::Application};
    std::wstring picture{};
    uint64_t revision{};
};

// UI-thread only. Launch targets come from the approved pin list, never
// from window captions, relaunch commands or the window's claimed ID.
class Catalog {
public:
    Catalog();
    ~Catalog();
    std::vector<Window> scan(HWND priorForeground = nullptr);
    void retire(HWND window) noexcept;
    // The STA can process cancellation while resolving a window. Check the
    // caller's session against the resolved identity before restoring it.
    // Preview and animation callers can pin the actual recipient across
    // resolution. Ordinary commands retain the system popup selection path.
    bool activate(std::uint64_t token, const std::function<bool(const IconSource&)>& approve = {},
                  HWND expectedRecipient = nullptr);
    std::optional<IconSource> resolve(std::uint64_t token) const;
    std::optional<IconSource> resolve(HWND window) const;
    bool launch(std::uint64_t app, const std::function<bool()>& approve = {});
    bool bind(std::map<std::uint64_t, Launch> pins);
    std::uint64_t builtin(const Launch& pin) const;
    std::wstring pinSource(std::uint64_t app, std::wstring* model = nullptr) const;
    std::vector<IconSource> iconSources(std::uint64_t app) const;

private:
    struct State;
    std::unique_ptr<State> state;
};

} // namespace vitra::dock
