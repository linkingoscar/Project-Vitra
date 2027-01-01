// Owned, hidden test windows and memory surfaces. No Shell lookup, capture,
// input injection, user settings or real taskbar modification.
#include "trace.h"
#include "window_effects.h"
#include "zen_metrics.h"
#include "e15/contracts.h"
#include "e15/i/shell_visibility.h"
#include "visuals.h"
#include <psapi.h>
#include <tlhelp32.h>
#include <cstdio>
#include <memory>
#include <string_view>

namespace {
using namespace perf;
using namespace vitra::e15;

struct Counters {
    DWORD handles{}, gdi{}, user{}, threads{};
    double privateMiB{};

    Counters()
    {
        const auto self = GetCurrentProcess();
        check(GetProcessHandleCount(self, &handles), "handle counter");
        gdi = GetGuiResources(self, GR_GDIOBJECTS);
        user = GetGuiResources(self, GR_USEROBJECTS);
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        check(snapshot != INVALID_HANDLE_VALUE, "thread snapshot");
        THREADENTRY32 entry{sizeof(entry)};
        for (BOOL ok = Thread32First(snapshot, &entry); ok; ok = Thread32Next(snapshot, &entry))
            threads += entry.th32OwnerProcessID == GetCurrentProcessId();
        CloseHandle(snapshot);
        check(threads > 0, "no process threads");

        // Same definition as perf.cpp Child::workingSet. Avoid fresh
        // allocation at every sampling point in this in-process test.
        static std::vector<ULONG_PTR> pages(65536);
        while (!QueryWorkingSet(self, pages.data(), DWORD(pages.size()*sizeof(ULONG_PTR)))) {
            check(GetLastError() == ERROR_BAD_LENGTH && pages.size() < 1048576, "private pages");
            pages.resize(pages.size()*2);
        }
        const auto* ws = reinterpret_cast<const PSAPI_WORKING_SET_INFORMATION*>(pages.data());
        check(ws->NumberOfEntries && ws->NumberOfEntries < pages.size(), "working set truncated");
        size_t count{};
        for (ULONG_PTR i = 0; i < ws->NumberOfEntries; ++i) count += !ws->WorkingSetInfo[i].Shared;
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        check(count > 0, "no private pages");
        privateMiB = double(count)*info.dwPageSize/1048576;
    }
};

struct View {
    HWND window{};
    HBITMAP bitmap{};
    void* bits{};
    Layer layer;
    int w, h;
    FrameSample last{};
    explicit View(Layer role, int width, int height, HWND parent = nullptr)
        : layer(role), w(width), h(height)
    {
        window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"",
            parent ? WS_CHILD | WS_VISIBLE : WS_POPUP, 0, 0, w, h, parent, nullptr,
            GetModuleHandleW(nullptr), nullptr);
        check(window != nullptr, "owned window");
        BITMAPINFO spec{};
        auto& header = spec.bmiHeader;
        header.biSize = sizeof(header);
        header.biWidth = w;
        header.biHeight = -h;
        header.biPlanes = 1;
        header.biBitCount = 32;
        bitmap = CreateDIBSection(nullptr, &spec, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bitmap) DestroyWindow(window);
        check(bitmap != nullptr, "memory surface");
    }
    View(const View&) = delete;
    ~View() { DeleteObject(bitmap); DestroyWindow(window); }

    void draw(uint64_t us, Reason cause)
    {
        if (layer == Layer::Icons) {
            auto art = pins();
            layout::advance(art, 1, std::nullopt, 0, false, true);
            repaintArt(bits, w, h, 1, art, true);
        } else {
            // An explicit stand-in for U/G surfaces. Measure allocation,
            // pixel touches and subscription lifetime, not product paint cost.
            std::fill_n(static_cast<uint32_t*>(bits), size_t(w)*h, 0xff112233u + unsigned(last.frame));
        }
        FrameSample next{last.frame + 1, us, layer, cause, 0, false};
        check(validSample(next) && (!last.frame || follows(last, next)), "layer order");
        last = next;
    }
};

uint64_t cpuTicks()
{
    FILETIME created{}, exited{}, kernel{}, user{};
    check(GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user), "process CPU");
    const auto ticks = [](FILETIME t) { return (uint64_t(t.dwHighDateTime) << 32) + t.dwLowDateTime; };
    return ticks(kernel) + ticks(user);
}

// D01 fixture: only the visibility of a child of a hidden test window changes.
// The observer is this test process and the only peer is this same executable.
void immersive(std::ostream& out)
{
    const auto start = Clock::now();
    View desktop(Layer::Panel, 1, 1);
    View nativeBar(Layer::Panel, 800, 40, desktop.window);
    View dock(Layer::Icons, 588, 154, desktop.window);
    View top(Layer::TopBar, 1920, 40, desktop.window);
    dock.draw(1, Reason::Initial);
    top.draw(1, Reason::Initial);
    const auto ready = Clock::now();

    wchar_t exe[4096]{};
    const auto length = GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
    check(length && length < ARRAYSIZE(exe), "test peer path");
    std::wstring command = L"\"" + std::wstring(exe) + L"\" --owner";
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION peer{};
    check(CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                         nullptr, nullptr, &startup, &peer), "test owner startup");
    CloseHandle(peer.hThread);
    auto releaseHandle = [](HANDLE h) { CloseHandle(h); };
    std::unique_ptr<void, decltype(releaseHandle)> process(peer.hProcess, releaseHandle);
    const auto visible = [&] { return (GetWindowLongPtrW(nativeBar.window, GWL_STYLE) & WS_VISIBLE) != 0; };
    const auto begin = Clock::now();
    ShellVisibility gate(1);
    check(visible() && gate.arm(1) && gate.shouldHide(1), "guard handshake");
    ShowWindow(nativeBar.window, SW_HIDE);
    check(!visible(), "fixture did not hide");
    const auto hidden = Clock::now();
    const auto cpu = cpuTicks();
    check(WaitForSingleObject(peer.hProcess, 2000) == WAIT_TIMEOUT, "early owner exit");
    const auto idleCpu = cpuTicks() - cpu;
    const auto idleMs = Ms(Clock::now() - hidden).count();
    const Counters sample;
    check(WaitForSingleObject(peer.hProcess, 5000) == WAIT_OBJECT_0, "owner did not exit");
    const auto detected = Clock::now();
    DWORD code{};
    check(GetExitCodeProcess(peer.hProcess, &code) && code == 31, "wrong owner exit");
    gate.stop();
    ShowWindow(nativeBar.window, SW_SHOWNOACTIVATE);
    check(visible() && !gate.shouldHide(1), "fixture restoration");
    const auto restored = Clock::now();
    out << Ms(ready-start).count() << ',' << Ms(hidden-begin).count() << ','
        << Ms(restored-detected).count() << ',' << idleMs << ',' << idleCpu/10000. << ','
        << sample.privateMiB << ',' << sample.handles << '\n';
}

void cycle(int round, std::ostream& out)
{
    using namespace vitra;
    std::vector<std::unique_ptr<View>> views;
    std::vector<HWND> owned;
    uint64_t us = 0;
    unsigned wakeups = 0;
    auto add = [&](Layer layer, int w, int h) {
        auto view = std::make_unique<View>(layer, w, h);
        owned.push_back(view->window);
        view->draw(++us, Reason::Initial);
        views.push_back(std::move(view));
    };
    auto readers = [&] {
        return std::count_if(views.begin(), views.end(), [](const auto& v) {
            return v->layer == Layer::TopBar || v->layer == Layer::Clock || v->layer == Layer::Calendar;
        });
    };
    auto mark = [&](const char* stage) {
        const Counters r;
        const auto clients = readers();
        const auto timer = zen::nextRefreshMs(59, 999, clients > 0, false, false);
        check(bool(timer) == (clients > 0), "timer survived last subscriber");
        std::array<uint64_t, 6> draws{};
        for (const auto& v : views) draws[size_t(v->layer)-1] += v->last.frame;
        out << round << ',' << stage << ',' << r.handles << ',' << r.gdi << ',' << r.user << ','
            << r.threads << ',' << r.privateMiB << ',' << views.size() << ',' << clients << ','
            << bool(timer) << ',' << wakeups;
        for (auto value : draws) out << ',' << value;
        out << '\n';
    };
    mark("idle");
    add(Layer::Icons, 588, 154);
    mark("dock");
    add(Layer::Panel, 480, 300);
    for (int i = 0; i < 64; ++i) {
        const auto mesh = genie::strips({0,0,480,300}, {900,960,944,1004}, 0, i/64.f);
        auto region = genie::silhouette(mesh, 0);
        check(region || i >= 48, "missing Genie region");
        if (region) check(DeleteObject(region), "Genie region leak");
    }
    mark("preview");
    views.pop_back();
    add(Layer::TopBar, 1920, 40);
    mark("topbar");
    add(Layer::Panel, 540, 640);
    mark("control");
    add(Layer::Clock, 320, 160);
    mark("clock");
    add(Layer::Calendar, 420, 440);
    mark("calendar");
    add(Layer::Panel, 960, 540);
    mark("editor");

    // One shared minute subscription. Repeated civil times do not create a
    // second periodic source. Monotonic event time is independent of wall time.
    int minute = 1439;
    for (int next : {1439, 1440, 1440, 1438, 1440 + 720}) {
        if (next == minute) continue;
        minute = next;
        ++wakeups;
        us += 60000000;
        for (auto& v : views)
            if (v->layer != Layer::Icons && v->layer != Layer::Panel) v->draw(us, Reason::Data);
    }
    check(wakeups == 3 && readers() == 3, "duplicate or missing clock updates");
    std::array<e15::Placement, 3> draft{{{1,1,Surface::TopBar,0,0,1920,40},
        {2,1,Surface::Clock,64,64,320,160}, {3,1,Surface::Calendar,500,64,420,440}}};
    const auto saved = draft;
    draft[1].screen = 2;
    check(validLayout(draft) && fits(draft[1], 1280, 720), "second screen");
    draft = saved;
    check(validLayout(draft) && draft[1].screen == 1, "layout restore");
    views[3]->draw(++us, Reason::Geometry);
    mark("restore");
    for (auto stage : {"close-editor", "close-calendar", "close-clock", "close-control", "close-topbar"}) {
        views.pop_back();
        mark(stage);
    }
    check(protective(Action::StopCapture) && !readers(), "F4 or subscription teardown");
    mark("stop");
    views.clear();
    for (auto hwnd : owned) check(!IsWindow(hwnd), "owned window survived");
    mark("retired");
}
} // namespace

int main(int argc, char** argv) try
{
    if (argc == 2 && std::string_view(argv[1]) == "--owner") {
        Sleep(3000);
        ExitProcess(31);
    }
    Gdiplus::GdiplusStartupInput setup;
    ULONG_PTR token{};
    check(Gdiplus::GdiplusStartup(&token, &setup, nullptr) == Gdiplus::Ok, "GDI+ setup");
    auto guard = csv("immersive.csv", "ready_ms,takeover_ms,recovery_ms,idle_ms,cpu_ms,private_mib,handles");
    immersive(guard);
    guard.close();
    auto out = csv("resources.csv", "round,stage,handles,gdi,user,threads,private_mib,windows,subscribers,"
                                     "timers,wakeups,glass,icons,topbar,clock,calendar,panel");
    for (int i = 1; i <= 6; ++i) cycle(i, out);
    out.close();
    Gdiplus::GdiplusShutdown(token);
    std::puts("D01 owned-window simulation and six synthetic desktop resource cycles completed");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "load: %s\n", e.what());
    return 1;
}
