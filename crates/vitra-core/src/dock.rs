//! Stable built-ins and user-approved application groups. Launch data stays outside the core.

use std::collections::{BTreeMap, BTreeSet};

pub mod window_cycle;

const LABELS: [&str; 8] = [
    "文件资源管理器",
    "Microsoft Edge",
    "记事本",
    "计算器",
    "画图",
    "设置",
    "终端",
    "任务管理器",
];

fn builtin(id: u64) -> Option<&'static str> {
    LABELS.get(usize::try_from(id.checked_sub(1)?).ok()?).copied()
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Pins {
    ids: Vec<u64>,
    custom: BTreeMap<u64, String>,
}

impl Default for Pins {
    fn default() -> Self {
        Self { ids: (1..=6).collect(), custom: BTreeMap::new() }
    }
}

#[derive(Clone, Copy)]
pub enum Edit {
    Toggle(u64),
    Move { from: u64, to: u64 },
}

pub struct Window {
    pub app: u64,
    pub token: u64,
    pub active: bool,
    pub label: String,
}

#[derive(Debug, PartialEq, Eq)]
pub struct Group {
    pub app: u64,
    pub count: u32,
    pub active: bool,
    pub pinned: bool,
    pub label: String,
}

impl Pins {
    pub fn from_ids(ids: Vec<u64>) -> Option<Self> {
        Self::from_catalog(ids, BTreeMap::new())
    }

    pub fn from_catalog(ids: Vec<u64>, custom: BTreeMap<u64, String>) -> Option<Self> {
        if ids.is_empty() || ids.len() > 40 || custom.len() > ids.len() {
            return None;
        }
        for (&id, name) in &custom {
            if !(16..=55).contains(&id) || !ids.contains(&id) || name.trim().is_empty()
                || name.contains('\0') || name.encode_utf16().count() > 63
            {
                return None;
            }
        }
        for (index, &id) in ids.iter().enumerate() {
            if (builtin(id).is_none() && !custom.contains_key(&id)) || ids[..index].contains(&id) {
                return None;
            }
        }
        Some(Self { ids, custom })
    }

    pub fn ids(&self) -> &[u64] {
        &self.ids
    }

    /// Edits refer to stable application IDs, never indexes from an old frame.
    pub fn edited(&self, edit: Edit) -> Option<Self> {
        let mut ids = self.ids.clone();
        let mut custom = self.custom.clone();
        match edit {
            Edit::Toggle(id) => {
                if let Some(index) = ids.iter().position(|&app| app == id) {
                    ids.remove(index);
                    custom.remove(&id);
                } else {
                    ids.push(id);
                }
            }
            Edit::Move { from, to } => {
                let source = ids.iter().position(|&app| app == from)?;
                let target = ids.iter().position(|&app| app == to)?;
                ids.remove(source);
                ids.insert(target, from);
            }
        }
        Self::from_catalog(ids, custom)
    }

    fn accept_window(&self, window: &Window, seen: &mut BTreeSet<u64>) -> bool {
        (window.app >= 256 || builtin(window.app).is_some() || self.custom.contains_key(&window.app))
            && window.token != 0
            && seen.insert(window.token)
    }

    /// Window snapshots carry only identity, state and application labels.
    /// Window titles remain in the native chooser and never enter the pin file.
    pub fn groups(&self, windows: impl IntoIterator<Item = Window>, limit: usize) -> Vec<Group> {
        self.groups_observed(windows, limit, |_| {})
    }

    fn groups_observed(
        &self,
        windows: impl IntoIterator<Item = Window>,
        limit: usize,
        mut observe: impl FnMut(&Window),
    ) -> Vec<Group> {
        let mut live = BTreeMap::new();
        let mut seen = BTreeSet::new();
        for window in windows {
            let app = window.app;
            if !self.accept_window(&window, &mut seen) {
                continue;
            }
            observe(&window);
            let group = live.entry(app).or_insert_with(|| Group {
                app,
                count: 0,
                active: false,
                pinned: false,
                label: builtin(app).map(str::to_owned)
                    .or_else(|| self.custom.get(&app).cloned()).unwrap_or(window.label),
            });
            group.count += 1;
            group.active |= window.active;
        }
        let mut groups = Vec::new();
        for &app in self.ids.iter().take(limit) {
            let mut group = live.remove(&app).unwrap_or_else(|| Group {
                app,
                count: 0,
                active: false,
                pinned: true,
                label: builtin(app).map(str::to_owned).unwrap_or_else(|| self.custom[&app].clone()),
            });
            group.pinned = true;
            groups.push(group);
        }
        // Enumeration follows the foreground Z-order. Sorting the session IDs
        // avoids moving a running icon every time users switch windows.
        for group in live.into_values() {
            if groups.len() < limit {
                groups.push(group);
            } else if group.active && groups.len() > self.ids.len() {
                groups[limit - 1] = group;
            }
        }
        groups
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn window(app: u64, token: u64, active: bool) -> Window {
        Window { app, token, active, label: "App".into() }
    }

    #[test]
    fn pin_edits_only_accept_known_application_ids() {
        let initial = Pins::from_ids(vec![1, 4, 3]).unwrap();
        let moved = initial.edited(Edit::Move { from: 1, to: 3 }).unwrap();
        assert_eq!(moved.ids(), &[4, 3, 1]);
        assert_eq!(moved.edited(Edit::Move { from: 1, to: 4 }), Some(initial.clone()));
        assert!(initial.edited(Edit::Move { from: 5, to: 1 }).is_none());
        assert!(initial.edited(Edit::Toggle(256)).is_none());
        assert!(Pins::from_ids(vec![1, 1]).is_none());
        assert!(Pins::from_ids(vec![4]).unwrap().edited(Edit::Toggle(4)).is_none());
        let pinned = initial.edited(Edit::Toggle(8)).unwrap();
        assert_eq!(pinned.edited(Edit::Toggle(8)), Some(initial));
    }

    #[test]
    fn custom_pins_keep_their_name_and_position_even_when_closed() {
        let pins = Pins::from_catalog(vec![1, 55], BTreeMap::from([(55, "Editor".into())])).unwrap();
        let live = pins.groups([window(55, 1, false), window(55, 2, true), window(16, 3, true)], 40);
        assert_eq!(live.len(), 2);
        assert_eq!((live[1].count, live[1].active, live[1].label.as_str()), (2, true, "Editor"));
        let reordered = pins.edited(Edit::Move { from: 55, to: 1 }).unwrap();
        let closed = reordered.groups([], 40);
        assert_eq!((closed[0].count, closed[0].active, closed[0].label.as_str()), (0, false, "Editor"));
        let removed = reordered.edited(Edit::Toggle(55)).unwrap();
        assert_eq!(removed.ids(), &[1]);
        assert!(removed.edited(Edit::Toggle(55)).is_none());
    }

    #[test]
    fn reserved_ids_require_registered_catalog_entries_and_capacity() {
        assert!(Pins::from_ids(vec![16]).is_none());
        for id in [1, 15, 56, 256] {
            assert!(Pins::from_catalog(vec![id], BTreeMap::from([(id, "X".into())])).is_none());
        }
        let entries = (16..=55).map(|id| (id, "App".into())).collect();
        let full = Pins::from_catalog((16..=55).collect(), entries).unwrap();
        assert!(full.edited(Edit::Toggle(1)).is_none());
        assert_eq!(full.groups([window(256, 1, true)], 40).len(), 40);
    }

    #[test]
    fn running_groups_survive_unpinning_and_ignore_duplicate_tokens() {
        let pins = Pins::from_ids(vec![3, 2]).unwrap();
        let windows = || [window(3, 7, false), window(3, 8, true), window(3, 7, false)];
        let groups = pins.groups(windows(), 40);
        assert_eq!((groups[0].count, groups[0].active, groups[0].pinned), (2, true, true));
        assert_eq!(groups[1].count, 0);
        let removed = pins.edited(Edit::Toggle(3)).unwrap().groups(windows(), 40);
        assert_eq!((removed[1].app, removed[1].count, removed[1].pinned), (3, 2, false));
    }

    #[test]
    fn switching_windows_does_not_reorder_icons() {
        let pins = Pins::from_ids(vec![2]).unwrap();
        let a = window(400, 1, true);
        let b = window(300, 2, false);
        let groups = pins.groups([a, b], 40);
        assert_eq!(groups.iter().map(|g| g.app).collect::<Vec<_>>(), [2, 300, 400]);
        let groups = pins.groups([window(300, 2, true), window(400, 1, false)], 40);
        assert_eq!(groups.iter().map(|g| g.app).collect::<Vec<_>>(), [2, 300, 400]);
        let groups = pins.groups([window(300, 2, false), window(400, 1, true)], 2);
        assert_eq!(groups[1].app, 400);
    }
}
