//! Stable application groups and the small allowlist of launchable pins.

use std::collections::{BTreeMap, BTreeSet};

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
pub struct Pins(Vec<u64>);

impl Default for Pins {
    fn default() -> Self {
        Self((1..=6).collect())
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
        if ids.is_empty() || ids.len() > LABELS.len() {
            return None;
        }
        for (index, &id) in ids.iter().enumerate() {
            if builtin(id).is_none() || ids[..index].contains(&id) {
                return None;
            }
        }
        Some(Self(ids))
    }

    pub fn ids(&self) -> &[u64] {
        &self.0
    }

    /// Edits refer to stable application IDs, never indexes from an old frame.
    pub fn edited(&self, edit: Edit) -> Option<Self> {
        let mut ids = self.0.clone();
        match edit {
            Edit::Toggle(id) => {
                if let Some(index) = ids.iter().position(|&app| app == id) {
                    ids.remove(index);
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
        Self::from_ids(ids)
    }

    /// Only application identities and labels cross the ABI. Window titles
    /// remain in the native window chooser and never enter the pin file.
    pub fn groups(&self, windows: impl IntoIterator<Item = Window>, limit: usize) -> Vec<Group> {
        let mut live = BTreeMap::new();
        let mut seen = BTreeSet::new();
        for window in windows {
            let app = window.app;
            if (app < 256 && builtin(app).is_none()) || window.token == 0 || !seen.insert(window.token) {
                continue;
            }
            let group = live.entry(app).or_insert_with(|| Group {
                app,
                count: 0,
                active: false,
                pinned: false,
                label: builtin(app).map(str::to_owned).unwrap_or(window.label),
            });
            group.count += 1;
            group.active |= window.active;
        }
        let mut groups = Vec::new();
        for &app in self.0.iter().take(limit) {
            let mut group = live.remove(&app).unwrap_or_else(|| Group {
                app,
                count: 0,
                active: false,
                pinned: true,
                label: builtin(app).unwrap().to_owned(),
            });
            group.pinned = true;
            groups.push(group);
        }
        // Enumeration follows the foreground Z-order. Sorting the session IDs
        // avoids moving a running icon every time users switch windows.
        for group in live.into_values() {
            if groups.len() < limit {
                groups.push(group);
            } else if group.active && groups.len() > self.0.len() {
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
