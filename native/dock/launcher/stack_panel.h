#pragma once

#include "listing.h"
#include "shell_tools/directory.h"
#include "shell_tools/stack_layout.h"

#include <future>
#include <memory>
#include <span>
#include <utility>

namespace vitra::dock::launcher {

struct StackPanel {
    using View = Listing<stack::Batch>;
    static constexpr UINT_PTR timer = 301;
    View view;
    std::unique_ptr<stack::Reader> reader;
    std::optional<stack::Page> placement;
    bool bottomUp{}, unavailable{};
    struct Selection {
        stack::Batch header;
        stack::Entry entry;
        size_t record;
        uint64_t query;
        bool fileSearch;
    };
    struct Checked {
        stack::Entry entry;
        stack::Error status;
    };
    std::optional<Selection> pending;
    std::future<stack::Error> check;

    void cancel(HWND window)
    {
        if (window) KillTimer(window, timer);
        if (reader) reader->cancel();
        pending.reset();
        placement.reset();
        view = {};
        bottomUp = unavailable = false;
    }

    bool begin(HWND window, const std::wstring& root, const std::wstring& path, std::vector<AppEntry>& items)
    {
        if (root != path && !path.starts_with(root + L"\\")) return false;
        if (!reader) {
            try {
                reader = std::make_unique<stack::Reader>();
            } catch (const std::system_error&) {
                return false;
            }
        }
        if (!SetTimer(window, timer, 16, nullptr)) return false;
        auto id = reader->open(root, root == path ? std::wstring{} : path.substr(root.size() + 1));
        view.begin(id, root, path, items);
        return true;
    }

    bool ready() const
    {
        return check.valid() && check.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    }

    // Retain at most one outstanding check. Closing a panel invalidates
    // the selection immediately without waiting on a slow disk.
    bool verify(HWND window, size_t record, uint64_t query, bool fileSearch)
    {
        const auto selected = view.entry(record);
        if (!selected || !view.snapshot || pending || (check.valid() && !ready())) return false;
        const bool folder = view.folder(record);
        if (fileSearch && (folder || view.snapshot->directory != view.snapshot->root ||
                           selected->path != view.snapshot->root + L"\\" + selected->name)) return false;
        if (!SetTimer(window, timer, 16, nullptr)) return false;
        try {
            check = std::async(std::launch::async, [batch = *view.snapshot, entry = *selected] {
                if (entry.kind == stack::Kind::File) return stack::validateFile(batch, entry);
                return stack::currentDirectory(batch) ? stack::Error::None : stack::Error::Changed;
            });
        } catch (const std::system_error&) {
            return false;
        }
        pending = Selection{*view.snapshot, *selected, record, query, fileSearch};
        return true;
    }

    // A later batch of the same listing may have changed the visible row.
    // Match the original record and both directory identities, never the row
    // number or filename alone. A stale error must not clear a newer view.
    std::optional<Checked> takeSelection(std::span<const std::wstring> trail, size_t record,
                                         uint64_t query, bool fileSearch)
    {
        if (!pending || !ready()) return {};
        auto intent = std::exchange(pending, std::nullopt);
        const auto current = view.entry(record);
        if (!current || !view.snapshot || trail.empty() || intent->record != record ||
            intent->fileSearch != fileSearch || intent->query != query) return {};
        const auto& batch = intent->header;
        const auto& now = *view.snapshot;
        const auto& file = intent->entry;
        if (trail.front() != batch.root || trail.back() != batch.directory ||
            now.request != batch.request || now.root != batch.root || now.directory != batch.directory ||
            now.rootIdentity != batch.rootIdentity || now.identity != batch.identity ||
            current->request != batch.request || current->request != file.request ||
            current->identity != file.identity || current->kind != file.kind || current->code != file.code ||
            current->path != file.path || current->name != file.name) return {};
        auto status = stack::Error::Read;
        try {
            status = check.get();
        } catch (...) {
            // A failed worker can never authorize navigation or reveal.
        }
        return Checked{std::move(intent->entry), status};
    }

    // Constrain the stack to the existing, capture-excluded panel's content
    // viewport. Reserve the search and navigation controls at either end.
    int arrange(HWND window, HWND owner, HFONT font, RECT viewport, float scale, int selected,
                const std::vector<AppEntry>& items, const std::vector<size_t>& results)
    {
        placement.reset();
        bottomUp = false;
        if (!view.snapshot || results.empty()) return 0;
        RECT dock{};
        if (!GetWindowRect(owner, &dock)) return 0;
        const auto edge = atrium::EdgeOf(dock);
        const auto dpi = UINT(std::lround(scale * 96));
        MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&viewport), 2);
        auto bar = viewport;
        switch (edge) {
        case atrium::BarEdge::Bottom: bar.top = bar.bottom - 1; break;
        case atrium::BarEdge::Top: bar.bottom = bar.top + 1; break;
        case atrium::BarEdge::Left: bar.right = bar.left + 1; break;
        case atrium::BarEdge::Right: bar.left = bar.right - 1; break;
        }
        // Reserve a stable capacity at the maximum label width. Otherwise
        // long names on later pages could change the paging divisor.
        std::vector<float> widths(8, atrium::kStackLabelMaxW);
        const auto probe = stack::layout(viewport, bar, bar, edge, dpi, widths);
        if (!probe || probe->next() == 0 || probe->next() > 24) return 0;
        const size_t capacity = probe->next();
        const size_t first = size_t(selected) / capacity * capacity;
        widths.resize(std::min(capacity, results.size() - first));
        const auto dc = GetDC(window);
        if (!dc) return 0;
        const auto old = SelectObject(dc, font);
        for (size_t i = 0; i < widths.size(); ++i) {
            const auto& text = items[results[first + i]].label;
            SIZE size{};
            if (GetTextExtentPoint32W(dc, text.data(), int(text.size()), &size))
                widths[i] = size.cx / probe->scale;
        }
        SelectObject(dc, old);
        ReleaseDC(window, dc);
        placement = stack::layout(viewport, bar, bar, edge, dpi, widths, 0, probe->placement.fan);
        if (!placement || placement->next() != widths.size()) {
            placement.reset();
            return 0;
        }
        placement->first = first;
        bottomUp = edge == atrium::BarEdge::Bottom;
        return int(capacity);
    }

    // Keep a real button for each entry. Its window region is the union of
    // the icon and the rotated label, so neighbouring labels cannot steal hits.
    struct Cell {
        RECT icon, label;
        float angle;
    };
    Cell cells[24]{};
    bool shaped[24]{};

    void place(HWND window, HWND child, int i)
    {
        const auto& p = placement->placement;
        const auto& item = p.items[i];
        const float scale = placement->scale;
        const auto rect = [scale](D2D1_RECT_F r) {
            return RECT{LONG(std::lround(r.left * scale)), LONG(std::lround(r.top * scale)),
                        LONG(std::lround(r.right * scale)), LONG(std::lround(r.bottom * scale))};
        };
        auto& cell = cells[i];
        cell = {rect(item.icon), rect(item.label), item.tilt};
        const auto& r = cell.label;
        const float x = (r.left + r.right) * .5f, y = (r.top + r.bottom) * .5f;
        const float c = std::cos(cell.angle), s = std::sin(cell.angle);
        POINT corners[]{{r.left, r.top}, {r.right, r.top}, {r.right, r.bottom}, {r.left, r.bottom}};
        for (auto& pt : corners) {
            const float dx = pt.x - x, dy = pt.y - y;
            pt = {LONG(std::lround(x + c * dx - s * dy)), LONG(std::lround(y + s * dx + c * dy))};
        }
        auto region = CreatePolygonRgn(corners, 4, WINDING);
        const auto glyph = CreateRectRgnIndirect(&cell.icon);
        if (region && glyph) CombineRgn(region, region, glyph, RGN_OR);
        if (glyph) DeleteObject(glyph);
        RECT bounds{};
        if (!region || GetRgnBox(region, &bounds) == ERROR) {
            if (region) DeleteObject(region);
            region = nullptr;
            UnionRect(&bounds, &cell.icon, &cell.label);
        }
        OffsetRect(&cell.icon, -bounds.left, -bounds.top);
        OffsetRect(&cell.label, -bounds.left, -bounds.top);
        if (region) OffsetRgn(region, -bounds.left, -bounds.top);
        POINT origin{p.window.left, p.window.top};
        ScreenToClient(window, &origin);
        if (!SetWindowRgn(child, region, FALSE) && region) DeleteObject(region);
        shaped[i] = true;
        SetWindowPos(child, nullptr, origin.x + bounds.left, origin.y + bounds.top,
                     bounds.right - bounds.left, bounds.bottom - bounds.top,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    static const wchar_t* error(stack::Error value)
    {
        using stack::Error;
        switch (value) {
        case Error::Missing: return L"目录已移动或重命名，请返回上层";
        case Error::Denied: return L"没有权限读取此目录，请返回上层";
        case Error::Disconnected: return L"设备已断开，重新连接后请刷新";
        case Error::Changed: return L"目录已被替换，请返回上层重新选择";
        case Error::Invalid: return L"无法访问此目录，请返回上层";
        default: return L"读取失败，请刷新或返回上层";
        }
    }
};
} // namespace vitra::dock::launcher
