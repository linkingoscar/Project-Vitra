// Round-trip the real encrypted layout with two private instances. Never
// enumerate installed apps, create a profile in LOCALAPPDATA or launch a file.
#include "launcher/layout_store.h"
#include <cstdio>
#include <fstream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using vitra::dock::AppEntry;
using vitra::dock::launcher::loadLayout;

std::vector<uint8_t> current;
bool busy{};
int32_t __cdecl replace(uint32_t kind, const uint8_t* before, uint32_t beforeLen,
                        const uint8_t* after, uint32_t afterLen)
{
    if (kind != VG_LAYOUT || busy || !after || !afterLen || afterLen > 96 * 1024 ||
        beforeLen != current.size() || (beforeLen && (!before || !std::equal(current.begin(), current.end(), before))))
        return 0;
    current.assign(after, after + afterLen);
    return 1;
}

void require(bool ok, const char* why)
{
    if (!ok) throw std::runtime_error(why);
}

void exercise()
{
    const auto root = fs::temp_directory_path() / (L"vitra-layout-" + std::to_wstring(GetCurrentProcessId()) +
                                                   L"-" + std::to_wstring(GetTickCount64()));
    require(fs::create_directory(root), "private fixture");
    const auto file = root / L"layout.v1";
    struct Cleanup {
        fs::path path;
        ~Cleanup() {
            vg_register_preferences(nullptr);
            std::error_code ec;
            fs::remove(path / L"layout.v1", ec);
            fs::remove(path, ec);
        }
    } cleanup{root};
    const auto sync = [&] {
        std::ofstream output(file, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(current.data()), std::streamsize(current.size()));
        require(output.good(), "fixture save");
    };
    vg_register_preferences(replace);
    std::vector<AppEntry> apps;
    for (int i = 0; i < 2048; ++i)
        apps.push_back({L"同名", L"fixture:" + std::to_wstring(i)});
    auto first = loadLayout(root, apps);
    require(first && first->move(2047, 0) && current.size() < 1024, "sparse page move");
    sync();
    auto stale = loadLayout(root, apps);
    require(stale && stale->tiles().front().id == apps.back().source && !stale->canUndo(),
            "restart or undo persisted");
    require(first->merge(1, 0, L"group:1", L"工作 🚀") && first->rename(0, L"多屏"),
            "cross-page merge or rename");
    sync();
    const auto grouped = current;
    require(!stale->move(0, 1) && current == grouped && !stale->canUndo(), "stale writer");
    apps[0].label = L"新标题";
    auto reopened = loadLayout(root, apps);
    require(reopened && reopened->tiles()[0].folder && reopened->tiles()[0].name == L"多屏" &&
            reopened->entries(0).at(1).label == L"新标题", "group labels did not resolve on restart");
    busy = true;
    require(!first->undo() && first->canUndo() && !reopened->extract(0, 1, 1) &&
            current == grouped && reopened->tiles()[0].folder, "write failure lost view or undo");
    busy = false;
    require(first->undo() && first->tiles()[0].name == L"工作 🚀", "retry lost previous group name");
    sync();
    const auto restarted = loadLayout(root, apps);
    require(restarted && restarted->tiles()[0].name == L"工作 🚀", "undo did not persist");
    require(!loadLayout(root, std::span(apps).first(30)), "partial catalog erased missing targets");
    const auto saved = current;
    std::vector<vitra::dock::launcher::Placement> oversized;
    for (size_t i = 0; i < 64; ++i)
        oversized.push_back({i, {std::wstring(1000, L'x')}});
    auto revision = saved;
    require(!vitra::dock::launcher::layout_store::save(oversized, revision) &&
            revision == saved && current == saved, "oversized patch replaced previous layout");
    fs::resize_file(file, 2);
    require(!loadLayout(root, apps) && current == saved && fs::file_size(file) == 2,
            "truncated layout treated as blank");
}
}

int main()
{
    try {
        exercise();
        std::puts("E13 layout: encrypted sparse move, group, rename, conflict, retry and restart passed");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "E13 layout: %s\n", e.what());
        return 1;
    }
}
