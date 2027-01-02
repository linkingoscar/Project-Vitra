// Adapted from Atrium Desktop 8fda9ca, native/core/app_runtime.cpp
// (AddTrayIcon, RemoveTrayIcon), app_handlers.cpp (HandleTrayCallback,
// HandleTaskbarCreated) and shell/game_pause.h (TryRegisterTrayIcon).
// MIT, see third-party/atrium-dock/LICENSE.
// Copyright (c) 2026 wynter-yaxley and Atrium Desktop contributors
#include "tray.h"

#include <windowsx.h>
#include <algorithm>
#include <cwchar>

namespace vitra::dock {
namespace {
bool shellNotify(DWORD operation, NOTIFYICONDATAW& data)
{
    return Shell_NotifyIconW(operation, &data) != FALSE;
}
} // namespace

Tray::Tray(Notify send) : notify(send ? send : shellNotify) {}

NOTIFYICONDATAW Tray::data() const
{
    NOTIFYICONDATAW info{sizeof(info)};
    info.hWnd = window;
    info.uID = id;
    info.uFlags = NIF_TIP | NIF_SHOWTIP;
    const auto* state = mode == Mode::Presentation ? L"演示模式 · 纯色" : mode == Mode::Solid ? L"纯色" :
                        mode == Mode::Frost ? L"磨砂玻璃" : L"清透玻璃";
    swprintf_s(info.szTip, L"Vitra Dock · %.95ls\n左键聚焦，右键打开菜单", group.empty() ? state : group.c_str());
    return info;
}

void Tray::start(HWND owner)
{
    stop();
    if (!owner) return;
    window = owner;
    retryMs = 1000;
    install();
}

void Tray::cancel()
{
    if (waiting) KillTimer(window, retryTimer);
    waiting = false;
}

void Tray::schedule()
{
    if (waiting || !window) return;
    waiting = SetTimer(window, retryTimer, retryMs, nullptr) != 0;
    retryMs = std::min(30000u, retryMs * 2);
}

void Tray::install()
{
    registered = version4 = false;
    auto info = data();
    info.uFlags |= NIF_ICON | NIF_MESSAGE;
    info.uCallbackMessage = callback;
    const auto icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101),
        IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    info.hIcon = icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
    // A duplicated TaskbarCreated or a lost response can leave an existing
    // icon with this HWND/id pair. Recover it without deleting anything else.
    const bool added = notify(NIM_ADD, info) || notify(NIM_MODIFY, info);
    if (icon) DestroyIcon(icon);
    if (!added) {
        schedule();
        return;
    }
    owned = registered = true;
    info.uFlags = 0;
    info.hIcon = nullptr;
    info.uVersion = NOTIFYICON_VERSION_4;
    version4 = notify(NIM_SETVERSION, info);
    if (!version4) {
        schedule();
        return;
    }
    cancel();
    retryMs = 1000;
}

void Tray::update()
{
    if (!window || waiting) return;
    auto info = data();
    if (registered && notify(NIM_MODIFY, info)) return;
    // Revocation is immediate, including when SetTimer itself fails.
    registered = version4 = false;
    schedule();
}

void Tray::status(bool live, bool frost, bool presenting)
{
    const auto next = presenting ? Mode::Presentation : !live ? Mode::Solid : frost ? Mode::Frost : Mode::Clear;
    if (mode == next) return;
    mode = next;
    update();
}

void Tray::groupStatus(const std::wstring& text)
{
    if (text == group) return;
    group = text;
    update();
}

void Tray::stop()
{
    if (!window) return;
    cancel();
    auto info = data();
    window = nullptr;
    registered = version4 = false;
    if (owned) notify(NIM_DELETE, info);
    owned = false;
}

POINT Tray::menuPoint(WPARAM w) const
{
    if (version4) {
        const POINT point{GET_X_LPARAM(w), GET_Y_LPARAM(w)};
        if (point.x != -1 || point.y != -1) return point;
        // A keyboard context menu may have no pointer location.
        NOTIFYICONIDENTIFIER key{sizeof(key)};
        key.hWnd = window;
        key.uID = id;
        RECT rect{};
        if (SUCCEEDED(Shell_NotifyIconGetRect(&key, &rect)) && !IsRectEmpty(&rect))
            return {(rect.left + rect.right) / 2, rect.top};
    }
    POINT cursor{};
    GetCursorPos(&cursor);
    return cursor;
}

bool Tray::isShellRestart(UINT msg)
{
    if (msg < 0xc000) return false;
    static const auto recreated = RegisterWindowMessageW(L"TaskbarCreated");
    return recreated && msg == recreated;
}

std::optional<Tray::Event> Tray::handle(UINT msg, WPARAM w, LPARAM l)
{
    if (!window) return {};
    if (isShellRestart(msg)) {
        owned = false;
        install();
        return Event{};
    }
    if (msg == WM_TIMER && w == retryTimer) {
        if (waiting) {
            cancel();
            install();
        }
        return Event{};
    }
    if (msg != callback) return {};
    if (!registered || (version4 ? HIWORD(l) != id : w != id || HIWORD(l))) return Event{};

    // In v4 an ordinary mouse-up is followed by NIN_SELECT or WM_CONTEXTMENU.
    // Accept only the terminal notification so a click opens exactly one menu.
    const UINT code = LOWORD(l);
    if (version4 ? code == NIN_SELECT || code == NIN_KEYSELECT : code == WM_LBUTTONUP)
        return Event{Action::Focus};
    if (version4 ? code == WM_CONTEXTMENU : code == WM_RBUTTONUP)
        return Event{Action::Menu, menuPoint(w)};
    return Event{};
}

} // namespace vitra::dock
