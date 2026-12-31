//! Detached visibility policy for a single display. No timers or Win32 calls.
// Adapted 2026-12-31 from MacDock e625164 src/dock/{visibility,frame,reservation}.rs.
// Copyright (c) 2026 Jayson Christopher Lim (MIT).
// Vitra keeps full-screen and session suppression unconditional. No decision
// grants capture or changes the work area.

use crate::positioning::Rect;
use std::time::Duration;

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Mode {
    Floating,
    AvoidMaximized,
    AutoHide,
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Decision {
    Suppress,
    Retract,
    Show,
}

#[derive(Default)]
pub struct Activity {
    /// Hidden by the user, session lock, suspension or another host restriction.
    pub blocked: bool,
    pub fullscreen: bool,
    /// Only visible, non-minimized windows on this display count.
    pub maximized_here: bool,
    pub near_or_interacting: bool,
}

#[derive(Default)]
pub struct Visibility {
    last_near: Option<Duration>,
    peek_until: Duration,
}

impl Visibility {
    /// Earliest instant a stationary pointer can allow retraction. Changes in
    /// activity wake the controller separately, without a periodic timer.
    pub fn deadline(&self, mode: Mode, activity: &Activity, delay: Duration) -> Option<Duration> {
        let slides = mode == Mode::AutoHide || (mode == Mode::AvoidMaximized && activity.maximized_here);
        if !slides || activity.blocked || activity.fullscreen || activity.near_or_interacting {
            return None;
        }
        let away = self.last_near.map_or(Duration::ZERO, |t| t.saturating_add(delay));
        Some(away.max(self.peek_until))
    }

    /// Request brief attention. Repeated requests can only extend the deadline.
    pub fn peek(&mut self, mode: Mode, activity: &Activity, now: Duration, duration: Duration) {
        if mode == Mode::AutoHide && !activity.blocked && !activity.fullscreen {
            self.peek_until = self.peek_until.max(now.saturating_add(duration));
        }
    }

    /// Use monotonic time. Discard this state on display replacement.
    pub fn decide(&mut self, mode: Mode, activity: &Activity, now: Duration, delay: Duration) -> Decision {
        if activity.blocked || activity.fullscreen {
            *self = Self::default();
            return Decision::Suppress;
        }
        if mode != Mode::AutoHide {
            self.peek_until = Duration::ZERO;
        }
        if activity.near_or_interacting {
            self.last_near = Some(now);
        }
        if self.deadline(mode, activity, delay).is_some_and(|t| t <= now) {
            Decision::Retract
        } else {
            Decision::Show
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Edge {
    Left,
    Right,
    Bottom,
}

/// Fit a strip inside the shell's proposed bounds, preserving its long span.
/// Geometry only. Registration, removal and display changes belong to the host.
pub fn strip(bounds: Rect, edge: Edge, thickness: i32) -> Option<Rect> {
    let (right, bottom) = bounds.edges()?;
    if thickness <= 0 {
        return None;
    }
    match edge {
        Edge::Left if thickness <= bounds.width => Some(Rect { width: thickness, ..bounds }),
        Edge::Right if thickness <= bounds.width => Some(Rect {
            x: right - thickness,
            width: thickness,
            ..bounds
        }),
        Edge::Bottom if thickness <= bounds.height => Some(Rect {
            y: bottom - thickness,
            height: thickness,
            ..bounds
        }),
        _ => None,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_an_eligible_away_sample_needs_a_deadline() {
        let mut policy = Visibility::default();
        let mut a = Activity { near_or_interacting: true, ..Activity::default() };
        let ms = Duration::from_millis;
        let mode = Mode::AutoHide;
        policy.decide(mode, &a, ms(10), ms(850));
        assert_eq!(policy.deadline(mode, &a, ms(850)), None);
        a.near_or_interacting = false;
        assert_eq!(policy.deadline(mode, &a, ms(850)), Some(ms(860)));
        assert_eq!(policy.decide(mode, &a, ms(859), ms(850)), Decision::Show);
        assert_eq!(policy.decide(mode, &a, ms(860), ms(850)), Decision::Retract);
        assert_eq!(policy.deadline(Mode::AvoidMaximized, &a, ms(850)), None);
        assert_eq!(policy.deadline(Mode::Floating, &a, ms(850)), None);
        a.blocked = true;
        assert_eq!(policy.deadline(mode, &a, ms(850)), None);
    }

    #[test]
    fn suppression_clears_attention_and_interaction() {
        let mut policy = Visibility::default();
        let mut state = Activity::default();
        let mode = Mode::AutoHide;
        let ms = Duration::from_millis;
        policy.peek(mode, &state, ms(0), ms(500));
        policy.peek(mode, &state, ms(1), ms(5));
        assert_eq!(policy.decide(mode, &state, ms(100), ms(300)), Decision::Show);
        state.near_or_interacting = true;
        state.fullscreen = true;
        assert_eq!(policy.decide(mode, &state, ms(105), ms(300)), Decision::Suppress);
        state = Activity::default();
        assert_eq!(policy.decide(mode, &state, ms(110), ms(300)), Decision::Retract);
        state.blocked = true;
        assert_eq!(policy.decide(Mode::Floating, &state, ms(120), ms(0)), Decision::Suppress);
    }

    #[test]
    fn maximization_does_not_overwrite_preferences() {
        let mut policy = Visibility::default();
        let mut state = Activity { maximized_here: true, ..Activity::default() };
        let ms = Duration::from_millis;
        let mode = Mode::AvoidMaximized;
        assert_eq!(policy.decide(Mode::Floating, &state, ms(0), ms(0)), Decision::Show);
        assert_eq!(policy.decide(mode, &state, ms(1), ms(200)), Decision::Retract);
        state.near_or_interacting = true;
        assert_eq!(policy.decide(mode, &state, ms(5), ms(0)), Decision::Show);
        state.near_or_interacting = false;
        assert_eq!(policy.decide(mode, &state, ms(204), ms(200)), Decision::Show);
        assert_eq!(policy.decide(mode, &state, ms(205), ms(200)), Decision::Retract);
        state.maximized_here = false;
        assert_eq!(policy.decide(mode, &state, ms(206), ms(200)), Decision::Show);
    }

    #[test]
    fn strip_respects_negative_origin_and_sibling_bars() {
        let area = Rect::new(-1920, -80, 1900, 1040);
        assert_eq!(strip(area, Edge::Bottom, 50), Some(Rect::new(-1920, 910, 1900, 50)));
        assert_eq!(strip(area, Edge::Right, 50), Some(Rect::new(-70, -80, 50, 1040)));
        assert_eq!(strip(area, Edge::Left, 50), Some(Rect::new(-1920, -80, 50, 1040)));
        assert_eq!(strip(area, Edge::Bottom, 1041), None);
        assert_eq!(strip(area, Edge::Right, 0), None);
    }
}
