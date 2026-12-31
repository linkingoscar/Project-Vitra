// Link-time replacement for monitor.cpp. This test host contains no WGC implementation.
#include "monitor.h"
#include "backdrop.h"
#include "desktop_prompt.h"
#include <cmath>

namespace vitra {

void observeMaterial(HWND input, float transparency)
{
    const auto ticks = UINT_PTR(std::lround(transparency * 1000.f)) + 1;
    SetPropW(input, L"TestMaterialTransparency", reinterpret_cast<HANDLE>(ticks));
}

bool dockPointer(HWND input, POINT& point)
{
    MONITORINFO monitor{sizeof(MONITORINFO)};
    if (!GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &monitor)) return false;
    const auto& work = monitor.rcWork;
    const bool edge = reinterpret_cast<UINT_PTR>(GetPropW(input, L"TestDockEdge")) == 1;
    point = {(work.left + work.right) / 2, edge ? work.bottom - 1 : (work.top + work.bottom) / 2};
    return true;
}

// A single atomic marker lets the controller wait for the new foreground
// snapshot after each click without sleeping or reading any window titles.
void observeDock(HWND input, uint64_t firstApp, uint32_t windows, bool active, uint64_t cycleToken)
{
    if (firstApp == 16) SetPropW(input, L"TestCyclePin", reinterpret_cast<HANDLE>(UINT_PTR(windows) + 1));
    else RemovePropW(input, L"TestCyclePin");
    if (firstApp == 16 && active && (windows == 2 || windows == 3) && cycleToken &&
        cycleToken <= (UINTPTR_MAX >> 8)) {
        SetPropW(input, L"TestCycleReady", reinterpret_cast<HANDLE>((cycleToken << 8) | windows));
    } else {
        RemovePropW(input, L"TestCycleReady");
    }
}

// Script two grants and then a denial. No OS consent prompts are automated.
bool confirmCapture(HWND input)
{
    static UINT_PTR count{};
    ++count;
    SetPropW(input, L"TestConsentRequests", reinterpret_cast<HANDLE>(count));
    return count <= 2;
}

// The test picker can nominate only this instance of the synthetic Dock.
// Never enumerate other programs or interact with system file/consent dialogs.
static std::wstring ownDock(HWND input)
{
    DWORD pid{};
    if (!GetWindowThreadProcessId(input, &pid) || pid != GetCurrentProcessId()) return {};
    wchar_t file[1024]{};
    const DWORD n = GetModuleFileNameW(nullptr, file, ARRAYSIZE(file));
    if (!n || n >= ARRAYSIZE(file)) return {};
    std::wstring path(file, n);
    for (auto& ch : path) if (ch == L'/') ch = L'\\';
    if (!path.ends_with(L"\\VitraDockSynthetic.exe")) return {};
    return path;
}

std::wstring pickProgram(HWND input)
{
    auto path = ownDock(input);
    if (!path.empty()) SetPropW(input, L"TestPicker", input);
    return path;
}

bool confirmPin(HWND input, const std::wstring& review)
{
    const auto path = ownDock(input);
    if (path.empty() || RemovePropW(input, L"TestPicker") != input ||
        review.find(L"\n程序　" + path + L"\n") == std::wstring::npos ||
        review.find(L"\n来源　") != std::wstring::npos || review.find(L"\n参数　") != std::wstring::npos)
        return false;
    return SetPropW(input, L"TestPinConfirmed", input) != FALSE;
}

struct MonitorCapture::State {
    winrt::handle ready;
    winrt::com_ptr<ID3D11Texture2D> texture;
    bool delivered{}, lose{}, closed{};
};

MonitorCapture::MonitorCapture(const atrium::Gpu& gpu, HMONITOR, int width, int height, HANDLE)
    : state(std::make_unique<State>())
{
    static int sessions = 0; // The second consent exercises an asynchronous Closed event.
    state->lose = ++sessions == 2;
    auto pixels = makeBackdrop(width, height, 1);
    const D3D11_TEXTURE2D_DESC desc{UINT(width), UINT(height), 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM,
                                    {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE};
    const D3D11_SUBRESOURCE_DATA data{pixels.data(), UINT(width) * 4, 0};
    winrt::check_hresult(gpu.device->CreateTexture2D(&desc, &data, state->texture.put()));
    state->ready.attach(CreateWaitableTimerW(nullptr, FALSE, nullptr));
    winrt::check_bool(state->ready.get());
    LARGE_INTEGER due{};
    due.QuadPart = -1;
    winrt::check_bool(SetWaitableTimer(event(), &due, 0, nullptr, nullptr, FALSE));
}

MonitorCapture::~MonitorCapture() = default;
HANDLE MonitorCapture::event() const noexcept { return state->ready.get(); }
bool MonitorCapture::lost() const noexcept { return state->closed; }

bool MonitorCapture::take(const Consumer& consume)
{
    if (state->delivered) {
        state->closed = true;
        throw winrt::hresult_error(DXGI_ERROR_ACCESS_LOST);
    }
    consume(state->texture.get(), {});
    state->texture = nullptr;
    state->delivered = true;
    if (state->lose) {
        LARGE_INTEGER due{};
        due.QuadPart = -10000000; // One second from the first borrow.
        winrt::check_bool(SetWaitableTimer(event(), &due, 0, nullptr, nullptr, FALSE));
    }
    return true;
}

} // namespace vitra
