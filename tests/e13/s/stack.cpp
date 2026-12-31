// Geometry scenarios extend Atrium 8fda9ca native/tests/folder_stack_layout.cpp
// (MIT, third-party/atrium-dock/LICENSE). All I/O uses a private temporary tree.
#include "app_index.h"
#include "shell_tools/directory.h"
#include "shell_tools/stack_layout.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <stdexcept>

namespace {
using namespace vitra::dock::stack;
namespace fs = std::filesystem;

void require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

void geometry()
{
    using atrium::BarEdge;
    const RECT work{-2560, -1400, 0, 40};
    std::vector<float> widths(1000, 920.f); // Measured long Chinese titles, DIP.
    for (auto dpi : {96u, 120u, 144u, 192u}) {
        for (auto edge : {BarEdge::Top, BarEdge::Bottom, BarEdge::Left, BarEdge::Right}) {
            const auto bar = edge == BarEdge::Top ? RECT{-1900, -1400, -660, -1300} :
                             edge == BarEdge::Bottom ? RECT{-1900, -60, -660, 40} :
                             edge == BarEdge::Left ? RECT{-2560, -1200, -2460, -160} :
                             RECT{-100, -1200, 0, -160};
            const auto x = (bar.left + bar.right) / 2, y = (bar.top + bar.bottom) / 2;
            const RECT anchor{x - 24, y - 24, x + 24, y + 24};
            for (bool fan : {true, false}) {
                size_t first = 0;
                while (first < widths.size()) {
                    const auto page = layout(work, bar, anchor, edge, dpi, widths, first, fan);
                    require(page && page->first == first && page->next() > first &&
                            page->next() <= widths.size(), "unreachable tail");
                    const auto& p = page->placement;
                    RECT clip{};
                    require(IntersectRect(&clip, &p.window, &work) && EqualRect(&clip, &p.window) &&
                            p.fan == (fan && !atrium::Vertical(edge)), "escaped work area or wrong layout");
                    require(!page->hit({p.window.right, p.window.top}), "outside hit");
                    const auto screen = [&](float u, float v) {
                        return POINT{p.window.left + LONG(std::lround(u * page->scale)),
                                     p.window.top + LONG(std::lround(v * page->scale))};
                    };
                    for (size_t i = 0; i < p.items.size(); ++i) {
                        const auto& item = p.items[i];
                        const auto& icon = item.icon;
                        const auto& label = item.label;
                        const float cx = (label.left + label.right) / 2, cy = (label.top + label.bottom) / 2;
                        require(page->hit(screen((icon.left + icon.right) / 2, (icon.top + icon.bottom) / 2)) == first + i &&
                                page->hit(screen(cx, cy)) == first + i, "DPI, item index or hit mismatch");
                        if (p.fan) {
                            require(label.right - label.left <= atrium::kStackLabelMaxW + .001f &&
                                    page->hit(screen(cx - 105 * std::cos(item.tilt), cy - 105 * std::sin(item.tilt)))
                                        == first + i, "tilted long name hit");
                        }
                        if (i && edge == BarEdge::Bottom)
                            require(icon.top < p.items[i-1].icon.top, "bottom column order");
                    }
                    first = page->next();
                }
                require(first == 1000 && !layout(work, bar, anchor, edge, dpi, widths, first), "last page");
            }
        }
    }
    const RECT bottom{0, 630, 295, 700}, anchor{120, 650, 170, 690};
    const auto narrow = layout({0, 0, 295, 700}, bottom, anchor, BarEdge::Bottom, 96, widths);
    require(narrow && !narrow->placement.fan, "narrow fan should fall back to column");
    require(!layout({0, 610, 295, 700}, bottom, anchor, BarEdge::Bottom, 96, widths) &&
            !layout(work, bottom, anchor, BarEdge::Bottom, 0, widths) &&
            !layout(work, bottom, anchor, BarEdge::Bottom, 96, {}), "unsafe forced first row or empty input");
    std::puts("Stack layout: four edges, negative coordinates, 96-192 DPI, rotated hits and 1000 indices passed");
}

Batch waitBatch(Reader& reader, uint64_t request)
{
    const auto deadline = GetTickCount64() + 5000;
    do {
        if (auto batch = reader.take(request)) return std::move(*batch);
        Sleep(1);
    } while (GetTickCount64() < deadline);
    throw std::runtime_error("directory worker timeout");
}

void touch(const fs::path& file)
{
    std::ofstream output(file);
    require(bool(output << "fixture"), "create fixture file");
}

void directories()
{
    const auto root = fs::canonical(fs::temp_directory_path()) /
        (L"vitra-stack-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    require(fs::create_directory(root), "private tree");
    struct Cleanup {
        fs::path path;
        ~Cleanup() { std::error_code ec; fs::remove_all(path, ec); }
    } cleanup{root};
    Reader reader;
    auto batch = waitBatch(reader, reader.open(root.native()));
    require(!batch.more && batch.entries.empty() && batch.error == Error::None, "empty directory");
    const auto dir = root / L"资料";
    require(fs::create_directory(dir), "child directory");
    batch = waitBatch(reader, reader.open(root.native()));
    require(batch.entries.size() == 1 && batch.entries[0].kind == Kind::Folder &&
            batch.entries[0].path == dir.native(), "folder kind");
    const auto title = std::wstring(80, L'汉') + L"文件.txt";
    touch(dir / title);
    touch(dir / L"hidden.txt");
    require(SetFileAttributesW((dir / L"hidden.txt").c_str(), FILE_ATTRIBUTE_HIDDEN) != 0, "set hidden");
    const auto link = dir / L"junction";
    if (!CreateSymbolicLinkW(link.c_str(), root.c_str(), SYMBOLIC_LINK_FLAG_DIRECTORY |
                             SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        require(GetLastError() == ERROR_PRIVILEGE_NOT_HELD, "create local test link");
        std::puts("No symlink privilege, real reparse point skipped");
    } else {
        require(waitBatch(reader, reader.open(root.native(), L"资料\\junction")).error == Error::Invalid,
                "reparse child entered");
        std::puts("Local directory symlink blocked");
    }
    batch = waitBatch(reader, reader.open(root.native(), L"资料"));
    require(batch.entries.size() == 1 && batch.entries[0].kind == Kind::File &&
            batch.entries[0].name == title && batch.entries[0].path == (dir / title).native() &&
            !batch.more && currentDirectory(batch), "hidden item, reparse point or truncated Chinese label");
    for (auto child : {L"..", L"资料\\..\\outside", L"C:\\Windows", L"\\server\\share", L"资料\\."})
        require(waitBatch(reader, reader.open(root.native(), child)).error == Error::Invalid, "root escape");
    require(waitBatch(reader, reader.open(L"\\\\server\\share")).error == Error::Invalid, "network input");
    std::set<std::wstring> expected{title};
    for (size_t i = 2; i <= 1000; ++i) {
        const auto name = L"资料-" + std::to_wstring(i) + L".txt";
        touch(dir / name);
        expected.insert(name);
        if (i == 20 || i == Reader::batchSize) {
            batch = waitBatch(reader, reader.open(root.native(), L"资料"));
            require(!batch.more && batch.entries.size() == i, "20 or exact batch boundary");
        }
    }
    const auto legacy = vitra::dock::folderEntries(dir.native());
    require(legacy && legacy->files.size() == 512 && legacy->truncated, "legacy comparison");
    const auto request = reader.open(root.native(), L"资料");
    size_t count{}, number{};
    do {
        batch = waitBatch(reader, request);
        require(batch.request == request && batch.root == root.native() && batch.directory == dir.native() &&
                batch.error == Error::None && batch.number == number++ && batch.entries.size() <= Reader::batchSize &&
                (!batch.more || batch.entries.size() == Reader::batchSize), "batch continuity");
        for (const auto& entry : batch.entries) {
            require(entry.kind == Kind::File && expected.erase(entry.name) == 1 &&
                    (dir / entry.name).native() == entry.path, "duplicate or wrong path");
            ++count;
        }
    } while (batch.more);
    require(count == 1000 && expected.empty() && number == 16, "entries 513 through 1000 missing");
    const auto old = reader.open(root.native(), L"资料");
    require(waitBatch(reader, old).more, "cancel fixture");
    reader.cancel();
    require(!reader.take(old) && fs::exists(dir / title), "removal deleted content or retained result");
    const auto superseded = reader.open(root.native(), L"资料");
    require(waitBatch(reader, superseded).more, "supersession fixture");
    const auto replacement = reader.open(root.native());
    require(!reader.take(superseded) && waitBatch(reader, replacement).entries.size() == 1, "stale batch");
    fs::rename(dir, root / L"renamed");
    require(!currentDirectory(batch) && waitBatch(reader, reader.open(root.native(), L"资料")).error == Error::Missing,
            "renamed directory");
    require(fs::create_directory(dir) && !currentDirectory(batch), "replaced directory accepted");
    Reader disconnected([](const Batch& b) -> DWORD {
        return b.number == 8 ? ERROR_DEVICE_NOT_CONNECTED : ERROR_SUCCESS;
    });
    const auto scan = disconnected.open(root.native(), L"renamed");
    for (size_t i = 0; i < 8; ++i) require(waitBatch(disconnected, scan).more, "early disconnect");
    auto error = waitBatch(disconnected, scan);
    require(error.error == Error::Disconnected && error.entries.empty() && !error.more && error.number == 8 &&
            !currentDirectory(error) && directoryError(ERROR_ACCESS_DENIED) == Error::Denied, "drive loss or denial");
    require(waitBatch(disconnected, disconnected.open(root.native())).error == Error::None, "retry");
    require(waitBatch(reader, reader.open(root.native(), L"renamed")).more, "close during scan");
    std::puts("Stack reader: 0/1/20/64/1000 entries, cancel, replacement, rename and injected disconnect passed");
}
} // namespace

int main()
{
    try {
        geometry();
        directories();
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Stack failure: %s\n", e.what());
        return 1;
    }
}
