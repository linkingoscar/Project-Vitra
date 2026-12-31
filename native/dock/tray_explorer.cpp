// On-demand, read-only enumeration of Explorer's visible notification area.
// Never inspect the desktop tree, overflow flyout or other processes' controls.
#include "tray_organizer.h"

#include <ole2.h>
#include <UIAutomation.h>
#include <dwmapi.h>
#include <wincrypt.h>
#include <wrl/client.h>
#include <algorithm>
#include <optional>
#include <cstring>

#pragma comment(lib, "crypt32.lib")

namespace vitra::dock {
namespace {
using Microsoft::WRL::ComPtr;
using Element = IUIAutomationElement;

bool owned(HWND hwnd, DWORD pid)
{
    DWORD actual{};
    return hwnd && IsWindowVisible(hwnd) && GetWindowThreadProcessId(hwnd, &actual) && actual == pid;
}

// A window class alone is not evidence of ownership. Require both Explorer's
// shell window and the real Windows image, and bind to the process lifetime.
std::optional<TrayIdentity> notificationArea()
{
    DWORD pid{};
    if (!GetWindowThreadProcessId(GetShellWindow(), &pid) || !pid) return {};
    const auto taskbar = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!owned(taskbar, pid)) return {};
    const auto area = FindWindowExW(taskbar, nullptr, L"TrayNotifyWnd", nullptr);
    if (!owned(area, pid)) return {};
    DWORD cloak{};
    if (FAILED(DwmGetWindowAttribute(taskbar, DWMWA_CLOAKED, &cloak, sizeof(cloak))) || cloak) return {};
    wchar_t system[MAX_PATH]{}, path[MAX_PATH]{};
    const UINT n = GetWindowsDirectoryW(system, ARRAYSIZE(system));
    if (!n || n >= ARRAYSIZE(system)) return {};
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    FILETIME started{}, exit{}, kernel{}, user{};
    DWORD count = ARRAYSIZE(path);
    const bool read = QueryFullProcessImageNameW(process, 0, path, &count) &&
                      GetProcessTimes(process, &started, &exit, &kernel, &user);
    CloseHandle(process);
    if (!read || CompareStringOrdinal(path, -1, (std::wstring(system) + L"\\explorer.exe").c_str(), -1,
                                      TRUE) != CSTR_EQUAL) return {};
    return TrayIdentity{area, pid, (uint64_t(started.dwHighDateTime) << 32) | started.dwLowDateTime};
}

bool explorerElement(Element* element, DWORD pid)
{
    int actual{};
    BOOL offscreen{};
    return element && SUCCEEDED(element->get_CurrentProcessId(&actual)) && DWORD(actual) == pid &&
           SUCCEEDED(element->get_CurrentIsOffscreen(&offscreen)) && !offscreen;
}

struct Runtime {
    SAFEARRAY* value{};
    ~Runtime() { if (value) SafeArrayDestroy(value); }
};

struct Name {
    BSTR value{};
    ~Name() { SysFreeString(value); }
};

// Explorer supplies no stable process ID for a notification button. Prefer an
// actual GUID, never an arbitrary UIA runtime number. If none is available,
// match only an unchanged caption. No readable names leave the native menu.
uint64_t preferenceKey(Element* element, const std::wstring& label)
{
    Name automation;
    GUID id{};
    const bool guid = SUCCEEDED(element->get_CurrentAutomationId(&automation.value)) &&
                      SysStringLen(automation.value) == 38 &&
                      SUCCEEDED(CLSIDFromString(automation.value, &id)) && !IsEqualGUID(id, GUID_NULL);
    const auto* input = guid ? reinterpret_cast<const BYTE*>(&id)
                             : reinterpret_cast<const BYTE*>(label.data());
    const auto length = DWORD(guid ? sizeof(id) : label.size() * sizeof(wchar_t));
    BYTE digest[32]{};
    DWORD size = sizeof(digest);
    if (!CryptHashCertificate2(L"SHA256", 0, nullptr, input, length, digest, &size) ||
        size != sizeof(digest)) return 0;
    uint64_t key{};
    std::memcpy(&key, digest, sizeof(key));
    return key;
}

bool inspect(Element* element, const TrayIdentity& area, TrayButton& button,
             ComPtr<IUIAutomationInvokePattern>& invoke)
{
    BOOL enabled{};
    RECT bounds{}, allowed{}, clipped{};
    CONTROLTYPEID kind{};
    if (!explorerElement(element, area.pid) || FAILED(element->get_CurrentControlType(&kind)) ||
        kind != UIA_ButtonControlTypeId || FAILED(element->get_CurrentIsEnabled(&enabled)) || !enabled ||
        FAILED(element->get_CurrentBoundingRectangle(&bounds)) || !GetWindowRect(area.area, &allowed) ||
        !IntersectRect(&clipped, &bounds, &allowed) || !EqualRect(&clipped, &bounds) ||
        !MonitorFromRect(&bounds, MONITOR_DEFAULTTONULL) ||
        FAILED(element->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(invoke.GetAddressOf()))) ||
        !invoke) return false;
    Runtime runtime;
    LONG lo{}, hi{};
    if (FAILED(element->GetRuntimeId(&runtime.value)) || !runtime.value ||
        SafeArrayGetDim(runtime.value) != 1 || SafeArrayGetElemsize(runtime.value) != sizeof(int) ||
        FAILED(SafeArrayGetLBound(runtime.value, 1, &lo)) || lo != 0 ||
        FAILED(SafeArrayGetUBound(runtime.value, 1, &hi)) || hi < 0 || hi >= 32) return false;
    button.key = area;
    for (LONG i = 0; i <= hi; ++i) {
        int part{};
        if (FAILED(SafeArrayGetElement(runtime.value, &i, &part))) return false;
        button.key.runtime.push_back(part);
    }
    // Read a name only after validating scope, visibility and invoke support.
    Name name;
    if (FAILED(element->get_CurrentName(&name.value))) return false;
    const auto n = SysStringLen(name.value);
    if (!n || n > 128) return false;
    button.label.assign(name.value, n);
    for (const auto ch : button.label)
        if (ch < 0x20 || ch == 0x7f || (ch >= 0x2028 && ch <= 0x202e) ||
            (ch >= 0x2066 && ch <= 0x2069)) return false;
    button.preference = preferenceKey(element, button.label);
    return true;
}
}

std::vector<TrayButton> explorerTray(HWND owner, const std::atomic_bool& cancelled, const TrayButton* target)
{
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return {};
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    const auto deadline = GetTickCount64() + (target ? 1600 : 3000);
    const auto valid = [&] {
        return !cancelled && GetTickCount64() < deadline && owned(owner, GetCurrentProcessId()) &&
               !IsIconic(owner);
    };
    if (!valid()) return {};
    const auto area = notificationArea();
    if (!area || (target && (target->key.area != area->area || target->key.pid != area->pid ||
                             target->key.started != area->started))) return {};
    ComPtr<IUIAutomation2> automation;
    ComPtr<Element> root;
    ComPtr<IUIAutomationCondition> buttons;
    ComPtr<IUIAutomationElementArray> array;
    VARIANT type{};
    type.vt = VT_I4;
    type.lVal = UIA_ButtonControlTypeId;
    int count{};
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(automation.GetAddressOf()))) ||
        FAILED(automation->put_ConnectionTimeout(500)) || FAILED(automation->put_TransactionTimeout(500)) ||
        FAILED(automation->ElementFromHandle(area->area, &root)) || !explorerElement(root.Get(), area->pid) ||
        FAILED(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, type, &buttons)) || !buttons ||
        !valid() || FAILED(root->FindAll(TreeScope_Descendants, buttons.Get(), &array)) || !array ||
        FAILED(array->get_Length(&count)) || count < 1 || count > VG_TRAY_LIMIT) return {};

    std::vector<TrayButton> result;
    ComPtr<Element> selected;
    for (int i = 0; i < count && valid(); ++i) {
        ComPtr<Element> item;
        ComPtr<IUIAutomationInvokePattern> invoke;
        TrayButton button;
        if (FAILED(array->GetElement(i, &item)) || !inspect(item.Get(), *area, button, invoke)) continue;
        if (std::any_of(result.begin(), result.end(), [&](const auto& b) { return b.key == button.key; }))
            return {}; // Ambiguous runtime identity.
        if (target && button == *target) selected = item;
        result.push_back(std::move(button));
    }
    if (!valid() || notificationArea() != area) return {};
    if (!target) return result;
    // Do not cache a COM pointer across menu visits or retry a failed Invoke.
    TrayButton fresh;
    ComPtr<IUIAutomationInvokePattern> invoke;
    if (selected && inspect(selected.Get(), *area, fresh, invoke) && fresh == *target &&
        notificationArea() == area && valid()) invoke->Invoke();
    return {};
}

} // namespace vitra::dock
