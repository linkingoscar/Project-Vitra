// This controller only starts the synthetic executable in a private profile.
// Both smoke and long idle runs require a separate verified guard.
#include "../../e15/i/host_fixture.h"
#include "e15/u/internal.h"
#include "../r/shell_fixture.h"
#include <psapi.h>
#include <tlhelp32.h>
#include <array>
#include <chrono>
#include <fstream>
#include <memory>
#include <set>
#include <vector>

namespace {
using namespace desktop_fixture;
using vitra::e15::u::Item;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
using Seconds = std::chrono::duration<double>;

struct Handle {
    HANDLE h{};
    explicit Handle(HANDLE value = nullptr) : h(value) {}
    ~Handle() { if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};

uint64_t ticks(FILETIME t)
{
    return (uint64_t(t.dwHighDateTime) << 32) | t.dwLowDateTime;
}

struct Cpu {
    uint64_t idle{}, total{};
    static Cpu now()
    {
        FILETIME i{}, k{}, u{};
        require(GetSystemTimes(&i, &k, &u), "machine CPU unavailable");
        return {ticks(i), ticks(k) + ticks(u)};
    }
    double percent(Cpu start) const
    {
        require(total > start.total && idle >= start.idle && idle-start.idle <= total-start.total, "machine CPU interval");
        return 100. * (1. - double(idle-start.idle) / (total-start.total));
    }
};

void pump(unsigned ms)
{
    const auto end = GetTickCount64() + ms;
    for (;;) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        const auto now = GetTickCount64();
        if (now >= end) return;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, DWORD(end-now), QS_ALLINPUT);
    }
}

template<class F>
void awaitState(F ready, const char* why)
{
    const auto end = GetTickCount64() + 12000;
    while (!ready()) {
        require(GetTickCount64() < end, why);
        pump(20);
    }
}

bool owned(HWND window, DWORD expected)
{
    DWORD id{};
    return window && GetWindowThreadProcessId(window, &id) && expected == id;
}

HWND visible(DWORD pid, PCWSTR type, std::wstring_view prefix = {})
{
    HWND w{};
    while ((w = FindWindowExW(nullptr, w, type, nullptr))) {
        if (!owned(w, pid) || !IsWindowVisible(w)) continue;
        if (prefix.empty()) return w;
        wchar_t label[128]{};
        if (GetWindowTextW(w, label, ARRAYSIZE(label)) && std::wstring_view(label).starts_with(prefix)) return w;
    }
    return nullptr;
}

struct Dock {
    Handle job{CreateJobObjectW(nullptr, nullptr)}, child;
    DWORD pid{};
    HWND panel{}, surface{}, overlay{};
    void start(const fs::path& exe, const Profile& profile, bool pair)
    {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        require(job.h && SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &limits, sizeof(limits)),
                "job isolation failed");
        std::wstring args = L"\"" + exe.wstring() + L"\" --solid";
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION process{};
        require(CreateProcessW(exe.c_str(), args.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED,
                               nullptr, nullptr, &startup, &process), "Dock start");
        Handle thread(process.hThread);
        child.h = process.hProcess;
        pid = process.dwProcessId;
        if (!AssignProcessToJobObject(job.h, child.h) || ResumeThread(thread.h) == DWORD(-1)) {
            TerminateProcess(child.h, 1);
            throw std::runtime_error("Dock job membership");
        }
        const auto settings = profile.root / L"Vitra";
        awaitState([&] {
            require(WaitForSingleObject(child.h, 0) == WAIT_TIMEOUT, "Dock exited at startup");
            panel = visible(pid, L"VitraDockPanel");
            overlay = visible(pid, L"VitraDockArt");
            wchar_t title[160]{};
            return panel && overlay && GetWindowTextW(panel, title, ARRAYSIZE(title)) &&
                   (pair || std::wstring_view(title).ends_with(L"纯色 · 已停止采集")) &&
                   !fs::exists(settings / L"dock-startup.pending") &&
                   !fs::exists(settings / L"dock-startup.lock") &&
                   prop(L"TestTrayVersion") && prop(L"TestCaptureEpoch") >= 2 &&
                   prop(L"TestJoined") == prop(L"TestCaptureEpoch") &&
                   prop(L"TestActivationStage") == UINT_PTR(vitra::ActivationResult::Ready);
        }, "tray and Dock not ready");
        send(panel, WM_NULL, 0);
        require(!prop(L"TestConsentRequests") && !prop(L"TestFrameReads") &&
                !visible(pid, L"VitraDockSurface"), "unexpected startup capture");
        find(L"VitraDesktopControls", L"琉境顶栏");
    }
    UINT_PTR prop(PCWSTR name) const { return UINT_PTR(GetPropW(panel, name)); }
    void post(UINT msg, WPARAM key = 0) const
    {
        require(owned(panel, pid) && PostMessageW(panel, msg, key, 0), "Dock command");
    }
    void send(HWND window, UINT msg, WPARAM w, LPARAM l = 0) const
    {
        DWORD_PTR result{};
        require(owned(window, pid) && IsWindowVisible(window) &&
                SendMessageTimeoutW(window, msg, w, l, SMTO_ABORTIFHUNG, 3000, &result), "UI command");
    }
    HWND find(PCWSTR type, PCWSTR name) const
    {
        HWND target{};
        try {
            awaitState([&] { return (target = visible(pid, type, name)) != nullptr; }, "missing product surface");
        } catch (...) {
            for (auto n:{L"placing",L"enabled",L"err",L"prime",L"didSubmit",L"after",L"nonlayer",L"post"})
                std::fprintf(stderr,"I9.1 %ls=%llu\n",n,prop(n));
            char label[128]{};
            WideCharToMultiByte(CP_UTF8, 0, name, -1, label, sizeof(label), nullptr, nullptr);
            std::fprintf(stderr, "tree waiting for %ls %s, panel=%d active=%llu live=%llu\n", type, label,
                         int(IsWindowVisible(panel)), prop(L"TestActivationStage"), prop(L"TestLiveEpoch"));
            std::fprintf(stderr, "tree hidden widget=%d ready=%d result=%llu revision=%llu\n",
                         int(owned(FindWindowW(L"VitraTimeSurface", nullptr), pid)),
                         int(prop(L"TestI91Ready") != 0), prop(L"TestI91Result"), prop(L"TestI91Revision"));
            throw;
        }
        return target;
    }
    void click(HWND window, Item id) const
    {
        const auto button = Integration(window, pid).find(id);
        require(IsWindowEnabled(button), "disabled product command");
        send(window, WM_COMMAND, MAKEWPARAM(int(id), BN_CLICKED), LPARAM(button));
    }
    void live()
    {
        send(panel, WM_NULL, 0);
        post(WM_KEYDOWN, VK_F5);
        try {
            awaitState([&] {
                surface = visible(pid, L"VitraDockSurface");
                return surface && prop(L"TestStaticSources") == 1 && prop(L"TestFrameReads") == 1 &&
                       prop(L"TestLiveEpoch") && prop(L"TestLiveEpoch") == prop(L"TestCaptureEpoch");
            }, "no submitted frame from synthetic source");
        } catch (...) {
            std::fprintf(stderr, "tree startup visible=%d requests=%llu sources=%llu reads=%llu "
                         "live=%llu capture=%llu joined=%llu\n", int(surface != nullptr),
                         prop(L"TestConsentRequests"), prop(L"TestStaticSources"), prop(L"TestFrameReads"),
                         prop(L"TestLiveEpoch"), prop(L"TestCaptureEpoch"), prop(L"TestJoined"));
            throw;
        }
    }
    std::set<DWORD> members() const
    {
        alignas(JOBOBJECT_BASIC_PROCESS_ID_LIST) BYTE data[sizeof(JOBOBJECT_BASIC_PROCESS_ID_LIST)+8*sizeof(ULONG_PTR)]{};
        auto* list = reinterpret_cast<JOBOBJECT_BASIC_PROCESS_ID_LIST*>(data);
        require(QueryInformationJobObject(job.h, JobObjectBasicProcessIdList, list, sizeof(data), nullptr) &&
                list->NumberOfAssignedProcesses == list->NumberOfProcessIdsInList, "incomplete job list");
        std::set<DWORD> ids;
        for (unsigned i = 0; i < list->NumberOfProcessIdsInList; ++i)
            require(ids.insert(DWORD(list->ProcessIdList[i])).second, "repeated process");
        return ids;
    }
    void finish() const
    {
        post(WM_CLOSE);
        awaitState([&] { return members().empty(); }, "residual guard or satellite");
        DWORD status{};
        require(GetExitCodeProcess(child.h, &status) && !status &&
                !owned(panel, pid) && !owned(surface, pid) && !owned(overlay, pid),
                "Dock exit or window leak");
    }
};

struct Reading {
    uint64_t cpu{};
    double mib{};
    unsigned handles{}, gdi{}, user{}, threads{};
};

struct Member {
    Handle process;
    uint64_t birth{};
    DWORD pid;
    const char* role;
    HWND satellite{};
    std::vector<ULONG_PTR> pages;
    Member(DWORD id, const char* name, HANDLE job)
        : process(OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | SYNCHRONIZE, FALSE, id)),
          pid(id), role(name), pages(65536)
    {
        BOOL attached{};
        require(process.h && IsProcessInJob(process.h, job, &attached) && attached, "missing expected child");
        FILETIME created{}, exited{}, kernel{}, user{};
        require(GetProcessTimes(process.h, &created, &exited, &kernel, &user), "instance time");
        birth = ticks(created);
        require(birth != 0, "missing process instance");
    }
    Reading sample()
    {
        Reading r;
        FILETIME created{}, exited{}, kernel{}, user{};
        require(WaitForSingleObject(process.h, 0) == WAIT_TIMEOUT &&
                GetProcessTimes(process.h, &created, &exited, &kernel, &user) && ticks(created) == birth,
                "missing or replaced process");
        r.cpu = ticks(kernel) + ticks(user);
        DWORD handles{};
        require(GetProcessHandleCount(process.h, &handles), "handles");
        r.handles = handles;
        const auto objects = [&](DWORD which) {
            SetLastError(ERROR_SUCCESS);
            const auto n = GetGuiResources(process.h, which);
            require(n || GetLastError() == ERROR_SUCCESS, "GUI object counters");
            return n;
        };
        r.gdi = objects(GR_GDIOBJECTS);
        r.user = objects(GR_USEROBJECTS);
        Handle snap(CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0));
        THREADENTRY32 entry{sizeof(entry)};
        require(snap.h != INVALID_HANDLE_VALUE && Thread32First(snap.h, &entry), "threads");
        do {
            r.threads += entry.th32OwnerProcessID == pid;
        } while (Thread32Next(snap.h, &entry));
        require(r.threads && GetLastError() == ERROR_NO_MORE_FILES, "incomplete thread snapshot");
        while (!QueryWorkingSet(process.h, pages.data(), DWORD(pages.size()*sizeof(ULONG_PTR)))) {
            require(GetLastError() == ERROR_BAD_LENGTH && pages.size() < 1048576, "working set");
            pages.resize(pages.size()*2);
        }
        const auto* ws = reinterpret_cast<const PSAPI_WORKING_SET_INFORMATION*>(pages.data());
        require(ws->NumberOfEntries && ws->NumberOfEntries < pages.size(), "working set truncated");
        size_t count{};
        for (ULONG_PTR i = 0; i < ws->NumberOfEntries; ++i) count += !ws->WorkingSetInfo[i].Shared;
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        require(count && info.dwPageSize, "private pages missing");
        r.mib = double(count)*info.dwPageSize / 1048576.;
        return r;
    }
};

struct Totals {
    Reading end{};
    double elapsed{}, cpu{}, average{}, peak{};
    unsigned intervals{};
};

// Same handles and creation times throughout: a missing process, or a PID
// recycled into the job, cannot be reported as a smaller working set.
template<class Ready>
Totals observe(const Dock& dock, DWORD guard, bool pair, int seconds, int warmup,
               unsigned round, Ready ready, std::ostream& out)
{
    const auto members = dock.members();
    const unsigned expected = 1u + unsigned(guard != 0) + unsigned(pair);
    require(members.size() == expected && members.contains(dock.pid) &&
            (!guard || (guard != dock.pid && members.contains(guard))), "process inventory");
    std::vector<std::unique_ptr<Member>> tracked;
    for (DWORD id : members) {
        const bool aux = id != dock.pid && id != guard;
        auto& m = tracked.emplace_back(std::make_unique<Member>(
            id, aux ? "satellite" : id == guard ? "guard" : "dock", dock.job.h));
        if (aux) {
            m->satellite = visible(id, L"VitraDockPanel");
            require(m->satellite && visible(id, L"VitraDockArt"), "satellite identity");
        }
    }
    const auto check = [&] {
        require(members == dock.members() && ready(), "tree changed or guard unavailable");
        require(owned(dock.panel, dock.pid) && IsWindowVisible(dock.overlay) && IsWindowVisible(dock.surface) &&
                dock.prop(L"TestConsentRequests") == 1 && dock.prop(L"TestFrameReads") == 1 &&
                !visible(dock.pid, L"VitraDesktopControls", L"控制中心"), "idle path unavailable");
        if (pair) require(dock.prop(L"TestSatelliteReady") == 1, "lost satellite heartbeat");
    };
    const auto cpus = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    require(cpus > 0, "processor count");
    const auto warm = Clock::now();
    while (Clock::now() - warm < std::chrono::seconds(warmup)) { check(); pump(1000); }
    Clock::time_point start{};
    std::vector<Reading> previous(expected);
    Totals totals;
    double work{}, weighted{};
    for (unsigned index = 0;; ++index) {
        check();
        const auto now = Clock::now();
        if (!index) start = now;
        const double at = Seconds(now-start).count();
        const double dt = at - totals.elapsed;
        Reading tree{};
        for (unsigned j = 0; j != expected; ++j) {
            const auto& m = *tracked[j];
            auto r = tracked[j]->sample();
            require(r.cpu >= previous[j].cpu && (!index || (dt > 0 && dt < 5)), "process sample gap");
            const auto delta = index ? r.cpu - previous[j].cpu : 0;
            tree.cpu += delta;
            tree.mib += r.mib;
            tree.handles += r.handles;
            tree.gdi += r.gdi;
            tree.user += r.user;
            tree.threads += r.threads;
            out << (pair ? "pair" : "primary") << ',' << round << ',' << index << ',' << at << ','
                << m.role << ',' << delta << ',' << r.mib << ',' << r.handles << ','
                << r.gdi << ',' << r.user << ',' << r.threads << ',' << cpus << '\n';
            previous[j] = r;
        }
        totals.peak = std::max(totals.peak, tree.mib);
        if (index) {
            // Integrate successive sums of resident private pages (not commit).
            weighted += .5 * (tree.mib + totals.end.mib) * dt;
            work += double(tree.cpu) / 1e7;
            ++totals.intervals;
        }
        totals.elapsed = at;
        totals.end = tree;
        if (at >= seconds) break;
        pump(1000);
    }
    for (auto& m: tracked) if(m->satellite) {
        HWND satWindow{};
        while ((satWindow = FindWindowExW(nullptr,satWindow,L"VitraDockSurface",nullptr))) if (owned(satWindow,m->pid))
            std::printf("I9.1 sat update_after=%d visible=%d remain=%d\n",int(GetPropW(satWindow,L"stillpaint")!=nullptr),int(IsWindowVisible(satWindow)),int(GetUpdateRect(satWindow,nullptr,FALSE)));
        wchar_t windowClass[160]{};
        GetClassNameW(HWND(GetPropW(m->satellite,L"paintHwnd")),windowClass,160);
        std::printf("I9.1 class=%ls\n",windowClass);
        for(auto n:{L"paintRole",L"update",L"spins",L"empty",L"checks",L"timeouts",L"zero",L"most",L"peak"})
            std::printf("I9.1 sat %ls=%llu\n",n,UINT_PTR(GetPropW(m->satellite,n)));
    }
    totals.cpu = work * 100. / (totals.elapsed * cpus);
    totals.average = weighted / totals.elapsed;
    require(totals.intervals && totals.average > 0, "empty idle sample");
    return totals;
}

void controls(const Dock& dock)
{
    const auto popup = [&](PCWSTR label) { return dock.find(L"VitraDesktopControls", label); };
    const auto widget = [&](PCWSTR label) { return dock.find(L"VitraTimeSurface", label); };
    const auto verifyRegion = [&](HWND window) {
        auto region = CreateRectRgn(0, 0, 0, 0);
        require(region && owned(window, dock.pid), "window region");
        const auto kind = GetWindowRgn(window, region);
        DeleteObject(region);
        require(kind == SIMPLEREGION || kind == COMPLEXREGION, "missing control clipping");
    };
    verifyRegion(popup(L"琉境顶栏"));
    dock.post(WM_KEYDOWN, VK_F8);
    dock.click(popup(L"控制中心"), Item::Widgets);
    dock.click(popup(L"组件中心"), Item::Clock);
    const auto clock = widget(L"时钟 ");
    pump(500);
    std::printf("I9.1 after clock live=%llu code=%llu flags=%llu\n",dock.prop(L"TestLiveEpoch"),dock.prop(L"stopcode"),dock.prop(L"stopflags"));
    for (auto n:{L"placing",L"enabled",L"err",L"prime",L"didSubmit",L"after",L"nonlayer",L"post"})
        std::fprintf(stderr,"I9.1 clock %ls=%llu\n",n,dock.prop(n));
    dock.click(popup(L"组件中心"), Item::Month);
    const auto calendar = widget(L"月历 ");
    const auto panel = popup(L"组件中心");
    dock.send(panel, WM_CLOSE, 0);
    if (visible(dock.pid, L"VitraDesktopControls", L"控制中心"))
        dock.send(popup(L"控制中心"), WM_CLOSE, 0);
    Member main(dock.pid, "dock", dock.job.h);
    std::ofstream rows("i91-observe/controls.csv");
    rows.exceptions(std::ios::failbit | std::ios::badbit);
    rows << "round,elapsed_us,handles,gdi,user,threads,private_mib\n";
    std::array<Reading, 6> points{};
    for (unsigned i = 0; i < points.size(); ++i) {
        const auto start = Clock::now();
        dock.send(clock, WM_KEYDOWN, VK_RETURN);
        dock.send(calendar, WM_KEYDOWN, i % 2 ? VK_PRIOR : VK_NEXT);
        dock.post(WM_KEYDOWN, VK_F8);
        const auto center = popup(L"控制中心");
        verifyRegion(center);
        dock.send(center, WM_CLOSE, 0);
        awaitState([&] { return !IsWindowVisible(center); }, "control center not dismissed");
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();
        pump(400);
        std::printf("I9.1 status=%u clock=%d calendar=%d surface=%d ready=%d blocked=%d cap=%llu epoch=%llu reads=%llu joined=%llu\n", i, int(IsWindowVisible(clock)),int(IsWindowVisible(calendar)),int(IsWindowVisible(dock.surface)),int(dock.prop(L"TestI91Ready")!=0),int(dock.prop(L"TestI91BlockedWidget")!=0),dock.prop(L"TestCaptureEpoch"),dock.prop(L"TestLiveEpoch"),dock.prop(L"TestFrameReads"),dock.prop(L"TestJoined"));
        std::printf("I9.1 capture reason=%llu hr=%llu flags=%llu elapsed=%llu\n",dock.prop(L"stopcode"),dock.prop(L"stophr"),dock.prop(L"stopflags"),GetTickCount64()-dock.prop(L"stoptime"));
        std::printf("I9.1 detail=%llu clock=%d calendar=%d a=%llu e=%llu success=%llu\n",dock.prop(L"surfaceFlags"),int((HWND)dock.prop(L"badWidget")==clock),int((HWND)dock.prop(L"badWidget")==calendar),dock.prop(L"badMode"),dock.prop(L"badError"),dock.prop(L"read"));
        require(IsWindowVisible(clock) && IsWindowVisible(calendar) && IsWindowVisible(dock.surface), "live failed");
        auto& r = points[i];
        r = main.sample();
        rows << i+1 << ',' << us << ',' << r.handles << ',' << r.gdi << ',' << r.user << ','
             << r.threads << ',' << r.mib << '\n';
    }
    rows.close();
    const auto growth = [&](auto field) {
        for (size_t i = 2; i < points.size(); ++i)
            if (points[i].*field <= points[i-1].*field) return false;
        return true;
    };
    require(!growth(&Reading::handles) && !growth(&Reading::gdi) && !growth(&Reading::user) &&
            !growth(&Reading::threads), "sustained resource growth");
}

void run(const fs::path& path, bool pair, unsigned round)
{
    const bool full = round != 0;
    const std::string id = full ? "tree-" + std::to_string(round) : pair ? "tree-pair" : "tree";
    const std::string prefix = "i91-observe/" + id;
    std::ofstream out(prefix + ".csv"), summary(prefix + "-summary.csv");
    for (auto* file : {&out, &summary}) {
        file->exceptions(std::ios::failbit | std::ios::badbit);
        file->precision(12);
    }
    out << "scene,round,index,seconds,role,cpu_delta_100ns,private_mib,handles,gdi,user,threads,cpus\n";
    summary << "round,guard,satellite,off_seconds,off_machine_cpu_pct,warm_seconds,seconds,intervals,"
               "tree_cpu_pct,mean_private_mib,peak_private_mib,exit_clean\n";
    const auto off = Cpu::now();
    const auto start = Clock::now();
    do { pump(full ? 1000u : 200u); } while (Clock::now() - start < (full ? 600s : 2s));
    const auto offTime = Seconds(Clock::now()-start).count();
    const auto offCpu = Cpu::now().percent(off);
    const Profile profile(L"-Tree");
    Totals result;
    DWORD guard{};
    const int warmup = full ? 120 : 2;
    {
        require(SetEnvironmentVariableW(L"VITRA_TEST_DISPLAY_PAIR", nullptr) &&
                SetEnvironmentVariableW(L"VITRA_SYNTHETIC_RECOVERY", L"1") &&
                SetEnvironmentVariableW(L"VITRA_TEST_STATIC_EDGE", L"1"), "fixture configuration");
        ShellFixture fixture(path.c_str());
        // Let the product persist a fresh layout before seeding the fixed
        // workload. A legacy pin file alone selects the migration path.
        {
            Child initial(path.c_str(), profile, true);
            initial.ready(profile);
            initial.wait([&] { return fixture.guarded() && initial.value(L"TestI91Ready") &&
                                      fs::is_regular_file(profile.settings / L"desktop.v1"); },
                         "initial guarded layout missing");
            initial.finish();
        }
        require(!fixture.guardPid() && fs::is_empty(fixture.dir) && profile.settled(),
                "initial guard did not retire");
        Handle file(CreateFileW((profile.settings / L"dock-v1.txt").c_str(), GENERIC_WRITE, 0, nullptr,
                                CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        constexpr char pins[] = "1\n2\n3\n4\n5\n6\n7\n8\n";
        DWORD written{};
        require(file.h != INVALID_HANDLE_VALUE && WriteFile(file.h, pins, sizeof(pins)-1, &written, nullptr)
                && written == sizeof(pins)-1, "cannot seed 8-pin profile");
        CloseHandle(file.h);
        file.h = nullptr;
        require(SetEnvironmentVariableW(L"VITRA_TEST_DISPLAY_PAIR", pair ? L"1" : nullptr), "fixture topology");
        Dock dock;
        dock.start(path, profile, pair);
        if (pair) awaitState([&] { return dock.prop(L"TestSatelliteReady") == 1; }, "satellite not ready");
        std::printf("pre-guard pair=%u ready=%d guard=%d\n", unsigned(pair), int(dock.prop(L"TestI91Ready") != 0), int(fixture.guarded()));
        awaitState([&] { return dock.prop(L"TestI91Ready") && fixture.guarded(); }, "guard not armed after restart");
        awaitState([&] { return fixture.guarded() && (guard = fixture.guardPid()) != 0; }, "missing guard");
        dock.live();
        result = observe(dock, guard, pair, full ? 600 : 6, warmup, round, [&] {
            return fixture.guarded() && fixture.guardPid() == guard;
        }, out);
        if (!pair && !full) controls(dock);
        dock.finish();
    }
    require(dock_fixture::clearProfile(profile.root, profile.tag), "unsafe or unfinished profile");
    out.close();
    summary << round << ',' << !!guard << ',' << pair << ',' << offTime << ',' << offCpu << ','
            << warmup << ',' << result.elapsed << ',' << result.intervals << ',' << result.cpu << ','
            << result.average << ',' << result.peak << ",1\n";
    summary.close();
    std::printf("I9.1 %s guard=%d satellite=%d control_machine_cpu_pct=%.4f seconds=%.3f "
                "tree_cpu_pct=%.5f mean_private_mib=%.4f peak_private_mib=%.4f residual_members=0\n",
                id.c_str(), !!guard, pair, offCpu, result.elapsed, result.cpu, result.average, result.peak);
    if (full) require(guard && offTime >= 600 && result.elapsed >= 600 && result.cpu <= .5 &&
                      result.average <= 150., "process tree idle budget");
}
} // namespace

int wmain(int argc, wchar_t** argv) try
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    require(argc == 3 || argc == 4, "usage: synthetic executable and --smoke or --round 1/2/3");
    const auto path = fs::canonical(argv[1]);
    require(path.filename() == L"VitraDockSynthetic.exe" && fs::is_regular_file(path), "expected synthetic image");
    fs::create_directories("i91-observe");
    if (argc == 3 && std::wstring_view(argv[2]) == L"--smoke") {
        run(path, false, 0);
    } else {
        require(argc == 4 && std::wstring_view(argv[2]) == L"--round" && wcslen(argv[3]) == 1 &&
                argv[3][0] >= L'1' && argv[3][0] <= L'3', "invalid round");
        run(path, false, unsigned(argv[3][0] - L'0'));
    }
    return 0;
} catch (const std::filesystem::filesystem_error&) {
    std::fputs("I9.1 tree: private filesystem error\n", stderr);
    return 1;
} catch (const std::exception& ex) {
    std::fprintf(stderr, "I9.1 tree: %s\n", ex.what());
    return 1;
}
