#include "e15/u/dock_move.h"
#include <cstdio>
#include <cstdlib>

#define REQUIRE(expr) do { if (!(expr)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expr); std::exit(1); \
} } while (false)

int main()
{
    vitra::e15::u::DockMove move;
    VgDockScene scene{sizeof(VgDockScene), VG_DOCK_VERSION, 7, 0, 6};
    constexpr std::uint64_t apps[]{1, 16, 4, 8, 55, 31, 300};
    for (int i = 0; i < 7; ++i) {
        scene.items[i].app = apps[i];
        scene.items[i].flags = i == 6 ? 0u : 1u;
    }
    unsigned calls{}, code{};
    const auto key = [&](WPARAM vk, bool repeat = false) {
        return move.key(scene, vk, repeat, [&](unsigned edit) {
            REQUIRE(!move.active());
            ++calls;
            code = edit;
        });
    };
    REQUIRE(!move.begin(scene, 6, 2, 0) && !move.begin(scene, -1, 2, 0));
    for (unsigned edge = 0; edge < 4; ++edge) {
        REQUIRE(move.begin(scene, 4, 2, edge) && move.page() == 4 && move.index() == 0);
        REQUIRE(key(VK_PRIOR) && move.page() == 2 && !move.hint().empty());
        REQUIRE(key(edge < 2 ? VK_LEFT : VK_UP) && move.page() == 0 && move.index() == 1);
        REQUIRE(key(VK_NEXT) && move.page() == 2 && move.index() == 1);
        REQUIRE(key(VK_HOME) && key(VK_RETURN, true) && calls == edge);
        REQUIRE(key(VK_RETURN) && code == (0x10000 + (55 << 8) + 1) && calls == edge + 1);
        REQUIRE(!key(VK_RETURN) && !move.active());
    }
    REQUIRE(move.begin(scene, 0, 4, 0) && key(VK_END));
    REQUIRE(move.page() == 4 && move.index() == 1 && key(VK_ESCAPE));
    REQUIRE(move.page() == 0 && move.index() == 0 && !move.active());
    REQUIRE(move.begin(scene, 0, 2, 0) && key(VK_RIGHT));
    ++scene.revision;
    REQUIRE(key(VK_RETURN) && !move.active());
    REQUIRE(move.begin(scene, 2, 3, 0) && key(VK_HOME));
    scene.items[0].app = 3;
    REQUIRE(key(VK_RETURN) && !move.active());
    REQUIRE(move.begin(scene, 1, 2, 0) && !key(VK_F4) && !move.active());
    REQUIRE(move.begin(scene, 1, 2, 0) && key(VK_RETURN) && calls == 4);
    scene.items[1].app = 256;
    REQUIRE(!move.begin(scene, 1, 2, 0));
    scene.items[1].app = 3;
    REQUIRE(!move.begin(scene, 1, 2, 0));
}
