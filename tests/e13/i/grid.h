#pragma once
// Shares dock_window.cpp's isolated child, bounded messages and no-launch sentinel.
void gridScenario(const wchar_t* executable)
{
    namespace fs = std::filesystem;
    require(fs::path(executable).filename() == L"VitraDockSynthetic.exe", "expected synthetic Dock");
    require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "grid COM");
    struct Apartment { ~Apartment() { CoUninitialize(); } } apartment;
    const auto tag = std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    const auto root = fs::canonical(fs::current_path()) / (L"VitraGrid-" + tag);
    const auto programs = root / L"Programs", profile = root / L"Vitra";
    const auto file = profile / L"layout.v1", pending = root / L"other-instance.v1";
    require(fs::create_directory(root) && fs::create_directory(programs) && fs::create_directory(profile) &&
            SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str()) &&
            SetEnvironmentVariableW(L"VITRA_TEST_PROGRAMS", programs.c_str()), "private grid profile");
    const auto name = L"Local\\VitraRepair-grid-" + tag;
    struct Guard { HANDLE signal; ~Guard() { if (signal) CloseHandle(signal); } };
    Guard guard{CreateEventW(nullptr, TRUE, FALSE, name.c_str())};
    require(guard.signal && GetLastError() != ERROR_ALREADY_EXISTS &&
            SetEnvironmentVariableW(L"VITRA_TEST_REPAIR_EVENT", name.c_str()), "grid sentinel");
    wchar_t self[1024]{};
    const auto n = GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
    require(n && n < ARRAYSIZE(self), "grid target");
    const auto code = programs / L"Visual Studio Code.lnk", wechat = programs / L"微信开发者工具.lnk";
    dock_fixture::shortcut(code, root, self, L"--code");
    dock_fixture::shortcut(wechat, root, self, L"--wechat");
    std::string saved;
    for (bool second : {false, true}) {
        // Level nine is outside the real Programs scan budget.
        auto deep = programs;
        if (second) {
            for (int i = 0; i < 9; ++i) deep /= L"z";
            require(fs::create_directories(deep), "prepare partial catalog");
        }
        withInstance(executable, true, [&](const PROCESS_INFORMATION& child) {
            const auto panel = solidPanel(child);
            HWND grid{};
            const auto control = [&](int id) { return GetDlgItem(grid, id); };
            const auto shown = [&](int id) { return IsWindowVisible(control(id)) != FALSE; };
            const auto label = [&](int id) {
                wchar_t text[128]{};
                send(control(id), WM_GETTEXT, ARRAYSIZE(text), reinterpret_cast<LPARAM>(text));
                return std::wstring(text);
            };
            const auto query = [&](const wchar_t* text) {
                send(control(101), WM_SETTEXT, 0, reinterpret_cast<LPARAM>(text));
            };
            const auto open = [&](bool complete) {
                require(PostMessageW(panel, WM_KEYDOWN, VK_F6, 0), "grid F6");
                waitFor(child.hProcess, [&] {
                    grid = visible(child.dwProcessId, L"VitraDockLauncher");
                    return grid && GetWindow(grid, GW_OWNER) == panel && shown(101) && (!complete || shown(107));
                }, "grid did not reopen with expected catalog");
            };
            const auto preview = [&] {
                send(control(107), BM_CLICK, 0, 0);
                require(shown(103) && label(103) == L"应用分类" && shown(104) &&
                        !fs::exists(file), "preview missing or prematurely persisted");
            };
            const auto lateApply = [&] {
                send(grid, WM_COMMAND, MAKEWPARAM(103, BN_CLICKED), reinterpret_cast<LPARAM>(control(103)));
                require(!fs::exists(file), "stale classification wrote layout");
            };
            const auto refresh = [&] {
                // Use the launcher's own key route, not the owner's open command.
                send(control(101), WM_KEYDOWN, VK_F6, 0);
                require(IsWindowVisible(grid) && GetWindow(grid, GW_OWNER) == panel, "F6 closed the live grid");
            };
            if (second) {
                open(false);
                query(L"Visual Studio Code");
                waitFor(child.hProcess, [&] { return shown(110) && label(110) == L"Visual Studio Code"; },
                        "partial results unavailable");
                query(L"");
                require(!shown(107) && !shown(103), "partial catalog allowed edits");
                send(grid, WM_COMMAND, MAKEWPARAM(107, BN_CLICKED), reinterpret_cast<LPARAM>(control(107)));
                lateApply();
                send(grid, WM_CLOSE, 0, 0);
                while (deep != programs) {
                    require(fs::remove(deep), "restore complete catalog");
                    deep = deep.parent_path();
                }
                open(true);
                preview();
                query(L"微信开发者工具");
                require(!shown(103) && label(110) == L"微信开发者工具", "search retained classification");
                lateApply();
                query(L"");
                preview();
                send(grid, WM_CLOSE, 0, 0);
                lateApply();
                std::puts("Dock grid: partial search, completed rescan, query and close invalidation passed");
            }
            open(true);
            preview();
            if (!second) {
                send(control(103), BM_CLICK, 0, 0);
                saved = prefix(file);
                require(!saved.empty() && saved.size() == fs::file_size(file) && shown(104) &&
                        label(104) == L"撤销", "first instance did not save classification");
            } else {
                // The shared layout lock is held by this process. Exercise
                // the real Rust writer and verify the failed edit has no undo.
                HANDLE lock = CreateFileW((profile / L"layout.v1.lock").c_str(), GENERIC_READ, 0, nullptr,
                                          OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                require(lock != INVALID_HANDLE_VALUE, "layout lock unavailable");
                send(control(103), BM_CLICK, 0, 0);
                CloseHandle(lock);
                require(!fs::exists(file) && shown(107) && !shown(104), "locked layout saved or gained undo");
                preview();
                // Lose completeness while a preview is live. A newly added
                // row proves F6 performed a real new scan, not a cache hit.
                auto nested = programs;
                for (int i = 0; i < 9; ++i) nested /= L"z";
                require(fs::create_directories(nested), "truncate replacement scan");
                dock_fixture::shortcut(programs / L"New Grid Entry.lnk", root, self, L"--new");
                refresh();
                lateApply();
                query(L"New Grid Entry");
                waitFor(child.hProcess, [&] { return shown(110) && label(110) == L"New Grid Entry"; },
                        "live grid did not publish new partial catalog");
                query(L"");
                require(!shown(107) && !shown(103), "partial refresh retained layout edits");
                while (nested != programs) {
                    require(fs::remove(nested), "restore refreshed directory");
                    nested = nested.parent_path();
                }
                query(L"Visual Studio Code");
                refresh();
                waitFor(child.hProcess, [&] { return shown(110) && label(110) == L"Visual Studio Code"; },
                        "refreshed grid lost selection");
                require(label(101) == L"Visual Studio Code", "F6 lost the query");
                query(L"");
                require(shown(107), "complete refresh did not restore writer");
                preview();
                std::puts("Dock grid: Rust lock contention, live partial rescan, query and writer recovery passed");
                // Foreground changes dismiss the launcher. Publish the first
                // process's actual sealed commit between preview and Apply.
                fs::rename(pending, file);
                send(control(103), BM_CLICK, 0, 0);
                require(prefix(file) == saved && shown(107) && !shown(104) && label(103) == L"移动",
                        "stale writer overwrote layout or left undo");
                refresh();
                waitFor(child.hProcess, [&] { return shown(107); }, "F6 did not reload after conflict");
                send(control(107), BM_CLICK, 0, 0);
                require(shown(107) && label(103) == L"移动" && prefix(file) == saved,
                        "F6 did not reload committed groups");
                bool group{};
                for (int id = 110; id < 134 && shown(id); ++id)
                    if (label(id) == L"开发") group = true;
                require(group, "saved development folder missing");
                std::puts("Dock grid: sealed competing commit, rollback and F6 group reload passed");
            }
            require(!GetPropW(panel, L"TestConsentRequests") && PostMessageW(panel, WM_CLOSE, 0, 0),
                    "unexpected capture or close failure");
            DWORD exit{};
            require(WaitForSingleObject(child.hProcess, 5000) == WAIT_OBJECT_0 &&
                    GetExitCodeProcess(child.hProcess, &exit) && !exit &&
                    WaitForSingleObject(guard.signal, 0) == WAIT_TIMEOUT && !fs::exists(profile / L"launcher.v1"),
                    "grid exit, accidental launch or history write");
        });
        if (!second) fs::rename(file, pending);
    }
    require(!fs::exists(pending) && prefix(file) == saved &&
            dock_fixture::clearProfile(root, L"VitraGrid-" + tag), "unexpected grid residue");
}
