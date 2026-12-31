// Windows process-level benchmark. Use only the sibling, link-time synthetic
// Dock. No desktop pixels, cursor movement, key injection or launcher clicks.
#include <windows.h>
#include <dxgi.h>
#include <psapi.h>
#include <winver.h>
#include "zen_metrics.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

void require(bool ok, const char* reason)
{
    if (!ok) throw std::runtime_error(reason);
}

DWORD environment()
{
    wchar_t system[MAX_PATH]{};
    const auto len = GetSystemDirectoryW(system, MAX_PATH);
    require(len && len < MAX_PATH, "system directory unavailable");
    const auto kernel = fs::path(system) / L"kernel32.dll";
    DWORD unused{};
    std::vector<BYTE> version(GetFileVersionInfoSizeW(kernel.c_str(), &unused));
    void* info{};
    UINT size{};
    require(!version.empty() && GetFileVersionInfoW(kernel.c_str(), 0, DWORD(version.size()), version.data()) &&
            VerQueryValueW(version.data(), L"\\", &info, &size) && size >= sizeof(VS_FIXEDFILEINFO),
            "Windows version unavailable");
    const auto& file = *static_cast<VS_FIXEDFILEINFO*>(info);
    DEVMODEW screen{};
    screen.dmSize = sizeof(screen);
    require(EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &screen) != FALSE, "display unavailable");
    BOOL animations{};
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0);
    std::printf("Perf environment build=%u.%u logical_cpus=%lu screen=%lux%lu hz=%lu "
                "system_motion=%d synthetic_motion=on pins=8 source=synthetic\n",
                HIWORD(file.dwFileVersionLS), LOWORD(file.dwFileVersionLS), GetActiveProcessorCount(ALL_PROCESSOR_GROUPS),
                screen.dmPelsWidth, screen.dmPelsHeight, screen.dmDisplayFrequency, int(animations));
    IDXGIFactory1* factory{};
    require(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))), "DXGI unavailable");
    for (UINT i = 0;; ++i) {
        IDXGIAdapter1* adapter{};
        if (FAILED(factory->EnumAdapters1(i, &adapter))) break;
        DXGI_ADAPTER_DESC1 desc{};
        LARGE_INTEGER driver{};
        adapter->GetDesc1(&desc);
        const auto available = SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &driver));
        std::printf("Perf adapter=%u name=%ls vendor=%04x device=%04x driver=%s%u.%u.%u.%u\n",
                    i, desc.Description, desc.VendorId, desc.DeviceId, available ? "" : "unknown-",
                    HIWORD(driver.HighPart), LOWORD(driver.HighPart), HIWORD(driver.LowPart), LOWORD(driver.LowPart));
        adapter->Release();
    }
    factory->Release();
    return screen.dmDisplayFrequency > 1 ? screen.dmDisplayFrequency : 0;
}

struct MachineCpuSample {
    vitra::zen::CpuUsage usage;
    MachineCpuSample() { usage.sample(now()); }
    static vitra::zen::CpuTimes now()
    {
        FILETIME i{}, k{}, u{};
        require(GetSystemTimes(&i, &k, &u) != FALSE, "system CPU counter unavailable");
        const auto ticks = [](FILETIME t) { return (ULONGLONG(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
        return {ticks(i), ticks(k), ticks(u)};
    }
    double percent()
    {
        const auto percent = usage.sample(now());
        require(percent.has_value(), "invalid machine CPU interval");
        return *percent;
    }
};

HWND visible(DWORD pid, const wchar_t* type)
{
    HWND window{};
    while ((window = FindWindowExW(nullptr, window, type, nullptr))) {
        DWORD owner{};
        GetWindowThreadProcessId(window, &owner);
        if (owner == pid && IsWindowVisible(window)) return window;
    }
    return nullptr;
}

struct Child {
    HANDLE job{}, process{};
    DWORD pid{};
    HWND panel{}, surface{}, overlay{};
    std::vector<ULONG_PTR> pages;
    SYSTEM_INFO machine{};
    fs::path profile;

    ~Child()
    {
        if (job) CloseHandle(job); // Job owns the child on every exceptional path.
        if (process) {
            WaitForSingleObject(process, 2000);
            CloseHandle(process);
        }
        if (!profile.empty()) {
            const auto dir = profile / L"Vitra";
            DeleteFileW((dir / L"dock-v1.txt").c_str());
            RemoveDirectoryW(dir.c_str());
            RemoveDirectoryW(profile.c_str());
        }
    }
    UINT_PTR read(const wchar_t* field) const
    {
        return reinterpret_cast<UINT_PTR>(GetPropW(panel, field));
    }
    void mark(const wchar_t* field, UINT_PTR value) const
    {
        require(SetPropW(panel, field, reinterpret_cast<HANDLE>(value)) != FALSE, "cannot mark benchmark phase");
    }
    void post(UINT message, WPARAM w = 0, LPARAM l = 0) const
    {
        DWORD owner{};
        require(GetWindowThreadProcessId(panel, &owner) && owner == pid && PostMessageW(panel, message, w, l),
                "synthetic input unavailable");
    }
    void check() const
    {
        require(WaitForSingleObject(process, 0) == WAIT_TIMEOUT && IsWindowVisible(panel) &&
                IsWindowVisible(surface) && IsWindowVisible(overlay) && read(L"TestConsentRequests") == 1,
                "Dock stopped, lost live glass or changed session during measurement");
    }
    void start(const fs::path& path)
    {
        const auto dir = fs::current_path() / (L"perf-" + std::to_wstring(GetCurrentProcessId()) +
                                                L"-" + std::to_wstring(GetTickCount64()));
        require(fs::create_directory(dir), "cannot isolate performance profile");
        profile = dir;
        require(fs::create_directory(dir / L"Vitra") && SetEnvironmentVariableW(L"LOCALAPPDATA", dir.c_str()),
                "cannot isolate Dock settings");
        {
            std::ofstream order(dir / L"Vitra" / L"dock-v1.txt", std::ios::binary);
            order << "1\n2\n3\n4\n5\n6\n7\n8\n";
            order.close();
            require(order.good(), "cannot prepare eight pins");
        }
        GetSystemInfo(&machine);
        job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        require(job && SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)),
                "cannot isolate process tree");
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION child{};
        std::wstring args = L"\"" + path.wstring() + L"\"";
        require(CreateProcessW(path.c_str(), args.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED,
                               nullptr, nullptr, &startup, &child) != FALSE, "cannot start synthetic Dock");
        process = child.hProcess;
        pid = child.dwProcessId;
        const bool assigned = AssignProcessToJobObject(job, process) && ResumeThread(child.hThread) != DWORD(-1);
        CloseHandle(child.hThread);
        if (!assigned) {
            TerminateProcess(process, 1);
            throw std::runtime_error("process accounting unavailable");
        }
        const auto deadline = Clock::now() + 12s;
        do {
            require(WaitForSingleObject(process, 20) == WAIT_TIMEOUT, "synthetic startup failed");
            panel = visible(pid, L"VitraDockPanel");
            surface = visible(pid, L"VitraDockSurface");
            overlay = visible(pid, L"VitraDockArt");
            if (panel && surface && overlay && read(L"TestMaterialTransparency")) break;
            require(Clock::now() < deadline, "synthetic glass missing");
        } while (true);
        check();
        std::printf("Perf synthetic Dock dpi=%u\n", GetDpiForWindow(panel));
        mark(L"TestPerfEnabled", 1);
        DWORD_PTR result{};
        // WM_SETTINGCHANGE is a synchronous message. Deliver only to this
        // synthetic window, never broadcast or change a system preference.
        require(SendMessageTimeoutW(panel, WM_SETTINGCHANGE, SPI_SETCLIENTAREAANIMATION, 0,
                                    SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, &result) != 0,
                "cannot start synthetic motion");
    }
    void stop() const
    {
        post(WM_CLOSE);
        DWORD code{};
        require(WaitForSingleObject(process, 5000) == WAIT_OBJECT_0 &&
                GetExitCodeProcess(process, &code) && !code, "unclean synthetic exit");
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION final{};
        require(QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &final, sizeof(final), nullptr) &&
                final.ActiveProcesses == 0 && final.TotalProcesses == 1, "synthetic job still active");
        for (const auto window : {panel, surface, overlay}) {
            DWORD owner{};
            require(!GetWindowThreadProcessId(window, &owner) || owner != pid, "owned window survived exit");
        }
        std::puts("Perf teardown active_processes=0 surviving_dock_windows=0");
    }
    LONGLONG cpu() const
    {
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION sample{};
        require(QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &sample, sizeof(sample), nullptr) &&
                sample.TotalProcesses == 1 && sample.ActiveProcesses == 1,
                "synthetic process tree changed or CPU accounting unavailable");
        return sample.TotalKernelTime.QuadPart + sample.TotalUserTime.QuadPart;
    }
    double workingSet()
    {
        // Count resident, non-shareable pages only. PrivateUsage is commit,
        // WorkingSetSize includes shared DLLs. Neither is private working set.
        if (pages.empty()) pages.resize(65536);
        while (!QueryWorkingSet(process, pages.data(), DWORD(pages.size() * sizeof(ULONG_PTR)))) {
            require(GetLastError() == ERROR_BAD_LENGTH && pages.size() < 1048576, "working set unavailable");
            pages.resize(pages.size() * 2);
        }
        const auto* ws = reinterpret_cast<const PSAPI_WORKING_SET_INFORMATION*>(pages.data());
        require(ws->NumberOfEntries && ws->NumberOfEntries < pages.size(), "empty or truncated working set");
        size_t exclusive{};
        for (ULONG_PTR i = 0; i < ws->NumberOfEntries; ++i) exclusive += !ws->WorkingSetInfo[i].Shared;
        require(exclusive != 0, "private page counter missing");
        return double(exclusive) * machine.dwPageSize / 1048576.;
    }
    struct Resources {
        DWORD handles{}, gdi{}, user{};
    };
    Resources resources() const
    {
        Resources r{};
        r.gdi = GetGuiResources(process, GR_GDIOBJECTS);
        r.user = GetGuiResources(process, GR_USEROBJECTS);
        require(GetProcessHandleCount(process, &r.handles) && r.gdi && r.user, "resource counters unavailable");
        std::printf("Perf handles=%lu gdi=%lu user=%lu frame_reads=%zu sources=%zu\n",
                    r.handles, r.gdi, r.user, read(L"TestFrameReads"), read(L"TestStaticSources"));
        return r;
    }
};

// Measure after the host's own retirement receipt, before the next F5.
// A static synthetic source delivers exactly one frame per explicit grant.
void retirement(Child& dock)
{
    const auto wait = [&](auto ready, const char* error) {
        const auto end = Clock::now() + 4s;
        while (!ready()) require(Clock::now() < end && WaitForSingleObject(dock.process, 10) == WAIT_TIMEOUT, error);
    };
    const auto stopped = [&] {
        wchar_t caption[128]{};
        return !visible(dock.pid, L"VitraDockSurface") &&
               GetWindowTextW(dock.panel, caption, ARRAYSIZE(caption)) && wcsstr(caption, L"已停采 1/1");
    };
    Child::Resources warm{}, last{};
    double worst{};
    for (UINT_PTR cycle = 1; cycle <= 6; ++cycle) {
        const auto started = Clock::now();
        dock.post(WM_KEYDOWN, VK_F4);
        wait(stopped, "missing F4 retirement receipt");
        worst = std::max(worst, std::chrono::duration<double, std::milli>(Clock::now() - started).count());
        require(worst <= 2000, "F4 retirement exceeded two seconds");
        dock.post(WM_KEYDOWN, VK_F5);
        std::this_thread::sleep_for(100ms);
        require(stopped() && dock.read(L"TestConsentRequests") == cycle &&
                dock.read(L"TestFrameReads") == cycle && dock.read(L"TestStaticSources") == cycle,
                "stale frame or grant during F4");
        last = dock.resources();
        if (cycle == 2) warm = last;
        if (cycle == 6) break;
        dock.post(WM_KEYDOWN, VK_F4);
        dock.post(WM_KEYDOWN, VK_F5);
        wait([&] {
            dock.surface = visible(dock.pid, L"VitraDockSurface");
            return dock.surface && dock.read(L"TestFrameReads") == cycle + 1 &&
                   dock.read(L"TestConsentRequests") == cycle + 1;
        }, "no fresh synthetic frame after explicit F5");
    }
    std::printf("Perf retirement cycles=6 worst_ms=%.2f stopped_delta_since_cycle2 handles=%ld gdi=%ld user=%ld\n",
                worst, LONG(last.handles) - LONG(warm.handles), LONG(last.gdi) - LONG(warm.gdi),
                LONG(last.user) - LONG(warm.user));
}

bool idle(Child& dock, int seconds)
{
    MachineCpuSample before;
    const auto start = Clock::now();
    const auto base = dock.cpu();
    double ws{};
    for (int i = 1; i <= seconds; ++i) {
        std::this_thread::sleep_until(start + i * 1s);
        dock.check();
        ws += dock.workingSet();
    }
    const auto ticks = dock.cpu() - base; // Job times are in 100 ns units.
    const double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
    const double cpu = ticks / (elapsed * 100000. * GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
    ws /= seconds;
    const bool pass = cpu <= .5 && ws <= 150;
    std::printf("Perf idle seconds=%.2f process_cpu_pct=%.4f machine_cpu_pct=%.3f private_ws_mib=%.2f target=%s\n",
                elapsed, cpu, before.percent(), ws, pass ? "met" : "missed");
    dock.resources();
    return pass;
}

struct Samples {
    double sum{};
    unsigned n{};
    void add(double value) { sum += value; ++n; }
    double mean() const { require(n != 0, "no memory samples"); return sum / n; }
};

bool animate(Child& dock, int rounds, int seconds)
{
    const auto start = Clock::now();
    const bool soak = rounds == 480;
    std::array<Samples, 8> hours{};
    auto nextSample = start + 2s;
    bool met = true;
    for (int round = 1; round <= rounds; ++round) {
        const auto end = start + round * seconds * 1s;
        const auto mid = end - seconds * 500ms;
        RECT r{};
        require(GetClientRect(dock.panel, &r) && r.bottom > 0, "invalid Dock size");
        const int first = MulDiv(47, r.bottom, 80);
        const int pitch = MulDiv(62, r.bottom, 80);
        const int last = std::min(first + 7 * pitch, int(r.right) - MulDiv(107, r.bottom, 80));
        require(last > first && pitch > 0, "visible area too narrow for motion");
        dock.mark(L"TestPerfRound", round);
        bool drag{};
        for (unsigned step = 0;; ++step) {
            const auto now = Clock::now();
            if (now >= nextSample) {
                dock.check();
                if (soak) {
                    const auto hour = std::chrono::duration_cast<std::chrono::hours>(now - start).count();
                    if (hour < 8) hours[size_t(hour)].add(dock.workingSet());
                }
                nextSample = now + 5s;
            }
            require(now < end + 3s && !dock.read(L"TestPerfOverflow"), "animation missing, stalled or over capacity");
            if (now >= end) {
                dock.mark(L"TestPerfFinish", round);
                if (dock.read(L"TestPerfReady") == UINT_PTR(round)) break;
            }
            // Only the synthetic panel accepts test motion without acquiring
            // pointer capture. Cancel every drag. Never send a button release.
            if (!drag && now >= mid) {
                drag = true;
                dock.post(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(first, r.bottom / 2));
            }
            const int span = last - first;
            const int phase = int((step * (drag ? pitch : 9)) % (2 * span));
            const int x = last - std::abs(span - phase);
            dock.post(WM_MOUSEMOVE, drag ? MK_LBUTTON : 0, MAKELPARAM(x, r.bottom / 2));
            std::this_thread::sleep_for(8ms);
        }
        dock.post(WM_CANCELMODE);
        dock.post(WM_MOUSELEAVE);
        const auto hovers = dock.read(L"TestPerfHover"), drags = dock.read(L"TestPerfDrag");
        const double elapsed = dock.read(L"TestPerfTime") / 1e6;
        const double p95 = dock.read(L"TestPerfP95") / 1000.;
        require(hovers >= 3 && drags >= 3 && p95 > 0 && elapsed >= seconds * .9, "incomplete motion sample");
        met &= p95 <= 20;
        std::printf("Perf split hover_p95_ms=%.3f drag_p95_ms=%.3f\n",
                    dock.read(L"TestHoverP95") / 1000., dock.read(L"TestDragP95") / 1000.);
        std::printf("Perf animation round=%d seconds=%.2f hover=%zu drag=%zu overlay_submit_p95_ms=%.3f target=%s\n",
                    round, elapsed, hovers, drags, p95, p95 <= 20 ? "met" : "missed");
        if (const auto hz = dock.read(L"TestPerfHz")) {
            const auto late = dock.read(L"TestPerfLatePlusOne");
            const auto intervals = hovers + drags - 1;
            require(late && late <= intervals + 1, "missing submission budget counters");
            std::printf("Perf animation mode_hz=%zu submit_budget_ms=%.4f late=%zu intervals=%zu over_budget_pct=%.2f\n",
                        hz, 1000. / hz, late - 1, intervals, 100. * (late - 1) / intervals);
        } else std::puts("Perf animation mode_hz=unknown over_budget_pct=unverified");
        if (soak && round % 60 == 0) {
            const auto& hour = hours[round / 60 - 1];
            require(hour.n >= 600, "insufficient hourly sample coverage");
            std::printf("Perf hour=%d samples=%u private_ws_mib=%.3f\n", round / 60, hour.n, hour.mean());
            dock.resources();
            dock.cpu();
        }
    }
    if (soak) {
        require(Clock::now() - start >= 8h, "short soak");
        const auto growth = 100. * (hours[7].mean() / hours[1].mean() - 1);
        std::printf("Perf soak hours=8 hour8_vs_hour2_pct=%.3f target=%s\n", growth, growth <= 10 ? "met" : "missed");
        met &= growth <= 10;
    }
    dock.check();
    dock.cpu();
    return met;
}
} // namespace

int wmain(int argc, wchar_t** argv) try
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc != 3) return 2;
    const std::wstring mode(argv[2]);
    const bool smoke = mode == L"--smoke", soak = mode == L"--soak";
    const bool single = mode == L"--round";
    if (!smoke && !soak && !single && mode != L"--protocol") return 2;
    wchar_t self[4096]{};
    const auto length = GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
    const auto path = fs::absolute(argv[1]);
    require(length && length < ARRAYSIZE(self) && path.filename() == L"VitraDockSynthetic.exe" &&
            fs::equivalent(path.parent_path(), fs::path(self).parent_path()), "unexpected synthetic target");
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const auto hz = environment();
    std::puts("Perf overlay submissions only. GPU completion, physical presentation and real WGC unverified.");
    require(SetEnvironmentVariableW(L"VITRA_SYNTHETIC_RECOVERY", L"1") &&
            SetEnvironmentVariableW(L"VITRA_TEST_STATIC_EDGE", L"1"), "cannot select counted static source");
    bool met = true;
    for (int i = 1; i <= (smoke || soak || single ? 1 : 3); ++i) {
        if (!soak) {
            MachineCpuSample off;
            std::this_thread::sleep_for(smoke ? 2s : 600s);
            std::printf("Perf control round=%d Dock=off machine_cpu_pct=%.3f\n", i, off.percent());
        }
        Child dock;
        dock.start(path);
        if (hz) dock.mark(L"TestPerfHz", hz);
        std::this_thread::sleep_for(smoke ? 2s : 120s);
        if (!soak) met &= idle(dock, smoke ? 6 : 600);
        met &= animate(dock, soak ? 480 : 1, smoke ? 8 : 60);
        dock.resources();
        if (smoke) retirement(dock);
        dock.stop();
    }
    // Hosted runners can detect regressions in the measurement path. They
    // cannot attest hardware frame presentation or the Windows 11 baseline.
    std::printf("Perf synthetic %ls complete targets=%s\n", mode.c_str(), met ? "met" : "missed");
    return smoke || met ? 0 : 1;
} catch (const fs::filesystem_error&) {
    std::fputs("Perf profile unavailable\n", stderr);
    return 1;
} catch (const std::exception& error) {
    std::fprintf(stderr, "Perf failed: %s\n", error.what());
    return 1;
}
