// The only process launched here is a second copy of this test executable.
#include "launch.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <propsys.h>
#include <propkey.h>
#include <wrl/client.h>

#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string_view>

namespace {
using namespace vitra::dock;
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

struct Fixture {
    fs::path directory, source, copy;
    HANDLE event{};
    ~Fixture()
    {
        if (event) CloseHandle(event);
        DeleteFileW(source.c_str());
        DeleteFileW(copy.c_str());
        RemoveDirectoryW(directory.c_str());
    }
};

void shortcut(const Fixture& fixture, const std::wstring& target, const std::wstring& args, bool elevated = false)
{
    ComPtr<IShellLinkW> link;
    require(SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(link.GetAddressOf()))) &&
            SUCCEEDED(link->SetPath(target.c_str())) && SUCCEEDED(link->SetArguments(args.c_str())) &&
            SUCCEEDED(link->SetWorkingDirectory(fixture.directory.c_str())), "cannot set link fields");
    ComPtr<IPropertyStore> store;
    PROPVARIANT model{};
    wchar_t name[] = L"Vitra.Launch.Fixture";
    model.vt = VT_LPWSTR;
    model.pwszVal = name;
    require(SUCCEEDED(link.As(&store)) && SUCCEEDED(store->SetValue(PKEY_AppUserModel_ID, model)),
            "cannot set shortcut app ID");
    if (elevated) {
        ComPtr<IShellLinkDataList> data;
        DWORD flags{};
        require(SUCCEEDED(link.As(&data)) && SUCCEEDED(data->GetFlags(&flags)) &&
                SUCCEEDED(data->SetFlags(flags | SLDF_RUNAS_USER)), "cannot mark link for elevation");
    }
    ComPtr<IPersistFile> file;
    require(SUCCEEDED(link.As(&file)) && SUCCEEDED(file->Save(fixture.source.c_str(), TRUE)), "cannot save link");
}

int child(const std::wstring& token, std::wstring_view arg)
{
    if (!token.starts_with(L"VitraLaunch-") || arg != L"两个 words & spaces" ||
        fs::current_path().filename() != fs::path(token + L" 测试")) return 2;
    HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, (L"Local\\" + token).c_str());
    if (!event) return 3;
    const BOOL signalled = SetEvent(event);
    CloseHandle(event);
    return signalled ? 0 : 4;
}

void exercise()
{
    wchar_t module[1024]{};
    const auto count = GetModuleFileNameW(nullptr, module, ARRAYSIZE(module));
    require(count && count < ARRAYSIZE(module), "missing test executable");
    const auto program = resolveLaunch(module);
    require(program && program->target == program->source && program->args.empty() &&
            validLaunch(*program), "direct executable");
    auto duplicate = *program;
    duplicate.target.replace(duplicate.target.size() - 4, 4, L".EXE");
    require(sameLaunch(*program, duplicate), "case variant split a pin");
    duplicate.args = L"--extra";
    require(!sameLaunch(*program, duplicate) && !validLaunch(duplicate), "injected executable arguments");

    const auto token = L"VitraLaunch-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                       std::to_wstring(GetTickCount64());
    const auto dir = fs::temp_directory_path() / (token + L" 测试");
    require(fs::create_directory(dir), "cannot create private test directory");
    Fixture fixture{dir, dir / L"带参数 App.lnk", dir / L"copy.exe"};
    fixture.event = CreateEventW(nullptr, TRUE, FALSE, (L"Local\\" + token).c_str());
    require(fixture.event && GetLastError() != ERROR_ALREADY_EXISTS, "cannot create private test event");
    require(!resolveLaunch(L"program.exe") && !resolveLaunch(L"C:program.exe") &&
            !resolveLaunch(L"\\\\localhost\\share\\app.exe") && !resolveLaunch(L"https://invalid/app.exe") &&
            !resolveLaunch(L"shell:AppsFolder") && !resolveLaunch(dir.native()) &&
            !resolveLaunch(fixture.copy.native()) && !resolveLaunch(program->target + L":stream.exe") &&
            !resolveLaunch(program->target + L'\0' + L".exe"), "nonlocal or invalid path accepted");

    const auto args = L"--fixture " + token + L" \"两个 words & spaces\"";
    shortcut(fixture, module, args);
    const auto link = resolveLaunch(fixture.source.native());
    require(link && link->label == L"带参数 App" && link->args == args &&
            link->model == L"Vitra.Launch.Fixture" && validLaunch(*link) &&
            fs::equivalent(link->target, module) && fs::equivalent(link->workdir, dir), "link snapshot");
    DWORD pid{};
    FILETIME created{};
    require(startLaunch(*link, &pid, &created) && pid && pid != GetCurrentProcessId() &&
            (created.dwHighDateTime || created.dwLowDateTime) &&
            WaitForSingleObject(fixture.event, 5000) == WAIT_OBJECT_0, "argument, working folder or PID mismatch");

    shortcut(fixture, module, args + L" --different");
    const auto changed = resolveLaunch(fixture.source.native());
    require(changed && !sameLaunch(*link, *changed) && !validLaunch(*link) && !startLaunch(*link),
            "changed shortcut arguments accepted");
    require(CopyFileW(module, fixture.copy.c_str(), TRUE) != FALSE, "cannot prepare changed link target");
    shortcut(fixture, fixture.copy.native(), args);
    const auto moved = resolveLaunch(fixture.source.native());
    require(moved && !sameLaunch(*link, *moved) && !validLaunch(*link), "changed executable accepted");
    require(DeleteFileW(fixture.copy.c_str()) && !validLaunch(*moved), "missing target accepted");
    shortcut(fixture, module, args, true);
    require(!resolveLaunch(fixture.source.native()), "elevated link accepted");
    require(DeleteFileW(fixture.source.c_str()) && !validLaunch(*link), "missing link accepted");
}
} // namespace

int wmain(int argc, wchar_t** argv)
{
    if (argc == 4 && std::wstring_view(argv[1]) == L"--fixture") return child(argv[2], argv[3]);
    if (argc != 1 || FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    int result = 0;
    try {
        exercise();
        std::puts("Dock launch: local executable, shortcut fields, process identity and stale targets passed");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Dock launch: %s\n", error.what());
        result = 1;
    }
    CoUninitialize();
    return result;
}
