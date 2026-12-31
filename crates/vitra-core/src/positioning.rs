//! Physical-pixel geometry for display work areas and window transitions.
// Adapted 2026-12-31 from eythaann/Seelen-UI 63c14f8, AGPL-3.0.
// Seelen UI contributors, libs/core/src/rect.rs, libs/positioning/src/rect.rs
// and libs/positioning/src/lib.rs. Vitra unifies both rectangle formats,
// checks edge arithmetic and uses elapsed time supplied by the caller.

use std::time::Duration;

#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct Rect {
    pub x: i32,
    pub y: i32,
    pub width: i32,
    pub height: i32,
}

impl Rect {
    pub const fn new(x: i32, y: i32, width: i32, height: i32) -> Self {
        Self {
            x,
            y,
            width,
            height,
        }
    }

    /// Right and bottom are exclusive. Empty or overflowing input is invalid.
    pub fn edges(self) -> Option<(i32, i32)> {
        if self.width <= 0 || self.height <= 0 {
            return None;
        }
        Some((
            self.x.checked_add(self.width)?,
            self.y.checked_add(self.height)?,
        ))
    }

    pub fn intersection(self, other: Self) -> Option<Self> {
        let (right, bottom) = self.edges()?;
        let (other_right, other_bottom) = other.edges()?;
        let left = self.x.max(other.x);
        let top = self.y.max(other.y);
        let right = right.min(other_right);
        let bottom = bottom.min(other_bottom);
        if left >= right || top >= bottom {
            return None;
        }
        Some(Self::new(left, top, right - left, bottom - top))
    }

    pub fn contains(self, x: i32, y: i32) -> bool {
        self.edges().is_some_and(|(right, bottom)| {
            x >= self.x && x < right && y >= self.y && y < bottom
        })
    }

    /// Distinguish an external resize or DPI change from pixel rounding.
    pub fn diff_exceeds(self, other: Self, tolerance: u32) -> bool {
        self.x.abs_diff(other.x) > tolerance
            || self.y.abs_diff(other.y) > tolerance
            || self.width.abs_diff(other.width) > tolerance
            || self.height.abs_diff(other.height) > tolerance
    }

    fn ease(self, to: Self, time: f64) -> Self {
        let ease_field = |from: i32, to: i32| {
            let start = f64::from(from);
            (start + (f64::from(to) - start) * time).ceil() as i32
        };
        Self {
            x: ease_field(self.x, to.x),
            y: ease_field(self.y, to.y),
            width: ease_field(self.width, to.width),
            height: ease_field(self.height, to.height),
        }
    }
}

/// Linear interpolation with Seelen's upward rounding for each field.
/// The host owns the clock. A zero duration selects the final position.
#[derive(Debug, Clone, Copy)]
pub struct Segment {
    from: Rect,
    to: Rect,
    duration: Duration,
}

impl Segment {
    pub fn new(from: Rect, to: Rect, duration: Duration) -> Self {
        Self { from, to, duration }
    }

    pub fn rect_at(self, elapsed: Duration) -> Rect {
        if elapsed >= self.duration {
            return self.to;
        }
        let progress = elapsed.as_secs_f64() / self.duration.as_secs_f64();
        self.from.ease(self.to, progress)
    }

    /// Start a fresh segment from the last visible position. Restart elapsed
    /// time at zero for the returned segment.
    pub fn retarget(self, elapsed: Duration, to: Rect, duration: Duration) -> Self {
        Self::new(self.rect_at(elapsed), to, duration)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn adjacent_displays_share_no_pixels() {
        let left = Rect::new(-1920, -100, 1920, 1080);
        let right = Rect::new(0, 0, 2560, 1440);
        assert!(left.contains(-1920, -100));
        assert!(left.contains(-1, 979));
        assert!(!left.contains(-1, 980));
        assert!(!left.contains(0, 0));
        assert!(right.contains(0, 0));
        assert_eq!(left.intersection(right), None);
        assert_eq!(
            left.intersection(Rect::new(-10, 960, 100, 200)),
            Some(Rect::new(-10, 960, 10, 20))
        );
    }

    #[test]
    fn difference_tolerance_handles_extreme_coordinates() {
        let a = Rect::new(i32::MIN, 80, 30, 40);
        let b = Rect::new(i32::MAX, 80, 30, 40);
        assert!(a.diff_exceeds(b, i32::MAX as u32));
        assert_eq!(a.intersection(b), None);
        let rounded = Rect::new(i32::MIN + 1, 79, 31, 39);
        assert!(!a.diff_exceeds(rounded, 1));
        assert!(a.diff_exceeds(rounded, 0));
    }

    #[test]
    fn retargeting_keeps_the_current_frame_and_respects_reduced_motion() {
        let start = Rect::new(-31, 10, 11, 14);
        let end = Rect::new(10, -1, 6, 19);
        let mid = Rect::new(-10, 5, 9, 17);
        let half = Duration::from_millis(50);
        let full = Duration::from_millis(100);
        let leg = Segment::new(start, end, full);
        assert_eq!(leg.rect_at(Duration::ZERO), start);
        assert_eq!(leg.rect_at(half), mid);
        assert_eq!(leg.rect_at(full), end);
        let back = leg.retarget(half, start, full);
        assert_eq!(back.rect_at(Duration::ZERO), mid);
        assert_eq!(back.rect_at(full + half), start);
        let instant = leg.retarget(half, start, Duration::ZERO);
        assert_eq!(instant.rect_at(Duration::ZERO), start);
    }
}
