// A real Displays channel and satellite. The visual, worker and held receipt
// are the existing I6 test fixture. Neither process opens a capture source.
#include "fixture.h"
#include "profile_directory.h"
#include "vitra_preferences.h"
#include "../../e13/r/display_replay.h"

namespace {
using namespace vitra::dock;
using namespace vitra::e15;
using namespace vitra::e15::r;
using namespace vitra::e15::r::test;
using display_replay::Timeline;

uint64_t key{};
bool attached = true;
std::vector<Screen> scan()
{
    auto screens = displays();
    screens[1].key = screens[1].paths[0].interfaceKey = key;
    if (!attached) screens.pop_back();
    return screens;
}

LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l)
{
    if (msg == WM_CLOSE || msg == Displays::stopForPresentation) return 0;
    return DefWindowProcW(hwnd, msg, w, l);
}

void pump()
{
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    Sleep(5);
}

// Only the Displays group toggle, never a layout or real user preference.
int32_t __cdecl group(uint32_t kind, const uint8_t*, uint32_t n, const uint8_t*, uint32_t m)
{
    return kind == VG_DISPLAYS && ((n == 0 && m == 8) || (n == 8 && m == 0));
}

void exercise(HWND input)
{
    key = uint64_t(GetCurrentProcessId()) << 32;
    vg_register_preferences(group);
    Displays screens(scan);
    check(screens.start(input) && screens.configure(), "start isolated group");
    const Timeline control{input};
    const auto until = [&](auto done, const char* why) {
        const auto limit = GetTickCount64() + 8000;
        for (;;) {
            pump();
            const auto s = screens.poll(true);
            if (done(s)) return s;
            check(GetTickCount64() < limit, why);
        }
    };
    const auto panel = [&] { return HWND(GetPropW(input, L"R4Panel")); };
    const auto pending = [](const Displays::Report& s) {
        return s.total == 2 && s.stopped == 1 && s.pending == L"B";
    };
    check(SetPropW(input, L"R4Grant", input) && control.holdReceipt(), "gate receipt");
    until([&](const auto& s) { return s.ready == 1 && panel() &&
        GetPropW(panel(), L"R4Started") == input; }, "fixture did not start");
    const auto first = panel();
    const auto visual = HWND(GetPropW(first, L"R4Surface"));
    check(visual && IsWindowVisible(visual), "visual missing");

    Writer writer;
    Editor editor(std::ref(writer));
    auto ctx = initial;
    ctx.topology = screens.topology().revision;
    check(editor.load(ctx, screens.topology(), {}) == Result::Accepted, "editor load");
    EditorWindow view(editor, {[] { return 1ull; }, {}, [&] { screens.present(true); }});
    const auto hwnd = view.create(input);
    check(hwnd && editor.add(1, Surface::Clock,11) && editor.begin(1, {120,140}, {}) &&
          editor.update({300,300}), "active drag");
    const auto began = GetTickCount64();
    SendMessageW(hwnd, WM_KEYDOWN, VK_F4, 0);
    check(!editor.active() && !editor.dragging() && !editor.dirty() && !writer.calls &&
          !IsWindow(hwnd), "F4 left a draft");
    until([&](const auto& s) {
        return pending(s) && Timeline::waiting(first) && GetPropW(first, L"R4Retired") == input;
    }, "retire before acknowledgement");
    const auto elapsed = GetTickCount64() - began;
    check(!IsWindow(visual) && elapsed < 2000, "late visual teardown");
    const LONG old = Timeline::waiting(first);
    screens.present(false);
    screens.present(true);
    check(control.inject(old) && control.holdExit(first), "inject prior generation");
    until([&](const auto& s) {
        check(pending(s), "stale ack counted");
        return Timeline::attempted(first) == old && Timeline::waiting(first) != old;
    }, "late reply attempt");
    attached = false;
    screens.refresh(true);
    until([&](const auto& s) { return !s.ready && pending(s) && Timeline::closing(first); },
          "predecessor close");
    attached = true;
    screens.refresh(true);
    check(RemovePropW(input, L"R4Panel") == first && pending(screens.poll(true)), "duplicate owner");
    control.releaseExit();
    until([&](const auto& s) {
        check(pending(s), "old stop covered new process");
        return s.ready && panel() && Timeline::attempted(panel()) == old && Timeline::waiting(panel());
    }, "replacement did not inherit stop");
    const auto next = panel();
    const auto current = Timeline::waiting(next);
    check(!IsWindow(first) && current != old && !GetPropW(next, L"R4Started") &&
          !GetPropW(next, L"R4Surface"), "grant or window survived reconnect");
    const auto timeout = until([&](const auto& s) {
        check(pending(s), "held receipt counted");
        return s.timeout;
    }, "timeout missing");
    check(timeout.text().find(L"未确认") != std::wstring::npos, "timeout misreported");
    control.clearInjection();
    control.releaseReceipt();
    const auto ack = until([](const auto& s) {
        return s.total == 2 && s.stopped == 2 && !s.timeout && s.pending.empty();
    }, "valid receipt lost");
    screens.present(false);
    until([&](const auto& s) { return !s.total && GetPropW(next, L"R4Released") == input; },
          "did not release current round");
    check(!GetPropW(next, L"R4Surface") && !GetPropW(next, L"R4Started"), "release restarted old source");
    DWORD pid{};
    GetWindowThreadProcessId(next, &pid);
    const auto child = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    check(child && screens.configure(), "close group");
    DWORD code{};
    check(WaitForSingleObject(child, 4000) == WAIT_OBJECT_0 && GetExitCodeProcess(child, &code) &&
          !code && !IsWindow(next), "satellite residue");
    CloseHandle(child);
    screens.poll(true, false);
    std::printf("R2 F4: clear_ms=%llu old=%ld new=%ld timeout=%u/%u current=%u/%u residual_windows=0\n",
                elapsed, old, current, timeout.stopped, timeout.total, ack.stopped, ack.total);
}
} // namespace

int main()
{
    // No profile root. The preference callback accepts the group switch only.
    if (!SetEnvironmentVariableW(L"LOCALAPPDATA", L"")) return 1;
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = proc;
    wc.lpszClassName = L"VitraDockPanel";
    if (!RegisterClassW(&wc)) return 2;
    const auto input = CreateWindowExW(0, wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1,
                                       nullptr, nullptr, wc.hInstance, nullptr);
    if (!input) return 3;
    if (displayKey()) {
        key = displayKey();
        Displays screens(scan);
        if (!screens.start(input)) return 4;
        return display_replay::satellite(input, HWND(displaySelector().owner), screens, false, pump);
    }
    exercise(input);
    DestroyWindow(input);
}
