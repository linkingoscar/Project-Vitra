// Test only generated pixels, private PNGs and synthetic source identities.
#include "icon_pack.h"
#include "visuals.h"
#include "vitra_preferences.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace {
using namespace vitra::dock;
namespace fs = std::filesystem;

void require(bool ok, const char* reason)
{
    if (!ok) throw std::runtime_error(reason);
}

void png(const fs::path& path, BYTE red, int width = 32)
{
    constexpr CLSID encoder{0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
    Gdiplus::Bitmap bitmap(width, 32, PixelFormat32bppARGB);
    {
        Gdiplus::Graphics graphics(&bitmap);
        require(graphics.Clear(Gdiplus::Color(255, red, 34, 56)) == Gdiplus::Ok, "paint fixture");
    }
    require(bitmap.Save(path.c_str(), &encoder) == Gdiplus::Ok, "encode fixture");
}

BYTE red(const atrium::IconImage& image)
{
    require(image.width == 32 && image.height == 32 && image.ByteSize() == 4096, "missing icon pixels");
    return image.Data()[(16 * 32 + 16) * 4 + 2];
}

BYTE cached(IconCache& cache, const IconSource& source)
{
    const auto deadline = GetTickCount64() + 5000;
    do {
        cache.update(std::span<const IconSource>(&source, 1), 32, GetTickCount64());
        if (!cache.busy()) return red(cache.find(source.app));
        Sleep(1);
    } while (GetTickCount64() < deadline);
    throw std::runtime_error("worker did not deliver pixels");
}

// The native adapter only sees ciphertext. Rust exercises the real writer
// lock, file identity checks and atomic rename in a separate temporary root.
std::vector<uint8_t> persisted;
int32_t __cdecl replaceIcons(uint32_t kind, const uint8_t* before, uint32_t beforeLen,
                             const uint8_t* after, uint32_t afterLen)
{
    if (kind != VG_ICONS || !after || !afterLen || beforeLen != persisted.size() ||
        (beforeLen && (!before || !std::equal(persisted.begin(), persisted.end(), before)))) return 0;
    persisted.assign(after, after + afterLen);
    return 1;
}

void overrides(const fs::path& root, const std::wstring& key, const std::wstring& file)
{
    const auto path = root / L"icons.v1";
    const auto sync = [&] {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output.write(reinterpret_cast<const char*>(persisted.data()), std::streamsize(persisted.size()));
        require(output.good(), "write encrypted fixture");
    };
    IconPack live, stale;
    require(live.readOverrides(root) && stale.readOverrides(root), "first open");
    auto next = live;
    const auto preview = next.preview(key, file, 32);
    require(preview && next.apply(key, *preview), "prepare stored override");
    require(!live.commitOverrides(std::move(next)) && live.overrides().empty(), "unregistered writer mutated overrides");
    vg_register_preferences(replaceIcons);
    require(live.commitOverrides(std::move(next)) && live.canUndo() && !persisted.empty(), "store failed");
    sync();
    auto concurrent = stale;
    const auto other = concurrent.preview(key, file, 32);
    require(other && concurrent.apply(key, *other) && !stale.commitOverrides(std::move(concurrent)) &&
            stale.overrides().empty(), "stale writer replaced valid bytes");
    IconPack fresh;
    require(fresh.readOverrides(root) && fresh.overrides().at(key) == file && !fresh.canUndo(),
            "restart lost override or persisted undo");
    auto back = live;
    require(back.undo() && live.commitOverrides(std::move(back)), "commit undo");
    sync();
    require(stale.readOverrides(root) && stale.overrides().empty(), "undo did not survive restart");
    auto restore = fresh;
    require(restore.restore(key) && !fresh.commitOverrides(std::move(restore)) &&
            fresh.overrides().at(key) == file, "stale restore mutated live icons");
    fs::resize_file(path, 1);
    require(!fresh.readOverrides(root) && fresh.overrides().at(key) == file, "corrupt bytes discarded live overrides");
    vg_register_preferences(nullptr);
    std::puts("Single icons: encrypted restart, stale writer, failed save, undo and damaged file passed");
}

void exercise()
{
    const auto root = fs::canonical(fs::temp_directory_path()) /
        (L"vitra-png-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    require(fs::create_directory(root), "private directory");
    struct Cleanup {
        fs::path path;
        ~Cleanup() { std::error_code ec; fs::remove_all(path, ec); }
    } cleanup{root};
    const auto folder = root / L"pack";
    require(fs::create_directory(folder), "pack directory");
    const auto packed = folder / L"编辑器.png", chosen = root / L"个人.png", other = root / L"另一项.png";
    png(packed, 45);
    png(chosen, 123);
    png(other, 211);
    const auto key = (root / L"A\\编辑器.lnk").native();
    overrides(root, key, chosen.native());
    const auto sibling = (root / L"B\\编辑器.lnk").native();
    const Launch pin{L"编辑器", key, (root / L"bin\\Edit.exe").native(), L"--Profile=Work"};
    IconSource source{16, 101, nullptr, 0, pin.target};
    IconPack pack;
    require(pack.load(folder.native()), "pack");
    pack.decorate(source, pin.label, &pin);
    IconCache cache(loadDecoratedIcon);
    cache.start(nullptr);
    require(cached(cache, source) == 45, "pack first");
    const auto base = source.revision;
    const auto draft = pack.preview(key, chosen.native(), 32);
    require(draft && draft->source() == key && draft->path() == chosen.native() && red(draft->image()) == 123 &&
            pack.overrides().empty() && !pack.apply(sibling, *draft), "preview mutated state or switched source");
    require(pack.apply(key, *draft) && !pack.apply(key, *draft), "apply or replay");
    pack.decorate(source, pin.label, &pin);
    require(source.app == 16 && source.file == pin.target && source.token == 101 && source.revision != base &&
            cached(cache, source) == 123, "override priority, identity or stale cache");
    IconSource launcher{22, 44, nullptr, 0, key};
    pack.decorate(launcher, L"新名字");
    require(red(loadDecoratedIcon(launcher, 32)) == 123, "launcher and pin disagree");
    launcher.file = sibling;
    pack.decorate(launcher, pin.label);
    require(red(loadDecoratedIcon(launcher, 32)) == 45, "same name stole override");
    const auto next = pack.preview(key, other.native(), 32);
    require(next && pack.apply(key, *next), "replace");
    pack.decorate(source, pin.label, &pin);
    require(cached(cache, source) == 211 && pack.undo() && !pack.undo(), "single-step undo");
    pack.decorate(source, pin.label, &pin);
    require(cached(cache, source) == 123 && pack.restore(key), "old override not restored");
    pack.decorate(source, pin.label, &pin);
    require(cached(cache, source) == 45 && pack.undo(), "restore to inherited pack");
    const auto stale = pack.preview(key, other.native(), 32);
    fs::remove(other);
    png(other, 77);
    require(stale && !pack.apply(key, *stale), "changed file accepted after preview");
    const auto pending = pack.preview(key, other.native(), 32);
    fs::rename(chosen, root / L"moved.png");
    pack.invalidate();
    pack.decorate(source, pin.label, &pin);
    require(pending && !pack.apply(key, *pending) && cached(cache, source) == 45, "renamed override or stale draft");
    std::ofstream(chosen, std::ios::binary) << "bad PNG";
    require(red(loadDecoratedIcon(source, 32)) == 45, "corrupt override skipped pack");
    fs::rename(folder, root / L"moved pack");
    require(loadDecoratedIcon(source, 32).Bytes() == loadIconPixels(source, 32).Bytes(), "system fallback");
    require(pack.restore(key), "restore removed item");
    pack.forget(key);
    require(!pack.undo() && pack.overrides().empty(), "uninstalled item's undo resurrected");
    const auto oversized = root / L"oversized.png";
    png(oversized, 42, 1025);
    require(!pack.preview(key, oversized.native(), 32), "width bound");
    fs::resize_file(other, 2 * 1024 * 1024 + 1);
    require(!pack.preview(key, other.native(), 32) && !pack.preview(key, chosen.native(), 32) &&
            !pack.preview(key, L"\\\\server\\share\\x.png", 32), "byte, format or local boundary");
    const auto good = (root / L"moved.png").native();
    require(!pack.preview(key, good + L'\0' + L".png", 32) && !pack.preview(key, good, 257) &&
            !pack.preview(L"编辑器", good, 32) && !pack.preview(L"builtin:9", good, 32) &&
            !pack.preview(L"shell:AppsFolder\\Win32.Profile", good, 32), "unsafe key or PNG input");
    require(pack.load({}), "clear pack");
    auto builtin = pack.preview(L"builtin:3", good, 32);
    require(builtin && pack.apply(L"builtin:3", *builtin), "built-in override");
    IconSource fixed{3, 1, nullptr, 0};
    pack.decorate(fixed, L"");
    require(cached(cache, fixed) == 123, "built-in without pack");
    const std::wstring package = L"shell:AppsFolder\\Example_suffix!App";
    const auto app = pack.preview(package, good, 32);
    require(app && pack.apply(package, *app), "package override");
    IconSource item{16, 1, nullptr, 0, package};
    pack.decorate(item, L"");
    require(red(loadDecoratedIcon(item, 32)) == 123, "package override missing");
    item.file += L"2";
    pack.decorate(item, L"");
    require(item.picture.empty() && item.style == IconSource::Style::Application, "package sibling aliased");
    std::puts("Single icons: preview, identity, stale rejection, undo, fallback, PNG bounds and cache pixels passed");
}
} // namespace

int main()
{
    const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Gdiplus::GdiplusStartupInput options;
    ULONG_PTR token{};
    if (FAILED(com) || Gdiplus::GdiplusStartup(&token, &options, nullptr) != Gdiplus::Ok) return 1;
    int result = 0;
    try { exercise(); }
    catch (const std::exception& e) {
        std::fprintf(stderr, "Single icons: %s\n", e.what());
        result = 1;
    }
    Gdiplus::GdiplusShutdown(token);
    CoUninitialize();
    return result;
}
