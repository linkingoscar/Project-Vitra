#pragma once

#include "layout.h"
#include <array>
#include <cstdint>

namespace vitra::e15::u {

// Bar calls begin on Ctrl+Shift+M with start + art.focused. While active,
// display page()/index() and hint(), without invoking choose or changing pins.
// Cancel on blur, drag, display/profile change, suspension and teardown.
// Host safety keys run first. Pass Bar::edit as the confirmation callback.
class DockMove {
    using Order = std::array<std::uint64_t, 40>;
    Order order{};
    int count{}, slots{}, origin{}, cursor{};
    std::uint64_t revision{};
    bool vertical{}, moving{};

    static int read(const VgDockScene& scene, Order& result)
    {
        if (scene.count > result.size()) return 0;
        int n{};
        for (unsigned i = 0; i < scene.count; ++i) {
            const auto& item = scene.items[i];
            if (!(item.flags & 1)) continue;
            // The existing Dock scene puts pins before transient groups.
            const auto id = item.app;
            const bool valid = (id >= 1 && id <= 8) || (id >= 16 && id <= 55);
            if (i != unsigned(n) || !valid ||
                std::find(result.begin(), result.begin() + n, id) != result.begin() + n) return 0;
            result[n++] = id;
        }
        return n;
    }

public:
    bool begin(const VgDockScene& scene, int focused, int pageSize, unsigned edge)
    {
        if (active() || pageSize <= 0 || edge > 3) return false;
        order = {};
        const int n = read(scene, order);
        if (n < 2 || focused < 0 || focused >= n) return false;
        count = n;
        moving = true;
        origin = cursor = focused;
        slots = std::min(pageSize, n);
        revision = scene.revision;
        vertical = dock::layout::vertical(edge);
        return true;
    }

    bool active() const { return moving; }
    int page() const { return dock::layout::pageStart(cursor, slots, count, 0); }
    int index() const { return cursor - page(); }
    std::wstring hint() const
    {
        if (!active()) return {};
        return L"移动至第 " + std::to_wstring(cursor + 1) + L" 位　·　Enter 确认　Esc 取消";
    }

    void cancel()
    {
        cursor = origin;
        moving = false;
    }

    template<class Edit>
    bool key(const VgDockScene& scene, WPARAM key, bool repeat, Edit edit)
    {
        if (!active()) return false;
        Order current{};
        if (key == VK_F4 || key == '3' || key == VK_ESCAPE || scene.revision != revision ||
            read(scene, current) != count || current != order) {
            cancel();
            return key != VK_F4 && key != '3';
        }
        if (key == VK_HOME) cursor = 0;
        else if (key == VK_END) cursor = count - 1;
        else if (key == (vertical ? VK_UP : VK_LEFT)) cursor = std::max(0, cursor - 1);
        else if (key == (vertical ? VK_DOWN : VK_RIGHT)) cursor = std::min(count - 1, cursor + 1);
        else if (key == VK_PRIOR || key == VK_NEXT) {
            const int start = dock::layout::pageStart(cursor, slots, count, key == VK_PRIOR ? -1 : 1);
            cursor = std::min(start + index(), count - 1);
        } else if (key == VK_RETURN && !repeat) {
            const auto from = order[origin], to = order[cursor];
            moving = false;
            // Exact same VG_DOCK_EDIT payload as Bar::handle(WM_LBUTTONUP).
            if (from != to) edit(0x10000u + std::uint32_t((from << 8) | to));
        }
        return true;
    }
};

} // namespace vitra::e15::u
