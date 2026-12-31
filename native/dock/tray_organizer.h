#pragma once
#include "menu.h"
#include "vitra_tray.h"

#include <algorithm>
#include <atomic>
#include <memory>
#include <span>

namespace vitra::dock {

struct TrayIdentity {
    HWND area{};
    DWORD pid{};
    uint64_t started{};
    std::vector<int> runtime;
    bool operator==(const TrayIdentity&) const = default;
};

struct TrayButton {
    TrayIdentity key;
    std::wstring label;
    uint64_t preference{};
    bool operator==(const TrayButton&) const = default;

    // A label or a persisted sort key is never an invocation identity.
    bool matchesInvocation(const TrayButton& request) const
    {
        return key.area && key.pid && key.started && !key.runtime.empty() && key.runtime.size() <= 32 &&
               !label.empty() && label.size() <= 128 && *this == request;
    }
    bool uniqueIn(std::span<const TrayButton> seen) const
    {
        return std::none_of(seen.begin(), seen.end(), [&](const auto& b) { return b.key == key; });
    }
};

// A null target is a read. A non-null target is the user's explicit command
// and must be resolved again in the visible notification area.
using TrayProbe = std::vector<TrayButton> (*)(HWND, const std::atomic_bool&, const TrayButton*);
std::vector<TrayButton> explorerTray(HWND owner, const std::atomic_bool& cancelled, const TrayButton* target);

enum class TrayStatus { Ready, Empty, Stale, Ambiguous, ReadFailed, InvokeFailed, Invoked, Cancelled };
struct TrayResult {
    TrayStatus status{TrayStatus::ReadFailed};
    std::vector<TrayButton> items;
};
using TrayQuery = TrayResult (*)(HWND, const std::atomic_bool&, const TrayButton*);
TrayResult queryExplorerTray(HWND owner, const std::atomic_bool& cancelled, const TrayButton* target);

class TrayOrganizer {
public:
    static constexpr UINT ready = WM_APP + 47;
    explicit TrayOrganizer(TrayProbe probe = explorerTray);
    explicit TrayOrganizer(TrayQuery query);
    static bool isNotice(const Row& row);
    ~TrayOrganizer() { cancel(); }
    TrayOrganizer(const TrayOrganizer&) = delete;
    TrayOrganizer& operator=(const TrayOrganizer&) = delete;
    std::vector<Row> quick();
    std::vector<Row> select(HWND owner, uint64_t command);
    std::vector<Row> complete(WPARAM ticket);
    void beforePopup(const std::vector<Row>& rows);
    void menuClosed();
    void cancel();

private:
    struct Job;
    TrayProbe probe{};
    TrayQuery query{};
    std::shared_ptr<Job> request;
    uint32_t generation{};
    bool system{};
    bool sessionOnly{};
    unsigned ambiguous{}, stale{};
    TrayStatus lastFailure{TrayStatus::Ready};
    std::vector<uint32_t> shortcuts, order;
    std::vector<TrayIdentity> previous;
    std::vector<TrayButton> buttons;
    Row link(std::wstring label, uint32_t command, uint32_t id = 0) const;
    Row shortcut(uint32_t id) const;
    std::vector<Row> list(bool expand = false);
    std::vector<Row> details(uint32_t id);
    std::vector<Row> fallback(TrayStatus status) const;
    void collectFailure();
    bool preferences(bool save);
    bool start(HWND owner, const TrayButton* target);
};

} // namespace vitra::dock
