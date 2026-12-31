//! Conservative damage checks for a sampled region in a complete frame.
// Adapted 2026-12-31 from Yuniuy/MacDock e625164,
// src/rendering/backdrop/regions.rs. Copyright (c) 2026 Jayson Christopher Lim.
// MIT. Use checked Rects and omit D3D boxes, readback and OS calls.

use crate::positioning::Rect;

/// Clip the full sampling area (including any filter margin) to the source.
/// Both arguments are in desktop pixels. The result is source-relative.
pub fn source_strip(window: Rect, area: Rect) -> Option<Rect> {
    let r = window.intersection(area)?;
    Some(Rect::new(r.x - window.x, r.y - window.y, r.width, r.height))
}

pub const DAMAGE_LIMIT: u32 = 16;

/// True only when every reported change misses the current view. An invalid
/// view, missing entry or malformed list requires a full update. This says
/// nothing about a moved view, a new capture session or a cached full frame.
pub fn outside_damage(
    view: Rect,
    width: u32,
    height: u32,
    count: u32,
    mut region: impl FnMut(u32) -> Option<Rect>,
) -> bool {
    let valid = |r: Rect| {
        let Some((right, bottom)) = r.edges() else {
            return false;
        };
        r.x >= 0 && r.y >= 0 && right as u32 <= width && bottom as u32 <= height
    };
    if !valid(view) || count == 0 || count > DAMAGE_LIMIT {
        return false;
    }
    for i in 0..count {
        let Some(r) = region(i) else {
            return false;
        };
        if !valid(r) || view.intersection(r).is_some() {
            return false;
        }
    }
    true
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn negative_monitor_origin_is_removed_after_clipping() {
        let source = Rect::new(-1920, -200, 1920, 1080);
        let area = Rect::new(-2000, 830, 560, 90);
        let view = source_strip(source, area).unwrap();
        assert_eq!(view, Rect::new(0, 1030, 480, 50));
        assert_eq!(source_strip(source, Rect::new(0, 0, 2, 2)), None);
        let edge = Rect::new(0, 0, 1920, 1030);
        assert!(outside_damage(view, 1920, 1080, DAMAGE_LIMIT, |_| Some(edge)));
        let pixel = Rect::new(479, 1030, 1, 1);
        assert!(!outside_damage(view, 1920, 1080, 2, |i| {
            Some(if i == 0 { edge } else { pixel })
        }));
    }

    #[test]
    fn uncertain_damage_and_invalid_views_force_full_updates() {
        let view = Rect::new(4, 20, 50, 12);
        assert!(!outside_damage(view, 64, 32, 0, |_| panic!()));
        assert!(!outside_damage(view, 64, 32, 17, |_| panic!()));
        assert!(!outside_damage(view, 64, 32, 2, |i| {
            (i == 0).then_some(Rect::new(0, 0, 1, 1))
        }));
        for bad in [
            Rect::new(-1, 0, 1, 1),
            Rect::new(0, -1, 1, 1),
            Rect::new(3, 2, 0, 1),
            Rect::new(3, 2, 1, -1),
            Rect::new(63, 0, 2, 1),
            Rect::new(0, 31, 1, 2),
            Rect::new(i32::MAX, 0, 1, 1),
            Rect::new(0, 1, 1, i32::MAX),
        ] {
            assert!(!outside_damage(view, 64, 32, 1, |_| Some(bad)));
            assert!(!outside_damage(bad, 64, 32, 1, |_| panic!()));
        }
    }
}
