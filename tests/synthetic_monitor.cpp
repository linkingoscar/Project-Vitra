// Link-time replacement for monitor.cpp. This test host contains no WGC implementation.
#include "monitor.h"
#include "backdrop.h"
#include "desktop_prompt.h"
#include "synthetic_display_probe.h"
#include "e13/s/programs_fixture.h"
#include "material_editor.h"
#include "perf_observer.h"
#include "theme.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <vector>

// Linked instead of the production prompt. No Windows consent UI is driven.
static bool recovering{};
extern "C" uint32_t __cdecl vg_confirm_recovery(uint32_t dock)
{
    recovering = dock <= 1;
    return recovering;
}

namespace vitra {
void observeActivation(HWND input, ActivationResult result)
{
    if (result == ActivationResult::Ready || result == ActivationResult::Received) {
        SetPropW(input, L"TestActivationStage", reinterpret_cast<HANDLE>(UINT_PTR(result)));
        return;
    }
    const auto count = UINT_PTR(GetPropW(input, L"TestActivationCount"));
    SetPropW(input, L"TestActivationResult", reinterpret_cast<HANDLE>(UINT_PTR(result)));
    SetPropW(input, L"TestActivationStage", reinterpret_cast<HANDLE>(UINT_PTR(result)));
    SetPropW(input, L"TestActivationCount", reinterpret_cast<HANDLE>(count + 1));
}

dock::Tray::Notify scriptedTray()
{
    // Synthetic hosts never call Explorer, even outside a tray-specific
    // scenario. A failed negotiation leaves the previous receipt unchanged.
    return [](DWORD operation, NOTIFYICONDATAW& info) -> bool {
        if (operation == NIM_SETVERSION) {
            if (GetPropW(info.hWnd, L"TestI91RejectTrayVersion")) return false;
            const auto count = UINT_PTR(GetPropW(info.hWnd, L"TestTrayVersion"));
            return info.uVersion == NOTIFYICON_VERSION_4 &&
                   SetPropW(info.hWnd, L"TestTrayVersion", reinterpret_cast<HANDLE>(count + 1));
        }
        return operation == NIM_ADD || operation == NIM_MODIFY || operation == NIM_DELETE;
    };
}

std::vector<std::wstring> scriptedPrograms()
{
    wchar_t root[MAX_PATH]{}, path[MAX_PATH]{};
    const auto n = GetEnvironmentVariableW(L"LOCALAPPDATA", root, ARRAYSIZE(root));
    const auto m = GetEnvironmentVariableW(L"VITRA_TEST_PROGRAMS", path, ARRAYSIZE(path));
    if (!n || n >= ARRAYSIZE(root) || !m || m >= ARRAYSIZE(path)) return {};
    const std::wstring dir(root);
    const auto name = dir.substr(dir.find_last_of(L"\\/") + 1);
    if (dir + L"\\Programs" != path) return {};
    if (name.starts_with(L"VitraRepair-")) return dock_fixture::PrivatePrograms::roots(path).paths;
    if (name.starts_with(L"VitraGrid-")) return {path};
    return {};
}

static HWND pairPanel{};
void scriptedDisplayPanel(HWND input) { pairPanel = input; }

static std::vector<dock::Screen> displayPair()
{
    // Each child renders on the runner's real work area. Only the remote
    // route has synthetic coordinates and is never passed to the compositor.
    const auto local = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(local, &info)) return {};
    const bool child = dock::displayKey() != 0;
    std::vector<dock::Screen> screens;
    for (UINT i = 0; i < 2; ++i) {
        if (i && !child && pairPanel && GetPropW(pairPanel, L"TestSatelliteOffline")) break;
        const uint64_t key = 0x6101 + i;
        const bool own = child == (i != 0);
        auto monitor = info.rcMonitor, work = info.rcWork;
        if (!own) {
            const auto dx = (child ? -1 : 1) * (monitor.right - monitor.left);
            OffsetRect(&monitor, dx, 0);
            OffsetRect(&work, dx, 0);
        }
        screens.push_back({own ? local : reinterpret_cast<HMONITOR>(key), key, !i,
                           i ? L"Fixture B" : L"Fixture A", monitor, work, 96,
                           {{{42, 0}, 1 + i, key, 100 + i}}});
    }
    return screens;
}

int desktopRuntime()
{
    wchar_t value[2]{};
    return GetEnvironmentVariableW(L"VITRA_TEST_DESKTOP", value, 2) == 1 && value[0] == L'1';
}

dock::Displays::Screens scriptedDisplays()
{
    wchar_t value[2]{};
    const bool pair = GetEnvironmentVariableW(L"VITRA_TEST_DISPLAY_PAIR", value, 2) == 1 && value[0] == '1';
    if (!pair && !GetEnvironmentVariableW(L"VITRA_GUARD_TEMP", nullptr, 0)) return nullptr;
    wchar_t root[MAX_PATH]{};
    const auto n = GetEnvironmentVariableW(L"LOCALAPPDATA", root, ARRAYSIZE(root));
    if (!n || n >= ARRAYSIZE(root)) return nullptr;
    const std::filesystem::path dir(root);
    if (dir.parent_path() != std::filesystem::current_path()) return nullptr;
    const auto& name = dir.filename().wstring();
    if (pair && (name.starts_with(L"cycle-") ||
                 (name.starts_with(L"VitraInstance-") && name.ends_with(L"-Tree") &&
                  GetEnvironmentVariableW(L"VITRA_GUARD_TEMP", nullptr, 0)))) return displayPair;
    if (pair || !dir.filename().native().starts_with(L"VitraInstance-")) return nullptr;
    return [] {
        auto screens = displayPair();
        if (screens.size() == 2) screens.pop_back();
        return screens;
    };
}

static std::atomic<HWND> scriptedPanel{};
bool scriptedFullscreen(HWND input) { return GetPropW(input, L"TestFullscreen") != nullptr; }
bool scriptedMaximized(HWND input) { return GetPropW(input, L"TestMaximized") != nullptr; }

// The desktop and other processes are never used as image sources. Render
// the editor's own controls on its UI thread, keeping WDA exclusion active.
static void printEditor(HWND input, bool dockPage)
{
    HWND editor{};
    while ((editor = FindWindowExW(nullptr, editor, MaterialEditor::className, nullptr))) {
        if (GetWindowThreadProcessId(editor, nullptr) == GetCurrentThreadId() &&
            GetWindow(editor, GW_OWNER) == input && IsWindowVisible(editor)) break;
    }
    RECT r{};
    if (!editor || !GetClientRect(editor, &r) || r.right <= 0 || r.bottom <= 0 ||
        r.right > 4096 || r.bottom > 4096) return;
    BITMAPINFO info{};
    auto& header = info.bmiHeader;
    header = {sizeof(header), r.right, -r.bottom, 1, 32, BI_RGB, DWORD(r.right * r.bottom * 4)};
    std::vector<uint32_t> pixels(header.biSizeImage / 4);
    HDC dc = CreateCompatibleDC(nullptr);
    void* bits{};
    auto bitmap = dc ? CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    auto previous = bitmap ? SelectObject(dc, bitmap) : nullptr;
    if (previous && bits) {
        FillRect(dc, &r, GetSysColorBrush(COLOR_BTNFACE));
        SendMessageW(editor, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(dc),
                     PRF_CLIENT | PRF_CHILDREN | PRF_ERASEBKGND);
        GdiFlush();
        std::copy_n(static_cast<const uint32_t*>(bits), pixels.size(), pixels.begin());
        for (auto& pixel : pixels) pixel |= 0xff000000u;
    }
    if (previous) SelectObject(dc, previous);
    if (bitmap) DeleteObject(bitmap);
    if (dc) DeleteDC(dc);
    if (std::all_of(pixels.begin(), pixels.end(), [&](auto p) { return p == pixels.front(); })) return;
    wchar_t directory[1024]{};
    auto length = GetEnvironmentVariableW(L"LOCALAPPDATA", directory, ARRAYSIZE(directory));
    if (!length || length >= ARRAYSIZE(directory)) return;
    const auto path = std::wstring(directory) + (dockPage ? L"\\dock-settings.bmp" : L"\\editor.bmp");
    const auto file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    BITMAPFILEHEADER bmp{};
    bmp.bfType = 0x4d42;
    bmp.bfOffBits = sizeof(bmp) + sizeof(header);
    bmp.bfSize = bmp.bfOffBits + header.biSizeImage;
    DWORD written{};
    WriteFile(file, &bmp, sizeof(bmp), &written, nullptr);
    WriteFile(file, &header, sizeof(header), &written, nullptr);
    WriteFile(file, pixels.data(), header.biSizeImage, &written, nullptr);
    CloseHandle(file);
}

void observeMaterial(HWND input, float transparency)
{
    const auto ticks = UINT_PTR(std::lround(transparency * 1000.f)) + 1;
    if (reinterpret_cast<UINT_PTR>(GetPropW(input, L"TestPrintEditor")) == ticks) {
        RemovePropW(input, L"TestPrintEditor");
        printEditor(input, false);
    }
    SetPropW(input, L"TestMaterialTransparency", reinterpret_cast<HANDLE>(ticks));
}

void observeStyle(HWND input, uint32_t iconDip)
{
    if (recovering) SetPropW(input, L"TestRecovery", input);
    SetPropW(input, L"TestTheme", reinterpret_cast<HANDLE>(UINT_PTR(theme::mode()) + 1));
    const auto ticks = UINT_PTR(iconDip) + 1;
    if (reinterpret_cast<UINT_PTR>(GetPropW(input, L"TestPrintDockSettings")) == ticks) {
        RemovePropW(input, L"TestPrintDockSettings");
        printEditor(input, true);
    }
    SetPropW(input, L"TestDockIconSize", reinterpret_cast<HANDLE>(ticks));
}

void observeSavedVisibility(HWND input, uint32_t mode)
{
    SetPropW(input, L"TestSavedVisibility", reinterpret_cast<HANDLE>(UINT_PTR(mode) + 1));
}

bool dockPointer(HWND input, POINT& point)
{
    MONITORINFO monitor{sizeof(MONITORINFO)};
    if (!GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &monitor)) return false;
    const auto& work = monitor.rcWork;
    const auto edge = reinterpret_cast<UINT_PTR>(GetPropW(input, L"TestDockEdge"));
    if (edge == 5) return false;
    point = {(work.left + work.right) / 2, (work.top + work.bottom) / 2};
    if (edge == 1) point.y = work.bottom - 1;
    if (edge == 2) point.y = work.top;
    if (edge == 3) point.x = work.left;
    if (edge == 4) point.x = work.right - 1;
    return true;
}

void observeBinding(HWND input, BindingOutcome outcome)
{
    if (GetPropW(input, L"TestBindingTrace"))
        SetPropW(input, outcome <= BindingOutcome::Failed ? L"TestBindingOutcome" : L"TestBindingStep",
                 reinterpret_cast<HANDLE>(UINT_PTR(outcome)));
}

// Only synthetic, opt-in diagnostics. Never export a title, PID or HWND.
void observePreview(HWND input, PreviewStep step, INT_PTR value)
{
    if (!GetPropW(input, L"TestPreviewTrace")) return;
    constexpr const wchar_t* names[] = {L"TestPreviewBehavior", L"TestPreviewHit", L"TestPreviewArm",
        L"TestPreviewLeave", L"TestPreviewCancel", L"TestPreviewTimer", L"TestPreviewScan",
        L"TestPreviewSnapshot", L"TestPreviewShown"};
    // -1 is a legitimate miss. Reserve zero for unobserved steps.
    SetPropW(input, names[size_t(step)], reinterpret_cast<HANDLE>(value + 2));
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
CaptureGrant confirmCapture(HWND input)
{
    static UINT_PTR count{};
    ++count;
    SetPropW(input, L"TestConsentRequests", reinterpret_cast<HANDLE>(count));
    wchar_t mode[2]{};
    if (GetEnvironmentVariableW(L"VITRA_SYNTHETIC_RECOVERY", mode, 2) == 1 && mode[0] == '1') {
        scriptedPanel = input;
        if (GetEnvironmentVariableW(L"VITRA_TEST_ALLOW_REVEAL", mode, 2) == 1) {
            if (mode[0] == '1') return CaptureGrant::Reveal;
            if (mode[0] == '2') return CaptureGrant::Session;
        }
        return CaptureGrant::Once;
    }
    return count <= 2 ? CaptureGrant::Once : CaptureGrant::Denied;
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

// Only dock.window opts in. Refuse arbitrary picker paths and reject a
// confirmation that did not originate from this synthetic instance.
static std::wstring fixtureIcon(HWND input)
{
    wchar_t mode[2]{}, root[1024]{};
    if (ownDock(input).empty() ||
        GetEnvironmentVariableW(L"VITRA_TEST_ICON_FIXTURE", mode, ARRAYSIZE(mode)) != 1 ||
        mode[0] != L'1') return {};
    const auto length = GetEnvironmentVariableW(L"LOCALAPPDATA", root, ARRAYSIZE(root));
    if (!length || length >= ARRAYSIZE(root)) return {};
    const std::wstring profile(root, length);
    if (profile.find(L"\\dock-test-") == std::wstring::npos || !profile.ends_with(L"-synthetic")) return {};
    return profile + L"\\fixture.png";
}

bool confirmIcon(HWND input, HICON icon, const std::wstring& label, const std::wstring& path)
{
    if (!icon || path.empty() || path != fixtureIcon(input) || label != L"文件资源管理器" ||
        RemovePropW(input, L"TestIconPicker") != input) return false;
    const auto choice = RemovePropW(input, L"TestIconChoice");
    if (!choice || !SetPropW(input, L"TestIconReviewed", choice)) return false;
    return reinterpret_cast<UINT_PTR>(choice) == 2;
}

std::wstring pickProgram(HWND input, bool icon)
{
    if (icon) {
        auto file = fixtureIcon(input);
        if (file.empty() || !GetPropW(input, L"TestIconChoice") ||
            !SetPropW(input, L"TestIconPicker", input)) return {};
        return file;
    }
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
    bool delivered{}, lose{}, closed{}, staticEdge{};
};

MonitorCapture::MonitorCapture(const atrium::Gpu& gpu, HMONITOR, int width, int height, HANDLE)
    : state(std::make_unique<State>())
{
    static int sessions = 0; // The second consent exercises an asynchronous Closed event.
    state->lose = ++sessions == 2 && !scriptedPanel.load();
    const auto panel = scriptedPanel.load();
    wchar_t mode[2]{};
    state->staticEdge = panel && GetEnvironmentVariableW(L"VITRA_TEST_STATIC_EDGE", mode, 2) == 1 && mode[0] == '1';
    state->ready.attach(CreateWaitableTimerW(nullptr, FALSE, nullptr));
    winrt::check_bool(state->ready.get());
    if (state->staticEdge) {
        SetPropW(panel, L"TestStaticSources", reinterpret_cast<HANDLE>(UINT_PTR(sessions)));
        // A valid, silent event lets the actual worker exercise its deadline.
        if (GetPropW(panel, L"TestSuppressSeed")) return;
    }
    auto pixels = makeBackdrop(width, height, 1);
    const D3D11_TEXTURE2D_DESC desc{UINT(width), UINT(height), 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM,
                                    {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE};
    const D3D11_SUBRESOURCE_DATA data{pixels.data(), UINT(width) * 4, 0};
    winrt::check_hresult(gpu.device->CreateTexture2D(&desc, &data, state->texture.put()));
    LARGE_INTEGER due{};
    due.QuadPart = -1;
    winrt::check_bool(SetWaitableTimer(event(), &due, panel && !state->staticEdge ? 40 : 0, nullptr, nullptr, FALSE));
}

MonitorCapture::~MonitorCapture()
{
    // This implementation is linked only into the synthetic hosts. Keep a
    // real worker alive at teardown so hiding and release can be observed
    // separately. A failed test must not leave the worker blocked forever.
    const auto panel = scriptedPanel.load();
    if (!panel || !GetPropW(panel, L"TestHoldRetirement")) return;
    SetPropW(panel, L"TestRetiring", panel);
    const auto until = GetTickCount64() + 6500;
    while (GetPropW(panel, L"TestHoldRetirement") && GetTickCount64() < until) Sleep(10);
    RemovePropW(panel, L"TestRetiring");
}
HANDLE MonitorCapture::event() const noexcept { return state->ready.get(); }
bool MonitorCapture::lost() const noexcept { return state->closed; }

bool MonitorCapture::take(const Consumer& consume)
{
    if (const auto panel = scriptedPanel.load()) {
        if (state->staticEdge && (state->delivered || !state->texture))
            throw winrt::hresult_error(E_UNEXPECTED);
        if (RemovePropW(panel, L"TestDeviceRemoved"))
            throw winrt::hresult_error(DXGI_ERROR_DEVICE_REMOVED);
        static std::atomic<UINT_PTR> reads{};
        SetPropW(panel, L"TestFrameReads", reinterpret_cast<HANDLE>(++reads));
        consume(state->texture.get(), {});
        if (state->staticEdge) {
            state->texture = nullptr;
            state->delivered = true;
        }
        return true;
    }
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
