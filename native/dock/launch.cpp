// Adapted from Atrium Desktop 8fda9ca, native/core/shell:
// app_catalog_rules.h (drive paths, long names, working folder, shortcut keys),
// app_catalog_stamp.cpp (ReadShortcutEntry and property helpers) and
// task_launch.cpp (QuoteArg). MIT, see third-party/atrium/LICENSE.
// Copyright (c) 2026 wynter-yaxley and Atrium Desktop contributors
#include "launch.h"
#include "identity.h"

#include <shlobj.h>
#include <shobjidl.h>
#include <propsys.h>
#include <propkey.h>
#include <wrl/client.h>

namespace vitra::dock {
namespace {
using Microsoft::WRL::ComPtr;
using identity::same;

bool extension(std::wstring_view path, std::wstring_view suffix)
{
    return path.size() > suffix.size() && same(path.substr(path.size() - suffix.size()), suffix);
}

// Only allow local drive paths. Check each component before following the
// next one so that an ordinary-looking parent cannot redirect us to a share.
bool localPath(std::wstring& path, bool directory)
{
    if (path.size() < 3 || path.size() >= 1024 || path.find(L'\0') != std::wstring::npos ||
        !((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) ||
        path[1] != L':' || (path[2] != L'\\' && path[2] != L'/') ||
        path.find_first_of(L":*?\"<>|\r\n", 2) != std::wstring::npos) return false;
    path = identity::imagePath(path);
    if (directory && path.size() > 3 && path.back() == L'\\') path.pop_back();
    const auto drive = GetDriveTypeW(path.substr(0, 3).c_str());
    if (drive != DRIVE_FIXED && drive != DRIVE_REMOVABLE && drive != DRIVE_RAMDISK && drive != DRIVE_CDROM)
        return false;
    for (size_t pos = 3;;) {
        const auto slash = path.find(L'\\', pos);
        const auto prefix = path.substr(0, slash);
        if (prefix.ends_with(L' ') || prefix.ends_with(L'.')) return false;
        const auto flags = GetFileAttributesW(prefix.c_str());
        if (flags == INVALID_FILE_ATTRIBUTES || (flags & FILE_ATTRIBUTE_REPARSE_POINT) ||
            bool(flags & FILE_ATTRIBUTE_DIRECTORY) != (directory || slash != std::wstring::npos)) return false;
        if (slash == std::wstring::npos) break;
        pos = slash + 1;
    }
    // Keep long filenames for matching against QueryFullProcessImageNameW.
    if (path.find(L'~') != std::wstring::npos) {
        wchar_t expanded[1024]{};
        const auto n = GetLongPathNameW(path.c_str(), expanded, ARRAYSIZE(expanded));
        if (n >= ARRAYSIZE(expanded)) return false;
        if (n) path.assign(expanded, n);
    }
    return true;
}

bool expand(std::wstring& path)
{
    if (path.find(L'%') == std::wstring::npos) return true;
    wchar_t expanded[1024]{};
    const auto n = ExpandEnvironmentStringsW(path.c_str(), expanded, ARRAYSIZE(expanded));
    if (!n || n > ARRAYSIZE(expanded)) return false;
    path.assign(expanded, n - 1);
    return true;
}

bool readShortcut(Launch& result)
{
    ComPtr<IShellLinkW> shell;
    ComPtr<IPersistFile> file;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(shell.GetAddressOf()))) ||
        FAILED(shell.As(&file)) || FAILED(file->Load(result.source.c_str(), STGM_READ))) return false;

    ComPtr<IShellLinkDataList> data;
    DWORD flags{};
    if (FAILED(shell.As(&data)) || FAILED(data->GetFlags(&flags)) || (flags & SLDF_RUNAS_USER)) return false;

    // Read stored fields only. Do not call Resolve, search for another file,
    // activate an installer, or execute the link through the shell.
    std::wstring buffer(32768, L'\0');
    if (shell->GetPath(buffer.data(), int(buffer.size()), nullptr, SLGP_RAWPATH) != S_OK) return false;
    result.target = buffer.c_str();
    if (!expand(result.target)) return false;
    buffer[0] = 0;
    if (FAILED(shell->GetArguments(buffer.data(), int(buffer.size())))) return false;
    result.args = buffer.c_str();
    if (result.args.size() >= 2048) return false;
    buffer[0] = 0;
    if (FAILED(shell->GetWorkingDirectory(buffer.data(), int(buffer.size())))) return false;
    result.workdir = buffer.c_str();
    auto& dir = result.workdir;
    const auto first = dir.find_first_not_of(L" \r\n\t");
    if (first == std::wstring::npos) dir.clear();
    else dir = dir.substr(first, dir.find_last_not_of(L" \r\n\t") - first + 1);
    if (dir.size() >= 2 && dir.front() == L'"' && dir.back() == L'"')
        dir = dir.substr(1, dir.size() - 2);
    if (!expand(dir)) return false;

    ComPtr<IPropertyStore> props;
    if (SUCCEEDED(shell.As(&props))) {
        PROPVARIANT value{};
        if (SUCCEEDED(props->GetValue(PKEY_AppUserModel_ID, &value)) &&
            value.vt == VT_LPWSTR && value.pwszVal) result.model = value.pwszVal;
        PropVariantClear(&value);
    }
    return result.model.size() < 132;
}

// Quotes a single command-line argument according to CommandLineToArgvW rules.
std::wstring QuoteArg(const std::wstring& arg)
{
    std::wstring out(1, L'"');
    size_t bs = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            ++bs;
        } else {
            out.append(ch == L'"' ? bs * 2 + 1 : bs, L'\\');
            out.push_back(ch);
            bs = 0;
        }
    }
    return out.append(bs * 2, L'\\') + L'"';
}
} // namespace

bool localProgramFolder(std::wstring& path)
{
    return localPath(path, true) && path.size() > 3;
}

std::optional<Launch> resolveLaunch(const std::wstring& source)
{
    Launch result;
    result.source = source;
    if (!localPath(result.source, false)) return {};
    if (extension(result.source, L".lnk")) {
        if (!readShortcut(result) || !localPath(result.target, false)) return {};
    } else {
        result.target = result.source;
    }
    if (!extension(result.target, L".exe")) return {};
    if (result.workdir.empty()) {
        result.workdir = std::filesystem::path(result.target).parent_path().native();
    } else if (!localPath(result.workdir, true)) return {};
    result.label = std::filesystem::path(result.source).stem().native();
    if (result.label.empty()) return {};
    if (result.label.size() > 63) {
        result.label.resize(63);
        if (IS_HIGH_SURROGATE(result.label.back())) result.label.pop_back();
    }
    return result;
}

bool sameLaunch(const Launch& a, const Launch& b)
{
    // Unlike the search index, do not fold case or drop flags from parameters.
    return same(a.target, b.target) && a.args == b.args &&
           same(a.workdir, b.workdir) && same(a.model, b.model);
}

bool validLaunch(const Launch& launch)
{
    auto current = resolveLaunch(launch.source);
    // For a plain executable a model may be a path-scoped grouping hint from
    // a live window. Only a shortcut has a stored model to revalidate.
    if (current && current->target == current->source) current->model = launch.model;
    return current && sameLaunch(*current, launch);
}

bool startLaunch(const Launch& launch, DWORD* processId, FILETIME* created, const LaunchApproval& approve)
{
    if (!validLaunch(launch) || (approve && !approve())) return false;
    std::wstring line = QuoteArg(launch.target);
    if (!launch.args.empty()) line += L" " + launch.args;
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION child{};
    // An explicit application path avoids shell associations, string parsing
    // of the executable name, PATH lookup and automatic elevation fallback.
    if (!CreateProcessW(launch.target.c_str(), line.data(), nullptr, nullptr, FALSE, 0,
                        nullptr, launch.workdir.c_str(), &startup, &child)) return false;
    FILETIME birth{}, exit{}, kernel{}, user{};
    const bool timed = !created || GetProcessTimes(child.hProcess, &birth, &exit, &kernel, &user);
    if (processId) *processId = timed ? child.dwProcessId : 0;
    if (created) *created = timed ? birth : FILETIME{};
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    return true;
}

} // namespace vitra::dock
