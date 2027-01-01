#pragma once
#include "e15/r/window.h"
#include <cstdio>
#include <stdexcept>

namespace vitra::e15::r::test {
inline void check(bool ok, const char* why)
{
    if (!ok) {
        std::fprintf(stderr, "E15 R failed: %s\n", why);
        throw std::runtime_error(why);
    }
}

constexpr Context initial{11, 7, 0, 9};
inline std::vector<dock::Screen> displays()
{
    return {{HMONITOR(1), 11, true, L"A", {0,0,1920,1080}, {0,32,1920,1040}, 96, {{{2,1},1,11,500}}},
            {HMONITOR(2), 22, false, L"B", {-1920,-200,0,880}, {-1920,-160,-1,840}, 120,
             {{{2,1},2,22,500}}}};
}

inline dock::DisplayTopology topology() { return dock::identifyDisplays(initial.topology, displays()); }

struct Writer {
    Result result{Result::Accepted};
    uint64_t revision{}, calls{}, lastRequest{};
    std::vector<Placement> saved;
    bool valid{true};
    Receipt operator()(Command cmd, Items before, Items after)
    {
        ++calls;
        valid &= cmd.request > lastRequest && cmd.context.revision == revision &&
                 (cmd.action == Action::Apply || cmd.action == Action::Undo) &&
                 validCommand(cmd) && validLayout(after) &&
                 std::equal(before.begin(), before.end(), saved.begin(), saved.end());
        lastRequest = cmd.request;
        if (result == Result::Accepted && valid) {
            saved.assign(after.begin(), after.end());
            ++revision;
        }
        return {cmd, valid ? result : Result::Invalid, revision};
    }
};
} // namespace vitra::e15::r::test
