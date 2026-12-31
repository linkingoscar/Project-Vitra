#pragma once

#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace vitra::dock {

struct Window {
    std::uint64_t app, token;
    std::wstring label, title;
    bool active;
};

// UI-thread only. Only opaque, process-local IDs leave the catalog.
class Catalog {
public:
    Catalog();
    ~Catalog();
    std::vector<Window> scan();
    bool activate(std::uint64_t token);
    bool launch(std::uint64_t app);
    HICON icon(std::uint64_t app, int pixels); // Caller destroys the copy.

private:
    struct State;
    std::unique_ptr<State> state;
};

} // namespace vitra::dock
