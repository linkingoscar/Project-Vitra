#pragma once

#include <windows.h>

#include <cstdint>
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
};

// UI-thread only. Only opaque, process-local IDs cross the controller ABI.
class Catalog {
public:
    Catalog();
    ~Catalog();
    std::vector<Window> scan();
    bool activate(std::uint64_t token);
    bool launch(std::uint64_t app);
    HICON icon(std::uint64_t app, int pixels);
    std::optional<IconSource> iconSource(std::uint64_t app) const;

private:
    struct State;
    std::unique_ptr<State> state;
};

} // namespace vitra::dock
