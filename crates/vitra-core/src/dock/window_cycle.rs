//! Stable cycling order within each running application.
// Adapted 2026-12-31 from Yuniuy/MacDock e625164, src/dock/window_cycle.rs.
// Copyright (c) 2026 Jayson Christopher Lim. MIT.
// Vitra uses session tokens instead of HWNDs and filters the inventory like Pins.

use super::{Group, Pins, Window};
use std::collections::BTreeMap;

fn next_in_ring(ring: &[u64], cur: u64, alive: impl Fn(u64) -> bool) -> Option<u64> {
    let at = ring.iter().position(|&h| h == cur)?;
    (1..ring.len())
        .map(|k| ring[(at + k) % ring.len()])
        .find(|&h| alive(h))
}

fn update_ring(ring: &mut Vec<u64>, now: &[u64]) {
    ring.retain(|h| now.contains(h));
    for h in now {
        if !ring.contains(h) {
            ring.push(*h);
        }
    }
}

/// One instance per native catalog session. Never persist these tokens.
#[derive(Default)]
pub struct WindowCycles {
    rings: BTreeMap<u64, Ring>,
}

#[derive(Default)]
struct Ring {
    order: Vec<u64>,
    observed: Vec<u64>,
    active: Option<u64>,
    ambiguous: bool,
}

impl WindowCycles {
    /// Group and cycle the same accepted tokens in one pass. Only window
    /// snapshots update the ring. A proposal alone never moves the cursor.
    pub fn groups(
        &mut self,
        pins: &Pins,
        windows: impl IntoIterator<Item = Window>,
        limit: usize,
    ) -> Vec<Group> {
        for ring in self.rings.values_mut() {
            ring.observed.clear();
            ring.active = None;
            ring.ambiguous = false;
        }
        let groups = pins.groups_observed(windows, limit, |window| {
            let ring = self.rings.entry(window.app).or_default();
            ring.observed.push(window.token);
            if window.active && ring.active.replace(window.token).is_some() {
                ring.ambiguous = true;
            }
        });
        self.rings.retain(|_, ring| {
            update_ring(&mut ring.order, &ring.observed);
            !ring.order.is_empty()
        });
        groups
    }

    /// Enter a background group through its topmost window. Once focused,
    /// follow the stable order even if Windows reorders the entire Z-stack.
    pub fn target(&self, app: u64) -> Option<u64> {
        let ring = self.rings.get(&app)?;
        if ring.ambiguous || ring.order.len() < 2 {
            return None;
        }
        match ring.active {
            Some(current) => next_in_ring(&ring.order, current, |_| true),
            None => ring.observed.first().copied(),
        }
    }

    /// Use the observed foreground token as the cursor. A failed activation
    /// never advances it. The native host must revalidate the selected token
    /// during activation, since a window can close after the liveness check.
    pub fn activate_next(
        &self,
        app: u64,
        current: u64,
        alive: impl Fn(u64) -> bool,
        activate: impl FnOnce(u64) -> bool,
    ) -> Option<u64> {
        let next = next_in_ring(&self.rings.get(&app)?.order, current, alive)?;
        activate(next).then_some(next)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn a_click_steps_through_every_window_and_comes_round() {
        let ring = [10, 20, 30];
        let all = |_| true;
        assert_eq!(next_in_ring(&ring, 10, all), Some(20));
        assert_eq!(next_in_ring(&ring, 20, all), Some(30));
        assert_eq!(next_in_ring(&ring, 30, all), Some(10));
        assert_eq!(next_in_ring(&ring, 10, |h| h != 20), Some(30));
        assert_eq!(next_in_ring(&ring, 10, |h| h == 10), None);
        assert_eq!(next_in_ring(&ring, 99, all), None);
        assert_eq!(next_in_ring(&[10], 10, all), None);
    }

    #[test]
    fn the_ring_keeps_its_order_when_focus_reshuffles_the_windows() {
        let mut ring = Vec::new();
        update_ring(&mut ring, &[3, 2, 1]);
        assert_eq!(ring, [3, 2, 1]);
        update_ring(&mut ring, &[1, 3, 2]);
        assert_eq!(ring, [3, 2, 1]);
        update_ring(&mut ring, &[4, 1, 3]);
        assert_eq!(ring, [3, 1, 4]);
        update_ring(&mut ring, &[]);
        assert!(ring.is_empty());
    }

    fn window(app: u64, token: u64) -> Window {
        Window {
            app,
            token,
            active: false,
            label: String::new(),
        }
    }

    #[test]
    fn only_confirmed_activations_advance_the_foreground() {
        let mut cycles = WindowCycles::default();
        let pins = Pins::default();
        let max = u64::MAX;
        let _ = cycles.groups(&pins, [window(2, max), window(2, 5), window(2, 6)], 40);
        assert_eq!(cycles.target(2), Some(max));
        let _ = cycles.groups(&pins, [window(2, 6), window(2, 5), window(2, max)], 40);
        assert_eq!(cycles.target(2), Some(6));
        let all = |_| true;
        assert_eq!(cycles.activate_next(2, max, all, |_| false), None);
        assert_eq!(cycles.activate_next(2, max, all, all), Some(5));
        assert_eq!(cycles.activate_next(2, 5, |t| t != 6, all), Some(max));
    }

    #[test]
    fn duplicate_and_invalid_tokens_never_cross_app_boundaries() {
        let mut cycles = WindowCycles::default();
        let pins = Pins::default();
        let windows = [
            window(1, 7),
            window(1, 0),
            window(256, 7),
            window(55, 8),
            window(256, 8),
            window(256, 9),
        ];
        let groups = cycles.groups(&pins, windows, 40);
        assert_eq!(groups.iter().find(|g| g.app == 256).unwrap().count, 2);
        assert_eq!(cycles.target(256), Some(8));
        assert_eq!(cycles.target(1), None);
        let all = |_| true;
        assert_eq!(cycles.activate_next(1, 7, all, |_| panic!()), None);
        assert_eq!(cycles.activate_next(256, 7, all, |_| panic!()), None);
        assert_eq!(cycles.activate_next(256, 9, all, all), Some(8));
        let _ = cycles.groups(&pins, [], 40);
        assert_eq!(cycles.target(256), None);
        assert_eq!(cycles.activate_next(256, 9, all, |_| panic!()), None);
    }
}
