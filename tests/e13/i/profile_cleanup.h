#pragma once
#include <windows.h>
#include <filesystem>
#include <string>

namespace dock_fixture {
// Opening the shell picker/index can also populate the child's LOCALAPPDATA
// outside Vitra. Only clean the exact per-run directory after the child exits.
inline bool clearProfile(const std::filesystem::path& root, const std::wstring& tag)
{
    namespace fs = std::filesystem;
    const auto parent = fs::canonical(fs::current_path());
    if (tag.empty() || root.filename() != tag || !fs::is_directory(root) || fs::canonical(root) != parent / tag ||
        (GetFileAttributesW(root.c_str()) & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (GetFileAttributesW(entry.path().c_str()) & FILE_ATTRIBUTE_REPARSE_POINT) return false;
        const auto relative = entry.path().lexically_relative(root);
        if (relative.empty() || *relative.begin() != L"Vitra") continue;
        const auto name = entry.path().filename();
        if (name.extension() == L".pending" || name.extension() == L".tmp" ||
            name == L"dock-startup.lock") return false;
    }
    return fs::remove_all(root) != 0 && !fs::exists(root);
}
} // namespace dock_fixture
