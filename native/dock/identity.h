#pragma once

#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <string>
#include <string_view>

namespace vitra::dock::identity {

inline bool same(std::wstring_view a, std::wstring_view b)
{
    return a.size() == b.size() && (a.empty() ||
           CompareStringOrdinal(a.data(), int(a.size()), b.data(), int(b.size()), TRUE) == CSTR_EQUAL);
}

// Operate on the full path returned by Windows. Avoid opening files, resolving
// links or contacting a network share on the UI thread. Comparison is ordinal.
inline std::wstring imagePath(std::wstring path)
{
    std::replace(path.begin(), path.end(), L'/', L'\\');
    if (same(std::wstring_view(path).substr(0, 8), L"\\\\?\\UNC\\")) path.replace(0, 8, L"\\\\");
    else if (path.starts_with(L"\\\\?\\") && path.size() >= 7 && path[5] == L':' && path[6] == L'\\')
        path.erase(0, 4);
    return std::filesystem::path(path).lexically_normal().native();
}

// A window can publish any model ID. Scope it to the system-supplied package
// or normalized executable path. Neither can contain the '|' separator.
inline std::wstring groupKey(std::wstring_view file, std::wstring_view model, std::wstring_view package)
{
    std::wstring key = package.empty() ? L"path:" : L"package:";
    key.append(package.empty() ? file : package);
    return key.append(L"|").append(model);
}

// An executable that hosts unrelated clients cannot identify an application
// without an explicit model ID. Its anonymous windows get independent groups.
inline bool sharedHost(std::wstring_view file)
{
    const auto name = file.substr(file.find_last_of(L"\\/") + 1);
    for (auto host : {L"ApplicationFrameHost.exe", L"rundll32.exe", L"dllhost.exe", L"svchost.exe",
                      L"wscript.exe", L"cscript.exe", L"mshta.exe", L"mmc.exe", L"conhost.exe",
                      L"java.exe", L"javaw.exe", L"explorer.exe"})
        if (same(name, host)) return true;
    return false;
}

} // namespace vitra::dock::identity
