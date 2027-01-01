// On-demand, read-only enumeration of Explorer's visible notification area.
// Never inspect the desktop tree, overflow flyout or other processes' controls.
#include "tray_organizer.h"
#include "reliability/tray_resolution.h"

#include <ole2.h>
#include <UIAutomation.h>
#include <dwmapi.h>
#include <wincrypt.h>
#include <wrl/client.h>
#include <algorithm>
#include <optional>
#include <cstring>
#include <string_view>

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

enum class Item { Usable, Skip, Stale, Failed };

Item failed(HRESULT hr)
{
    return hr == UIA_E_ELEMENTNOTAVAILABLE ? Item::Stale : Item::Failed;
}

Item inspect(Element* element, const TrayIdentity& area, TrayButton& button,
             ComPtr<IUIAutomationInvokePattern>& invoke)
{
    int pid{};
    BOOL enabled{}, offscreen{};
    RECT bounds{}, allowed{}, clipped{};
    CONTROLTYPEID kind{};
    HRESULT hr{};
    if (!element) return Item::Failed;
    if (FAILED(hr = element->get_CurrentProcessId(&pid))) return failed(hr);
    if (DWORD(pid) != area.pid) return Item::Skip;
    if (FAILED(hr = element->get_CurrentIsOffscreen(&offscreen))) return failed(hr);
    if (offscreen) return Item::Skip;
    if (FAILED(hr = element->get_CurrentControlType(&kind))) return failed(hr);
    if (kind != UIA_ButtonControlTypeId) return Item::Skip;
    if (FAILED(hr = element->get_CurrentIsEnabled(&enabled))) return failed(hr);
    if (!enabled) return Item::Skip;
    if (FAILED(hr = element->get_CurrentBoundingRectangle(&bounds))) return failed(hr);
    if (!GetWindowRect(area.area, &allowed)) return Item::Stale;
    if (!IntersectRect(&clipped, &bounds, &allowed) || !EqualRect(&clipped, &bounds) ||
        !MonitorFromRect(&bounds, MONITOR_DEFAULTTONULL)) return Item::Skip;
    hr = element->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(invoke.GetAddressOf()));
    if (hr == UIA_E_NOTSUPPORTED || hr == E_NOINTERFACE) return Item::Skip;
    if (FAILED(hr)) return failed(hr);
    if (!invoke) return Item::Skip;
    Runtime runtime;
    LONG lo{}, hi{};
    if (FAILED(hr = element->GetRuntimeId(&runtime.value))) return failed(hr);
    if (!runtime.value || SafeArrayGetDim(runtime.value) != 1 || SafeArrayGetElemsize(runtime.value) != sizeof(int) ||
        FAILED(SafeArrayGetLBound(runtime.value, 1, &lo)) || lo != 0 ||
        FAILED(SafeArrayGetUBound(runtime.value, 1, &hi)) || hi < 0 || hi >= 32) return Item::Stale;
    button.key = area;
    for (LONG i = 0; i <= hi; ++i) {
        int part{};
        if (FAILED(SafeArrayGetElement(runtime.value, &i, &part))) return Item::Failed;
        button.key.runtime.push_back(part);
    }
    // Read a name only after validating scope, visibility and invoke support.
    Name name;
    if (FAILED(hr = element->get_CurrentName(&name.value))) return failed(hr);
    const auto n = SysStringLen(name.value);
    if (!n || n > 128) return Item::Stale;
    for (const auto ch : std::wstring_view(name.value, n))
        if (ch < 0x20 || ch == 0x7f || (ch >= 0x2028 && ch <= 0x202e) ||
            (ch >= 0x2066 && ch <= 0x2069)) return Item::Stale;
    button.label.assign(name.value, n);
    button.preference = preferenceKey(element, button.label);
    return Item::Usable;
}
}

TrayResult queryExplorerTray(HWND owner, const std::atomic_bool& cancelled, const TrayButton* target)
{
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) return {};
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    const auto deadline = GetTickCount64() + (target ? 1600 : 3000);
    const auto valid = [&] {
        return !cancelled && GetTickCount64() < deadline && owned(owner, GetCurrentProcessId()) &&
               !IsIconic(owner);
    };
    const auto interrupted = [&] {
        return TrayResult{cancelled ? TrayStatus::Cancelled : TrayStatus::ReadFailed};
    };
    if (!valid()) return interrupted();
    const auto area = notificationArea();
    if (!area) return {target ? TrayStatus::Stale : TrayStatus::ReadFailed};
    if (target && tray_resolution::session(target->key) != tray_resolution::session(*area))
        return {TrayStatus::Stale};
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
        FAILED(array->get_Length(&count)) || count < 0 || count > VG_TRAY_LIMIT) return {};

    std::vector<TrayButton> result;
    ComPtr<Element> selected;
    for (int i = 0; i < count; ++i) {
        if (!valid()) return interrupted();
        ComPtr<Element> item;
        ComPtr<IUIAutomationInvokePattern> invoke;
        TrayButton button{*area};
        const auto hr = array->GetElement(i, &item);
        const auto state = FAILED(hr) ? failed(hr) : inspect(item.Get(), *area, button, invoke);
        if (state == Item::Skip) continue;
        if (state == Item::Failed) return {}; // Never authorize a partial scan.
        if (state == Item::Usable && target && button.matchesInvocation(*target)) selected = item;
        result.push_back(std::move(button));
    }
    if (notificationArea() != area) return {TrayStatus::Stale};
    if (!valid()) return interrupted();
    if (!target) return {result.empty() ? TrayStatus::Empty : TrayStatus::Ready, std::move(result)};
    const auto match = tray_resolution::Scan(result).resolve(*target, *area);
    if (match.status != TrayStatus::Ready) return {match.status};
    // Do not cache a COM pointer across menu visits or retry a failed Invoke.
    TrayButton fresh;
    ComPtr<IUIAutomationInvokePattern> invoke;
    if (!selected) return {TrayStatus::Stale};
    const auto state = inspect(selected.Get(), *area, fresh, invoke);
    if (state == Item::Failed) return {};
    if (state != Item::Usable || !fresh.matchesInvocation(*target) || notificationArea() != area)
        return {TrayStatus::Stale};
    if (!valid()) return interrupted();
    return {SUCCEEDED(invoke->Invoke()) ? TrayStatus::Invoked : TrayStatus::InvokeFailed};
}

std::vector<TrayButton> explorerTray(HWND owner, const std::atomic_bool& cancelled, const TrayButton* target)
{
    unsigned ambiguous{}, stale{};
    return tray_resolution::usable(queryExplorerTray(owner, cancelled, target), ambiguous, stale).items;
}

} // namespace vitra::dock
