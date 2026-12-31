// Use a private Programs folder. Inspect embedded application icons only;
// neither the shortcut nor any installed application is launched.
#include "app_index.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <cstdio>
#include <filesystem>
#include <stdexcept>

namespace {
using namespace vitra::dock;
namespace fs = std::filesystem;

void require(bool ok, const char* why)
{
    if (!ok) throw std::runtime_error(why);
}

void shortcut(const fs::path& link, const std::wstring& program)
{
    Microsoft::WRL::ComPtr<IShellLinkW> shell;
    Microsoft::WRL::ComPtr<IPersistFile> file;
    require(SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(shell.GetAddressOf()))) &&
            SUCCEEDED(shell->SetPath(program.c_str())) && SUCCEEDED(shell.As(&file)) &&
            SUCCEEDED(file->Save(link.c_str(), TRUE)), "fixture shortcut");
}

void exercise()
{
    const std::atomic<bool> stop{true}, run{false};
    require(indexApps(stop).empty(), "cancelled index");
    for (const auto* path : {L"shell:AppsFolder\\X!app", L"shell:AppsFolder\\Missing_abc!App",
                             L"shell:AppsFolder\\Family_suffix!App\\..\\X", L"https://example.invalid",
                             L"\\\\server\\share\\file.exe", L"local.exe"}) {
        require(!packagedLaunch(path) && fileIcon(path, 48).Empty(), "accepted unsupported app source");
    }
    Launch invalid;
    invalid.source = L"shell:AppsFolder\\Missing_abc!App";
    invalid.model = L"Missing_abc!App";
    invalid.args = L"--untrusted";
    require(!startPackaged(invalid), "packaged launch accepted arguments");

    wchar_t system[MAX_PATH]{};
    const auto n = GetSystemDirectoryW(system, ARRAYSIZE(system));
    require(n && n < ARRAYSIZE(system), "system directory");
    std::wstring program;
    for (const auto* file : {L"\\Taskmgr.exe", L"\\notepad.exe", L"\\cmd.exe"}) {
        auto exe = std::wstring(system) + file;
        const auto icon = fileIcon(exe, 64);
        if (icon.Empty()) continue;
        require(icon.width == 64 && icon.height == 64 && icon.ByteSize() == 64 * 64 * 4, "icon size");
        bool visible = false;
        for (size_t i = 3; i < icon.ByteSize(); i += 4) visible |= icon.Bytes()[i] != 0;
        if (!visible) continue;
        program = exe;
        break;
    }
    require(!program.empty() && fileIcon(program, 0).Empty() &&
            fileIcon(program, 257).Empty(), "missing program icon or incorrect size limits");

    const auto root = fs::temp_directory_path() / (L"vitra-index-" + std::to_wstring(GetCurrentProcessId())
                                                  + L"-" + std::to_wstring(GetTickCount64()));
    require(fs::create_directory(root), "fixture root");
    struct Cleanup {
        fs::path root;
        ~Cleanup() {
            std::error_code error;
            for (auto name : {L"Tools\\Item 2.LNK", L"Tools", L"Item 10.lnk", L"Startup\\Ignore.lnk", L"Startup"})
                fs::remove(root / name, error);
            fs::remove(root, error);
        }
    } cleanup{root};
    require(fs::create_directory(root / L"Tools") && fs::create_directory(root / L"Startup"), "fixture folders");
    shortcut(root / L"Tools\\Item 2.LNK", program);
    shortcut(root / L"Item 10.lnk", program);
    shortcut(root / L"Startup\\Ignore.lnk", program);
    const auto entries = vitra::dock::detail::indexPrograms({root.native(), root.native(), L"\\\\remote\\Programs"}, run);
    require(entries.size() == 2 && entries[0].label == L"Item 2" && entries[1].label == L"Item 10",
            "subdirectories, deduplication, Startup filter or natural sorting");
    const auto image = fileIcon(entries[0].source, 48);
    const auto direct = fileIcon(program, 48);
    require(!image.Empty() && image.Bytes() == direct.Bytes() && image.ByteSize() == 48 * 48 * 4,
            "shortcut and program icon mismatch");
    require(fs::remove(entries[0].source) && fileIcon(entries[0].source, 48).Empty(), "deleted shortcut accepted");
}
} // namespace

int main()
{
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    int result = 0;
    try {
        exercise();
        std::puts("Dock application index, shortcut icon, bounds and cancellation passed");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Dock index: %s\n", e.what());
        result = 1;
    }
    CoUninitialize();
    return result;
}
