// SPDX-License-Identifier: AGPL-3.0-only
// Lume reference equations below adapted for tests from Lumedesktop 1883ecf9
// native-rebuild/core/minimize_animation/minimize_animation.cpp, LampVertex
// (axial component) and ClassicRow. Copyright (C) 2026 Lume 作者.
// See third-party/licenses/Lumedesktop.txt. No snapshot/canvas is allocated.
#include "windows/flight.h"
#include "atrium/genie_mesh.h"
#include "bar_edge.h"

#include <cstdio>
#include <limits>
#include <stdexcept>

namespace {
using namespace vitra::dock::genie;

void require(bool ok, const char* message)
{
    if (!ok) throw std::runtime_error(message);
}

void timing()
{
    const auto hwnd = reinterpret_cast<HWND>(UINT_PTR(27));
    for (double at : {.020, .220, .380}) {
        Flight motion;
        motion.begin(0);
        atrium::GenieFlightStateMachine upstream({.flightMs = 1000 * flightSeconds});
        const auto id = upstream.BeginMinimize(hwnd, 0, nullptr, false);
        require(motion.advance(0, true) == Step::draw && motion.advance(at, true) == Step::draw, "minimize");
        upstream.Tick(at * 1000);
        require(upstream.TurnsBack(hwnd) && upstream.BeginRestore(hwnd, at * 1000, nullptr) == id,
                "Atrium did not turn");
        const auto last = motion.position();
        motion.turnBack(at);
        motion.turnBack(at + .001);
        for (int i = 0; i < 5; ++i) {
            const double now = at + at * i / 5;
            upstream.Tick(now * 1000);
            const auto frames = upstream.ActiveFrames();
            require(motion.advance(now, true) == Step::draw && frames.size() == 1 &&
                    std::abs(motion.position() - frames[0].meshT) < .00001f, "reverse discontinuity");
            if (!i) require(motion.position() == last, "first reverse frame jumped");
            auto interrupted = motion;
            require(interrupted.advance(now, false) == Step::stop, "external restore covered");
        }
        require(motion.advance(at * 2 + .001, true) == Step::landed && motion.position() == 0,
                "restore missed its landing");
    }
    Flight cover;
    cover.begin(0);
    require(cover.advance(.010, false) == Step::wait && cover.advance(.181, false) == Step::stop,
            "minimize veto timeout");
    Flight early;
    early.begin(0);
    early.turnBack(.005);
    require(early.advance(.01, false) == Step::wait && early.advance(.02, true) == Step::landed,
            "restore overtook queued minimize");
    Flight stalled;
    stalled.begin(0);
    stalled.advance(0, true);
    stalled.advance(.35, true);
    stalled.turnBack(.35);
    require(stalled.advance(5, true) == Step::stop, "resume replayed old restore");
}

// Evaluate the same normalized row on a bottom-facing canonical plane.
// Lume's modern X wave needs a textured mesh. Its Y and classic row depth
// can be compared directly to Vitra's axis-aligned DWM split positions.
float lampY(float row, float t, float depth, float target)
{
    const float bend = std::min(t / .3f, 1.f);
    const float drain = std::max((t - .3f) / .7f, 0.f);
    const float full = std::lerp(depth, target, bend);
    return full - (1 - row) * full * (1 - drain);
}

float classicY(float row, float t, float depth, float target)
{
    const float m = std::clamp(t * 1.65f - (1 - row) * .65f, 0.f, 1.f);
    return std::lerp(depth * row, target, m * m * (3 - 2 * m));
}

void geometry()
{
    const RECT window{-900, -800, -260, -320};
    const RECT icons[]{{-520, -200, -480, -160}, {-520, -960, -480, -920},
                       {-1060, -580, -1020, -540}, {-140, -580, -100, -540}};
    const atrium::GenieDirection directions[]{atrium::GenieDirection::Down, atrium::GenieDirection::Up,
                                             atrium::GenieDirection::Left, atrium::GenieDirection::Right};
    for (unsigned edge = 0; edge < 4; ++edge) {
        const auto icon = icons[edge];
        const atrium::EdgeFrame frame(static_cast<atrium::BarEdge>(edge), window);
        const auto dock = frame.FromArea(icon);
        const float depth = frame.Across(), target = (dock.top + dock.bottom) * .5f;
        const LONG start = edge == 0 ? window.top : edge == 1 ? window.bottom :
                           edge == 2 ? window.right : window.left;
        RECT area{};
        UnionRect(&area, &window, &icon);
        const atrium::GenieMeshInput input{.fromRect = window, .toRect = icon,
                                           .direction = directions[edge], .inferDirection = false};
        for (int step = 0; step <= 100; ++step) {
            const float t = (step <= 50 ? step : 100 - step) / 50.f;
            const auto boxes = strips(window, icon, edge, t);
            const auto reference = atrium::detail::ComputeGenieRows(input, t, rows);
            RECT occupied{};
            float previousLamp{}, previousClassic{};
            for (int i = 0; i <= rows; ++i) {
                const float v = float(i) / rows;
                const auto lamp = lampY(v, t, depth, target);
                const auto classic = classicY(v, t, depth, target);
                require(lamp + .001f >= previousLamp && classic + .001f >= previousClassic,
                        "Lume row folded");
                previousLamp = lamp;
                previousClassic = classic;
                if (t == 0 || t == 1) {
                    const auto end = t ? target : v * depth;
                    require(std::abs(lamp - end) < .001f && std::abs(classic - end) < .001f, "Lume endpoints");
                }
                if (!i || IsRectEmpty(&boxes[i - 1])) continue;
                const auto rect = frame.FromArea(boxes[i - 1]);
                if (reference.valid) {
                    const auto row = reference.a[i] - reference.sign * start;
                    require(std::abs(rect.bottom - row) <= .51f, "Atrium row mismatch");
                }
                if (step == 25 && i == rows / 2)
                    std::printf("edge %u, t=.5, center row px: DWM %ld, Lamp %.2f, Classic %.2f\n",
                                edge, rect.bottom, lamp, classic);
                UnionRect(&occupied, &occupied, &boxes[i - 1]);
            }
            const auto tight = atrium::ComputeTightFlightBounds(boxes, area, 0);
            require(EqualRect(&occupied, &tight), "Atrium tight bounds escaped the flight surface");
            if (!t) require(EqualRect(&window, &occupied), "restore did not reach the source");
            if (t == 1) require(IsRectEmpty(&occupied), "tail remained visible");
        }
    }
    const RECT tiny{-4, -4, -3, -3};
    require(sliceCount(tiny, 0) == 1 && sliceCount(tiny, 3) == 1, "tiny slice count");
    require(!sliceCount({LONG_MIN, 0, LONG_MAX, 10}, 2), "overflowing flight accepted");
    for (float value : {1.f, std::numeric_limits<float>::quiet_NaN()}) {
        const auto empty = strips(window, icons[0], 0, value);
        for (const auto& box : empty) require(IsRectEmpty(&box), "invalid mesh retained pixels");
    }
}
}

int main()
{
    try {
        timing();
        geometry();
        std::puts("Atrium reversal/rows/bounds and Lume axial comparison passed without DWM");
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "Flight comparison: %s\n", e.what());
        return 1;
    }
}
