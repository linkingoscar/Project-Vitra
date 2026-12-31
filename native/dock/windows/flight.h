// Adapted from GenieFlightStateMachine::TurnsBack, BeginRestore and Tick,
// Atrium Desktop 8fda9ca3 native/core/render/genie_mesh.h (MIT).
// Copyright (c) 2026 wynter-yaxley and Atrium Desktop contributors.
// See third-party/atrium-dock/LICENSE.
#pragma once

#include "../window_effects.h"

#include <algorithm>
#include <cmath>

namespace vitra::dock::genie {

enum class Step { wait, draw, stop, landed };

// One overlay on the UI thread. No delayed commands or callbacks to drain
// at shutdown. Times are QPC seconds. Progress is the last submitted frame.
class Flight {
public:
    void begin(double now) { started = now; }

    void turnBack(double now)
    {
        if (returning) return;
        returning = true;
        turn = now;
        origin = progress;
    }

    float position() const { return progress; }
    bool awaitingMinimize() const { return !flying; }

    Step advance(double now, bool iconic)
    {
        if (!std::isfinite(now) || now < started || now - started > 1.05) return Step::stop;
        // The minimize message can still be in the application's queue.
        // Once it was observed, any external restore wins immediately.
        if (!iconic) return !flying && now - started < .180 ? Step::wait : Step::stop;
        if (!flying) {
            flying = true;
            depart = now;
        }
        float sample{};
        if (returning) {
            sample = std::max(0.f, origin - float(std::max(0., now - turn) / flightSeconds));
            if (sample <= 0) {
                progress = 0;
                return Step::landed;
            }
        } else {
            sample = std::clamp(float((now - depart) / flightSeconds), 0.f, 1.f);
            if (sample >= 1 || now - started >= .65) return Step::stop;
        }
        // Coalesce timer and display samples without changing the last
        // submitted position, even when a reversal is requested between them.
        if (now - lastDraw < .002 && sample != progress) return Step::wait;
        lastDraw = now;
        progress = sample;
        return Step::draw;
    }

private:
    double started{}, depart{}, turn{}, lastDraw{-1};
    bool flying{}, returning{};
    float origin{}, progress{};
};

inline bool sameTarget(const IconSource& a, const IconSource& b)
{
    return a.hwnd == b.hwnd && a.pid == b.pid && a.token == b.token && a.app == b.app;
}

inline bool bounded(RECT box)
{
    return !IsRectEmpty(&box) && int64_t(box.right) - box.left <= 16384 &&
           int64_t(box.bottom) - box.top <= 16384;
}

} // namespace vitra::dock::genie
