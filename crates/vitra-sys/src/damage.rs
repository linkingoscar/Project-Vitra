//! Monomorphized MacDock region policy for the native render thread.
//! No controller, locks, allocation, borrowed memory or GPU handles.
use vitra_core::positioning::Rect;
use vitra_core::regions::{outside_damage, source_strip, DAMAGE_LIMIT};

#[repr(C)]
#[derive(Default, Clone, Copy)]
struct Area { x: i32, y: i32, width: i32, height: i32 }

impl From<Area> for Rect {
    fn from(a: Area) -> Self {
        Self::new(a.x, a.y, a.width, a.height)
    }
}

impl From<Rect> for Area {
    fn from(r: Rect) -> Self {
        Self { x: r.x, y: r.y, width: r.width, height: r.height }
    }
}

#[repr(C)]
#[derive(Default, Clone, Copy)]
struct Damage {
    count: u32,
    areas: [Area; DAMAGE_LIMIT as usize],
}

#[repr(C)]
#[derive(Default, Clone, Copy)]
struct Plan { valid: u32, redraw: u32, local: Damage }

const _: () = assert!(std::mem::size_of::<Damage>() == 260 && std::mem::size_of::<Plan>() == 268);
type Policy = extern "C" fn(Area, Area, Area, Damage) -> Plan;
extern "C" {
    fn vg_register_damage(policy: Policy);
    #[cfg(test)]
    fn vg_plan_damage(frame: Area, storage: Area, view: Area, changed: Damage) -> Plan;
}

pub(super) fn register() {
    // SAFETY: the entry point is process-static, reentrant and has no context pointer.
    unsafe { vg_register_damage(plan) };
}

extern "C" fn plan(frame: Area, storage: Area, view: Area, changed: Damage) -> Plan {
    let frame = Rect::from(frame);
    let storage = Rect::from(storage);
    let view = Rect::from(view);
    if frame.x != 0 || frame.y != 0 || frame.intersection(storage) != Some(storage)
        || storage.intersection(view) != Some(view) || !(1..=DAMAGE_LIMIT).contains(&changed.count)
    {
        return Plan::default();
    }
    let mut result = Plan::default();
    for area in changed.areas.iter().take(changed.count as usize) {
        let rect = Rect::from(*area);
        // Partial copies are safe only if every entry, including unrelated
        // regions, is valid. Invalid metadata falls back to a complete copy.
        if frame.intersection(rect) != Some(rect) {
            return Plan::default();
        }
        if let Some(relative) = source_strip(storage, rect) {
            result.local.areas[result.local.count as usize] = relative.into();
            result.local.count += 1;
        }
    }
    let outside = outside_damage(view, frame.width as u32, frame.height as u32, changed.count,
                                 |i| changed.areas.get(i as usize).copied().map(Rect::from));
    result.redraw = u32::from(!outside);
    result.valid = 1;
    result
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn native_dispatch_clips_to_strip_and_preserves_hidden_pixels() {
        register();
        let call = |count, first: Rect| {
            let mut d = Damage { count, ..Damage::default() };
            d.areas[0] = first.into();
            d.areas[1] = Rect::new(120, 91, 1, 1).into();
            // SAFETY: values only, same repr(C) contract as the production call.
            unsafe { vg_plan_damage(Rect::new(0, 0, 320, 100).into(),
                                   Rect::new(0, 60, 320, 40).into(),
                                   Rect::new(100, 60, 120, 40).into(), d) }
        };
        let miss = call(1, Rect::new(0, 0, 320, 60));
        assert_eq!((miss.valid, miss.redraw, miss.local.count), (1, 0, 0));
        let side = call(1, Rect::new(10, 50, 5, 14));
        assert_eq!((side.valid, side.redraw, side.local.count), (1, 0, 1));
        assert_eq!(Rect::from(side.local.areas[0]), Rect::new(10, 0, 5, 4));
        let hit = call(2, Rect::new(10, 65, 2, 1));
        assert_eq!((hit.valid, hit.redraw, hit.local.count), (1, 1, 2));
        assert_eq!(Rect::from(hit.local.areas[1]), Rect::new(120, 31, 1, 1));
        for count in [0, 17, u32::MAX] {
            assert_eq!(call(count, Rect::new(1, 1, 2, 2)).valid, 0);
        }
        assert_eq!(call(2, Rect::new(i32::MAX, 1, 2, 2)).valid, 0);
    }
}
