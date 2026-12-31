#include "tray_organizer.h"

#include <shellapi.h>
#include <algorithm>
#include <array>
#include <optional>
#include <thread>
#include <utility>

namespace {
std::atomic<VgTrayPolicy> policy{};
std::atomic<VgTrayPreferences> persistence{};
// One in-flight shell query even if a provider stops answering and the
// user repeatedly closes/reopens the menu. No join on the UI thread.
std::atomic_flag busy{};
}

extern "C" void __cdecl vg_register_tray_policy(VgTrayPolicy callback)
{
    policy.store(callback);
}

extern "C" void __cdecl vg_register_tray_preferences(VgTrayPreferences callback)
{
    persistence.store(callback);
}

namespace vitra::dock {
namespace {
constexpr auto promoted = VG_TRAY_PROMOTED;
enum Command : uint32_t { Manage = 1, Expand, Read, Waiting, Settings, Details, Toggle, Up, Down, Invoke, Back };
constexpr struct { const wchar_t* label; Action action; } defaults[] = {
    {L"清透玻璃", Action::Clear}, {L"磨砂玻璃", Action::Frost}, {L"纯色 · 停止采集", Action::Pause},
    {L"聚焦 Dock", Action::Focus}, {L"固定应用…", Action::Apps}, {L"Windows 任务栏设置", Action::Tray},
};

bool arrange(std::vector<uint32_t>& entries, uint32_t id = 0, uint32_t edit = VG_TRAY_LAYOUT)
{
    const auto callback = policy.load();
    return callback && !entries.empty() && entries.size() <= VG_TRAY_LIMIT &&
           callback(entries.data(), uint32_t(entries.size()), id, edit) == 1;
}
}

struct TrayOrganizer::Job {
    std::atomic_bool cancelled{}, done{};
    std::vector<TrayButton> result;
    uint32_t ticket{};
    bool invoking{};
};

TrayOrganizer::TrayOrganizer(TrayProbe read) : probe(read)
{
    for (uint32_t id = 1; id <= std::size(defaults); ++id)
        shortcuts.push_back(id <= 3 ? id | promoted : id);
    preferences(false);
    arrange(shortcuts);
}

bool TrayOrganizer::preferences(bool save)
{
    const auto callback = persistence.load();
    if (!callback) return true;
    auto& entries = system ? order : shortcuts;
    if (entries.empty() || entries.size() > VG_TRAY_LIMIT ||
        (system && entries.size() != buttons.size())) return false;
    std::array<uint64_t, VG_TRAY_LIMIT> keys{};
    for (size_t i = 0; i < entries.size(); ++i)
        keys[i] = system ? buttons[i].preference : i + 1;
    auto next = entries;
    if (callback(next.data(), keys.data(), uint32_t(next.size()), system, save) != 1) return false;
    if (!save) {
        // A preference may only reorder existing actions and change priority.
        std::array<bool, VG_TRAY_LIMIT> seen{};
        for (const auto row : next) {
            const auto id = row & ~promoted;
            if (!id || id > next.size() || seen[id - 1]) return false;
            seen[id - 1] = true;
        }
        entries = std::move(next);
    }
    return true;
}

void TrayOrganizer::cancel()
{
    if (request) request->cancelled = true;
    request.reset();
    buttons.clear();
    system = false;
    ++generation;
}

void TrayOrganizer::beforePopup(const std::vector<Row>& rows)
{
    for (const auto& row : rows)
        if (row.action == Action::Tray && row.value && (row.value >> 32) == generation) return;
    cancel();
}

void TrayOrganizer::menuClosed()
{
    // Losing focus closes the popup without a selection or Escape. Release
    // transient names, but allow a command explicitly chosen to finish.
    if (system || (request && (!request->invoking || request->done))) cancel();
}

Row TrayOrganizer::link(std::wstring label, uint32_t command, uint32_t id) const
{
    return {std::move(label), Action::Tray, (uint64_t(generation) << 32) | (command << 16) | id};
}

Row TrayOrganizer::shortcut(uint32_t id) const
{
    const auto& item = defaults[id - 1];
    if (item.action == Action::Tray) return link(item.label, Settings);
    return {item.label, item.action};
}

std::vector<Row> TrayOrganizer::quick()
{
    cancel();
    std::vector<Row> rows;
    bool more{};
    for (const auto entry : shortcuts) {
        if (entry & promoted) rows.push_back(shortcut(entry & ~promoted));
        else more = true;
    }
    if (more) rows.push_back(link(L"展开已折叠的快捷项…", Expand));
    rows.push_back(link(L"整理托盘…", Manage));
    return rows;
}

std::vector<Row> TrayOrganizer::list(bool expand)
{
    std::vector<Row> rows;
    if (!system && !expand) rows.push_back(link(L"读取可见系统托盘…", Read));
    bool folded{};
    for (const auto entry : system ? order : shortcuts) {
        const auto id = entry & ~promoted;
        const bool priority = (entry & promoted) != 0;
        if (!system && expand) {
            if (!priority) rows.push_back(shortcut(id));
        } else if (system && !expand && !priority) {
            folded = true;
        } else {
            auto title = system ? buttons[id - 1].label : shortcut(id).text;
            rows.push_back(link((priority ? L"★  " : L"折叠　") + title, Details, id));
        }
    }
    if (folded) rows.push_back(link(L"展开已折叠的系统项…", Expand));
    if (system) rows.push_back(link(L"返回 Vitra 快捷项", Manage));
    else if (expand) rows.push_back(link(L"整理托盘…", Manage));
    return rows;
}

std::vector<Row> TrayOrganizer::details(uint32_t id)
{
    const auto& entries = system ? order : shortcuts;
    const auto pos = std::find_if(entries.begin(), entries.end(),
                                  [id](auto item) { return (item & ~promoted) == id; });
    if (pos == entries.end()) return {};
    const bool priority = (*pos & promoted) != 0;
    std::vector<Row> rows;
    rows.push_back(system ? link(L"运行系统托盘项 · " + buttons[id - 1].label, Invoke, id) : shortcut(id));
    rows.push_back(link(priority ? L"折叠此项" : L"设为优先", Toggle, id));
    if (pos != entries.begin() && !((*pos ^ pos[-1]) & promoted)) rows.push_back(link(L"上移", Up, id));
    if (pos + 1 != entries.end() && !((*pos ^ pos[1]) & promoted)) rows.push_back(link(L"下移", Down, id));
    rows.push_back(link(L"返回列表", Back));
    return rows;
}

bool TrayOrganizer::start(HWND owner, const TrayButton* target)
{
    auto job = std::make_shared<Job>();
    job->ticket = generation;
    job->invoking = target != nullptr;
    if (busy.test_and_set()) return false;
    try {
        std::thread([job, owner, read = probe, selected = target ? std::optional(*target) : std::nullopt] {
            try {
                job->result = read(owner, job->cancelled, selected ? &*selected : nullptr);
            } catch (...) {
                job->result.clear();
            }
            job->done = true;
            busy.clear();
            DWORD pid{};
            if (!job->cancelled && GetWindowThreadProcessId(owner, &pid) &&
                pid == GetCurrentProcessId()) PostMessageW(owner, ready, job->ticket, 0);
        }).detach();
    } catch (...) {
        busy.clear();
        return false;
    }
    request = std::move(job);
    return true;
}

std::vector<Row> TrayOrganizer::complete(WPARAM ticket)
{
    if (!request || request->ticket != ticket || ticket != generation || !request->done) return {};
    if (request->invoking) {
        request.reset();
        return {};
    }
    buttons = std::move(request->result);
    request.reset();
    ++generation;
    if (buttons.empty() || buttons.size() > VG_TRAY_LIMIT) {
        buttons.clear();
        return {link(L"未读到托盘项 · 打开任务栏设置", Settings), link(L"返回 Vitra 快捷项", Manage)};
    }
    // Keep only identities and preferences between visits. A different
    // Explorer process or notification area cannot inherit an old action.
    std::vector<uint32_t> next;
    std::vector<TrayIdentity> keys;
    for (const auto& button : buttons) keys.push_back(button.key);
    for (const auto entry : order) {
        auto found = std::find(keys.begin(), keys.end(), previous[(entry & ~promoted) - 1]);
        if (found != keys.end()) next.push_back((entry & promoted) | uint32_t(found - keys.begin() + 1));
    }
    for (size_t i = 0; i < keys.size(); ++i)
        if (std::find(previous.begin(), previous.end(), keys[i]) == previous.end())
            next.push_back(promoted | uint32_t(i + 1));
    if (!arrange(next)) {
        buttons.clear();
        return {link(L"打开 Windows 任务栏设置", Settings), link(L"返回 Vitra 快捷项", Manage)};
    }
    previous = std::move(keys);
    order = std::move(next);
    system = true;
    if (!sessionOnly) preferences(false);
    return list();
}

std::vector<Row> TrayOrganizer::select(HWND owner, uint64_t command)
{
    if (!command) {
        cancel();
        return list();
    }
    if ((command >> 32) != generation) return {};
    ++generation; // Consume this menu's commands, including delayed replays.
    const uint32_t id = command & 0xffff;
    const auto op = uint32_t(command >> 16) & 0xffff;
    switch (op) {
    case Manage: case Waiting:
        cancel();
        return list();
    case Expand: return list(true);
    case Read:
        cancel();
        if (start(owner, nullptr)) return {link(L"正在读取托盘 · 取消", Waiting)};
        return {link(L"托盘忙 · 打开任务栏设置", Settings), link(L"返回 Vitra 快捷项", Manage)};
    case Settings:
        cancel();
        ShellExecuteW(owner, L"open", L"ms-settings:taskbar", nullptr, nullptr, SW_SHOWNORMAL);
        return {};
    case Details: return details(id);
    case Toggle: case Up: case Down:
        if (arrange(system ? order : shortcuts, id,
                    op == Toggle ? VG_TRAY_TOGGLE : op == Up ? VG_TRAY_UP : VG_TRAY_DOWN)) {
            const bool saved = preferences(true);
            if (system) sessionOnly = !saved;
            auto rows = list(system && op != Toggle);
            if (!saved) rows.push_back(link(L"部分更改仅本次有效 · 返回列表", Back));
            return rows;
        }
        return list();
    case Invoke:
        if (system && id && id <= buttons.size()) {
            start(owner, &buttons[id - 1]);
            buttons.clear();
            system = false;
        }
        return {};
    case Back: return list();
    default: return {};
    }
}

} // namespace vitra::dock
