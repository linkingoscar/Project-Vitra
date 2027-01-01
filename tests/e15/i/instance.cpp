// Only launch the synthetic host with private profiles. No global input,
// Explorer tray interaction or desktop capture is required for activation.
#include "host_fixture.h"

namespace {
using namespace desktop_fixture;

void duplicate(const wchar_t* path, const Profile& profile, const Child& owner, bool presentation,
               bool releaseNow = false)
{
    const auto before = owner.value(L"TestActivationCount");
    owner.checkSolid(before);
    // A before/after directory snapshot alone misses a transient startup
    // lock and a pending marker cleared again by a second initializer.
    struct Watch {
        HANDLE change;
        ~Watch() { if (change != INVALID_HANDLE_VALUE) FindCloseChangeNotification(change); }
    } watch{FindFirstChangeNotificationW(profile.settings.c_str(), FALSE,
              FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE)};
    require(watch.change != INVALID_HANDLE_VALUE, "cannot watch private settings");
    // Use --solid in normal operation. During F4 repeat the default launch,
    // which would otherwise request permission from a fresh instance.
    Child again(path, profile, !presentation);
    again.finish();
    if (releaseNow) {
        // Exit as soon as the second process has posted its intent, even
        // when the next 200 ms UI state check has not happened yet.
        owner.post(WM_KEYDOWN, VK_F4);
        owner.wait([&] { return !owner.caption(L"已停采 1/1"); }, "could not leave presentation");
    }
    using vitra::ActivationResult;
    owner.wait([&] { return owner.value(L"TestActivationStage") == UINT_PTR(ActivationResult::Received) ||
                            owner.value(L"TestActivationCount") > before; }, "no wake received");
    owner.wait([&] { return owner.value(L"TestActivationCount") > before; }, "activation routing stalled");
    const auto outcome = ActivationResult(owner.value(L"TestActivationResult"));
    require(outcome != ActivationResult::Expired, "expired activation signal");
    require(outcome != ActivationResult::Fullscreen, "fullscreen blocked activation");
    require(outcome != ActivationResult::Busy, "Dock interaction blocked activation");
    require(outcome == (presentation ? ActivationResult::Protected : ActivationResult::Focus),
            presentation ? "F4 did not block focus" : "host protection blocked activation");
    owner.checkSolid(before + 1);
    require(!presentation || releaseNow || owner.caption(L"已停采 1/1"), "activation released presentation");
    require(WaitForSingleObject(watch.change, 0) == WAIT_TIMEOUT && profile.settled(),
            "duplicate touched startup or profile files");
}

void exercise(const wchar_t* path)
{
    require(fs::path(path).filename() == L"VitraDockSynthetic.exe", "expected the synthetic Dock");
    require(SetEnvironmentVariableW(L"VITRA_TEST_TRAY", L"1") != FALSE, "cannot isolate tray");
    const Profile a(L"-A"), b(L"-B");
    {
        Child first(path, a, true);
        first.ready(a);
        duplicate(path, a, first, false);
        std::puts("I7 instance: duplicate exited 0, one focus request, no startup writes or capture");

        Child other(path, b, true);
        other.ready(b);
        duplicate(path, b, other, false);
        first.checkSolid(1);
        first.post(WM_KEYDOWN, VK_F4);
        first.wait([&] { return first.caption(L"已停采 1/1"); }, "presentation did not confirm local stop");
        duplicate(path, a, first, true);
        duplicate(path, a, first, true, true);
        duplicate(path, a, first, false);
        other.checkSolid(1);
        std::puts("I7 instance: F4 blocked activation, no replay on release, new intent accepted, profiles independent");

        first.finish();
        Child replacement(path, a, true);
        replacement.ready(a);
        duplicate(path, a, replacement, false);
        other.checkSolid(1);
        replacement.finish();
        other.finish();
    }
    require(dock_fixture::clearProfile(a.root, a.tag) && dock_fixture::clearProfile(b.root, b.tag),
            "instance cleanup found unfinished startup or locked settings");
    std::puts("I7 instance: clean exit, ownership reacquired, new activation and guarded cleanup passed");
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    try {
        exercise(argv[1]);
    } catch (const fs::filesystem_error& e) {
        std::fprintf(stderr, "I7 instance: private filesystem error %d\n", e.code().value());
        return 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "I7 instance: %s\n", e.what());
        return 1;
    }
}
