// Round-trip encrypted layout, icons and history in one private profile.
// Never enumerate installed apps, use LOCALAPPDATA or launch a file.
#include "launcher.h"
#include "launcher/layout_store.h"
#include "visuals.h"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using vitra::dock::AppEntry;
using vitra::dock::launcher::loadLayout;

fs::path profile;
bool busy{};

std::vector<uint8_t> bytes(const fs::path& file)
{
    std::ifstream input(file, std::ios::binary);
    using It = std::istreambuf_iterator<char>;
    return std::vector<uint8_t>(It{input}, It{});
}

// Like dock.launcher, compare the exact on-disk ciphertext in the callback.
// These operations are interleaved on one thread. Rust tests cover file locks.
int32_t __cdecl replace(uint32_t kind, const uint8_t* before, uint32_t beforeLen,
                        const uint8_t* after, uint32_t afterLen)
{
    if (profile.empty() || busy || !after || !afterLen || afterLen > vitra::preferences::maxBytes) return 0;
    const auto name = kind == VG_LAYOUT ? L"layout.v1" : kind == VG_LAUNCHER ? L"launcher.v1" :
                      kind == VG_ICONS ? L"icons.v1" : nullptr;
    if (!name) return 0;
    const auto file = profile / name;
    if (fs::exists(file)) {
        const auto current = bytes(file);
        if (!beforeLen || !before || beforeLen != current.size() ||
            !std::equal(current.begin(), current.end(), before)) return 0;
    } else if (beforeLen) return 0;
    std::ofstream output(file, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char*>(after), afterLen);
    output.close();
    return output.good();
}

void require(bool ok, const char* why)
{
    if (!ok) throw std::runtime_error(why);
}

void privacy(const fs::path& root, std::span<const AppEntry> apps)
{
    using vitra::dock::IconPack;
    using vitra::dock::launcher::Library;
    const auto& source = apps[0].source;
    const auto png = root / L"fixture.png";
    {
        constexpr CLSID encoder{0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
        Gdiplus::Bitmap bitmap(32, 32, PixelFormat32bppARGB);
        require(bitmap.SetPixel(0, 0, Gdiplus::Color(255, 123, 34, 56)) == Gdiplus::Ok &&
                bitmap.Save(png.c_str(), &encoder) == Gdiplus::Ok, "private PNG");
    }

    Library a;
    a.tracking = true;
    require(a.remember(source) && a.save(root), "enable and seed recent history");
    auto b = Library::load(root);
    IconPack icons;
    auto layout = loadLayout(root, apps);
    require(b && b->tracking && b->recent == a.recent && icons.readOverrides(root) &&
            layout && layout->tiles().front().folder, "second instance failed to read profile");

    a.tracking = false;
    a.recent.clear();
    require(a.save(root), "disable and clear history");
    const auto disabled = bytes(root / L"launcher.v1");
    auto next = icons;
    const auto preview = next.preview(source, png.native(), 32);
    require(preview && next.apply(source, *preview) && icons.commitOverrides(std::move(next)) &&
            layout->rename(0, L"资料"), "unrelated edits after history opt-out");
    require(b->remember(apps[1].source) && !b->save(root), "stale writer revived tracking");

    auto history = Library::load(root);
    IconPack restored;
    const auto groups = loadLayout(root, apps);
    require(history && !history->tracking && history->recent.empty() && !history->remember(source) &&
            !disabled.empty() && bytes(root / L"launcher.v1") == disabled, "opt-out did not survive restart");
    require(restored.readOverrides(root) && restored.overrides().at(source) == png.native() &&
            groups && groups->tiles().front().name == L"资料" && groups->entries(0).at(1).source == source,
            "stale history write lost the icon or layout");
    std::puts("History opt-out survived stale append, icon override, layout edit and reload");
}

void missingMember(const fs::path& root, std::span<const AppEntry> apps)
{
    const auto file = root / L"layout.v1";
    const auto previous = bytes(file);
    const auto installed = apps.first(apps.size() - 1);
    require(!loadLayout(root, installed), "unverified catalog accepted missing member");
    auto view = loadLayout(root, installed, true);
    require(view && view->tiles().size() == installed.size() && !view->tiles()[0].folder &&
            view->tiles()[0].id == apps[0].source && bytes(file) == previous, "hidden member changed disk");

    // Use the actual Atrium classifier and writer. A failed application
    // must discard only the preview, leaving the original group recoverable.
    require(view->preview(7) && bytes(file) == previous, "preview wrote to disk");
    busy = true;
    require(!view->applyPreview(7) && !view->previewing() && !view->canUndo() &&
            bytes(file) == previous, "blocked classification did not roll back");
    busy = false;
    require(view->preview(8) && view->applyPreview(8), "apply while a member is absent");
    auto restored = loadLayout(root, apps);
    require(restored && restored->tiles()[0].name == L"资料" &&
            restored->entries(0).at(0).source == apps.back().source &&
            restored->entries(0).at(1).source == apps.front().source &&
            restored->tiles()[2].name == L"开发" && restored->entries(2).at(0).source == apps[2].source &&
            restored->entries(2).at(1).source == apps[3].source, "reinstall lost manual or classified group");
    require(view->undo(), "undo classification");
    restored = loadLayout(root, apps);
    require(restored && restored->tiles()[0].name == L"资料" && !restored->tiles()[2].folder &&
            restored->tiles()[2].id == apps[2].source, "undo lost hidden member or manual group");
    std::puts("Layout: complete catalog, hidden member, classification rollback, reinstall and undo passed");
}

void exercise()
{
    const auto root = fs::canonical(fs::temp_directory_path()) / (L"vitra-layout-" + std::to_wstring(GetCurrentProcessId()) +
                                                   L"-" + std::to_wstring(GetTickCount64()));
    require(fs::create_directory(root), "private fixture");
    const auto file = root / L"layout.v1";
    struct Cleanup {
        fs::path path;
        ~Cleanup() {
            vg_register_preferences(nullptr);
            profile.clear();
            std::error_code ec;
            for (const auto name : {L"layout.v1", L"icons.v1", L"launcher.v1", L"fixture.png"})
                fs::remove(path / name, ec);
            fs::remove(path, ec);
        }
    } cleanup{root};
    profile = root;
    vg_register_preferences(replace);
    std::vector<AppEntry> apps;
    for (int i = 0; i < 2048; ++i)
        apps.push_back({L"同名", L"fixture:" + std::to_wstring(i)});
    apps[0].source = vitra::dock::launcher::builtin(1);
    apps[1].source = vitra::dock::launcher::builtin(2);
    apps[2].source = (root / L"Code.exe").native();
    apps[3].source = (root / L"devenv.exe").native();
    auto first = loadLayout(root, apps);
    require(first && first->move(2047, 0) && fs::file_size(file) < 1024, "sparse page move");
    auto stale = loadLayout(root, apps);
    require(stale && stale->tiles().front().id == apps.back().source && !stale->canUndo(),
            "restart or undo persisted");
    require(first->merge(1, 0, L"group:1", L"工作 🚀") && first->rename(0, L"多屏"),
            "cross-page merge or rename");
    const auto grouped = bytes(file);
    require(!stale->move(0, 1) && bytes(file) == grouped && !stale->canUndo(), "stale writer");
    apps[0].label = L"新标题";
    auto reopened = loadLayout(root, apps);
    require(reopened && reopened->tiles()[0].folder && reopened->tiles()[0].name == L"多屏" &&
            reopened->entries(0).at(1).label == L"新标题", "group labels did not resolve on restart");
    busy = true;
    require(!first->undo() && first->canUndo() && !reopened->extract(0, 1, 1) &&
            bytes(file) == grouped && reopened->tiles()[0].folder, "write failure lost view or undo");
    busy = false;
    require(first->undo() && first->tiles()[0].name == L"工作 🚀", "retry lost previous group name");
    const auto restarted = loadLayout(root, apps);
    require(restarted && restarted->tiles()[0].name == L"工作 🚀", "undo did not persist");
    require(!loadLayout(root, std::span(apps).first(30)), "partial catalog erased missing targets");
    privacy(root, apps);
    missingMember(root, apps);
    const auto saved = bytes(file);
    std::vector<vitra::dock::launcher::Placement> oversized;
    for (size_t i = 0; i < 64; ++i)
        oversized.push_back({i, {std::wstring(1000, L'x')}});
    auto revision = saved;
    require(!vitra::dock::launcher::layout_store::save(oversized, revision) &&
            revision == saved && bytes(file) == saved, "oversized patch replaced previous layout");
    fs::resize_file(file, 2);
    require(!loadLayout(root, apps) && !loadLayout(root, apps, true) && fs::file_size(file) == 2,
            "truncated layout treated as blank");
}
}

int main()
{
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    Gdiplus::GdiplusStartupInput options;
    ULONG_PTR token{};
    if (Gdiplus::GdiplusStartup(&token, &options, nullptr) != Gdiplus::Ok) {
        CoUninitialize();
        return 1;
    }
    int result = 0;
    try {
        exercise();
        std::puts("E13 layout: encrypted sparse move, group, rename, conflict, retry and restart passed");
    } catch (const std::exception& e) {
        std::fprintf(stderr, "E13 layout: %s\n", e.what());
        result = 1;
    }
    Gdiplus::GdiplusShutdown(token);
    CoUninitialize();
    return result;
}
