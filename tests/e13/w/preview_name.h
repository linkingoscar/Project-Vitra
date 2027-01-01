#pragma once

#include <windows.h>
#include <oleacc.h>
#include <wrl/client.h>
#include <string_view>

namespace dock_fixture {

// Only inspect the fixture or its synthetic Dock. Never log window captions.
inline bool previewName(HWND owner, HWND popup, DWORD process, std::wstring_view title,
                        std::wstring_view position, std::wstring_view status = {})
{
    DWORD ownerPid{}, popupPid{};
    if (!process || !GetWindowThreadProcessId(owner, &ownerPid) || ownerPid != process ||
        !GetWindowThreadProcessId(popup, &popupPid) || popupPid != process ||
        GetWindow(popup, GW_OWNER) != owner) return false;

    // The top-level name must remain public, even for a cross-process popup.
    wchar_t name[96]{};
    DWORD_PTR length{};
    if (!SendMessageTimeoutW(popup, WM_GETTEXT, ARRAYSIZE(name), reinterpret_cast<LPARAM>(name),
                             SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT, 500, &length) || !length) return false;
    const std::wstring_view top(name);
    if (top.find(title) != top.npos || top.find(position) == top.npos || top.find(status) == top.npos)
        return false;

    Microsoft::WRL::ComPtr<IAccessible> client;
    if (FAILED(AccessibleObjectFromWindow(popup, DWORD(OBJID_CLIENT), IID_PPV_ARGS(client.GetAddressOf()))) ||
        !client) return false;
    VARIANT self{};
    self.vt = VT_I4;
    self.lVal = CHILDID_SELF;
    BSTR label{};
    const auto result = client->get_accName(self, &label);
    constexpr std::wstring_view separator = L" · ";
    const std::wstring_view full = label ? std::wstring_view(label, SysStringLen(label)) : std::wstring_view{};
    const bool match = SUCCEEDED(result) && full.starts_with(title) &&
                       full.substr(title.size()).starts_with(separator) &&
                       full.substr(title.size() + separator.size()) == top;
    SysFreeString(label);
    return match;
}

} // namespace dock_fixture
