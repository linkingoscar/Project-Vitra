//! In-memory tray ordering. No shell access or icon callbacks.
// Adapted 2026-12-31 from eythaann/Seelen-UI 63c14f8, AGPL-3.0-or-later.
// Seelen UI contributors, src/background/system_modules/system_tray/domain.rs.
// Vitra separates preferences from session-scoped icon IDs and protocol versions.

use std::collections::{HashMap, HashSet};

/// A preference key shared by instances, never an authorization to send actions.
#[derive(Clone, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub struct TrayKey(String);

impl TrayKey {
    pub fn key_for(executable: &str, uid: Option<u32>, guid: Option<u128>) -> Option<Self> {
        if let Some(id) = guid.filter(|id| *id != 0) {
            return Some(Self(format!("{id:032x}")));
        }
        let uid = uid?;
        if executable.is_empty() || executable.contains('\0') {
            return None;
        }
        Some(Self(format!("{}::{uid}", executable.to_lowercase())))
    }
}

pub struct Icon {
    pub session_id: u64,
    pub key: Option<TrayKey>,
    pub version: Option<u32>,
}

struct Config {
    key: TrayKey,
    promoted: bool,
}

#[derive(Default)]
pub struct Tray {
    epoch: u64,
    configs: Vec<Config>,
    icons: Vec<Icon>,
}

impl Tray {
    pub fn epoch(&self) -> u64 {
        self.epoch
    }

    /// Retire all live identities, retaining only the user's order and promotion.
    pub fn restart(&mut self) {
        self.icons.clear();
        self.epoch = self.epoch.wrapping_add(1);
    }

    /// Replace a complete list atomically. An invalid or late snapshot cannot
    /// mix an expired owner or protocol version into the current session.
    pub fn refresh(&mut self, epoch: u64, icons: Vec<Icon>) -> bool {
        let mut seen = HashSet::new();
        if self.epoch != epoch
            || icons
                .iter()
                .any(|icon| icon.session_id == 0 || !seen.insert(icon.session_id))
        {
            return false;
        }
        self.icons = icons;
        true
    }

    pub fn set_promoted(&mut self, key: TrayKey, promoted: bool) {
        match self.configs.iter_mut().find(|config| config.key == key) {
            Some(config) => config.promoted = promoted,
            None => self.configs.push(Config { key, promoted }),
        }
    }

    /// Persist user preferences in slot order, including absent applications.
    /// The caller never needs access to the session handles or icon metadata.
    pub fn preferences(&self) -> impl Iterator<Item = (&TrayKey, bool)> {
        self.configs.iter().map(|config| (&config.key, config.promoted))
    }

    /// Refill only the slots belonging to these keys. Hidden or absent apps
    /// keep their own slots, repeated keys count once and new ones start folded.
    pub fn reorder(&mut self, keys: &[TrayKey]) {
        let mut seen = HashSet::new();
        let mut sorted = Vec::new();
        for key in keys {
            if seen.insert(key) {
                sorted.push(key);
                if !self.configs.iter().any(|config| &config.key == key) {
                    self.set_promoted(key.clone(), false);
                }
            }
        }
        let slots: Vec<_> = self
            .configs
            .iter()
            .enumerate()
            .filter(|(_, config)| seen.contains(&config.key))
            .map(|(index, _)| index)
            .collect();
        let mut by_key: HashMap<_, _> = slots
            .iter()
            .map(|&i| (&self.configs[i].key, self.configs[i].promoted))
            .collect();
        let ordered: Vec<_> = sorted
            .into_iter()
            .map(|key| Config {
                key: key.clone(),
                promoted: by_key.remove(key).unwrap_or(false),
            })
            .collect();
        for (slot, config) in slots.into_iter().zip(ordered) {
            self.configs[slot] = config;
        }
    }

    /// Return the toolbar and overflow in display order. Unknown icons remain
    /// accessible in overflow, after the icons with user preferences.
    pub fn layout(&self) -> (Vec<&Icon>, Vec<&Icon>) {
        let positions: HashMap<_, _> = self
            .configs
            .iter()
            .enumerate()
            .map(|(index, config)| (&config.key, index))
            .collect();
        let position = |icon: &Icon| {
            icon.key
                .as_ref()
                .and_then(|key| positions.get(key).copied())
                .unwrap_or(usize::MAX)
        };
        let mut icons: Vec<_> = self.icons.iter().collect();
        icons.sort_by(|a, b| {
            position(a)
                .cmp(&position(b))
                .then_with(|| a.key.cmp(&b.key))
                .then_with(|| a.session_id.cmp(&b.session_id))
        });
        icons.into_iter().partition(|icon| {
            self.configs
                .get(position(icon))
                .is_some_and(|config| config.promoted)
        })
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn key(id: u32) -> TrayKey {
        TrayKey::key_for("C:\\App.exe", Some(id), None).unwrap()
    }

    fn icon(session_id: u64, id: u32) -> Icon {
        Icon {
            session_id,
            key: Some(key(id)),
            version: Some(4),
        }
    }

    fn ids(icons: Vec<&Icon>) -> Vec<u64> {
        icons.into_iter().map(|icon| icon.session_id).collect()
    }

    #[test]
    fn guid_has_priority_and_executable_keys_ignore_case() {
        let guid = TrayKey::key_for("", None, Some(1));
        assert!(guid.is_some());
        assert!(TrayKey::key_for("a.exe", Some(3), Some(1)) == guid);
        assert!(TrayKey::key_for("c:\\APP.exe", Some(3), None) == Some(key(3)));
        assert!(TrayKey::key_for("", Some(3), None).is_none());
        assert!(TrayKey::key_for("a.exe", None, Some(0)).is_none());
    }

    #[test]
    fn instances_share_settings_but_remain_separately_addressable() {
        let mut tray = Tray::default();
        tray.set_promoted(key(1), false);
        tray.set_promoted(key(2), true);
        let icons = vec![icon(5, 3), icon(4, 2), icon(3, 1), icon(2, 2)];
        assert!(tray.refresh(tray.epoch(), icons));
        let (bar, overflow) = tray.layout();
        assert_eq!(ids(bar), [2, 4]);
        assert_eq!(ids(overflow), [3, 5]);
        tray.set_promoted(key(2), false);
        assert_eq!(ids(tray.layout().1), [3, 2, 4, 5]);
    }

    #[test]
    fn partial_reorder_preserves_unrelated_slots_and_promotion() {
        let mut tray = Tray::default();
        tray.reorder(&[key(1), key(2), key(3)]);
        tray.set_promoted(key(1), true);
        tray.reorder(&[key(4), key(1), key(4)]);
        let icons = (1..=4).map(|id| icon(id.into(), id)).collect();
        assert!(tray.refresh(tray.epoch(), icons));
        assert_eq!(ids(tray.layout().0), [1]);
        tray.set_promoted(key(1), false);
        assert_eq!(ids(tray.layout().1), [4, 2, 3, 1]);
    }

    #[test]
    fn restart_invalidates_late_versions_and_reused_session_ids() {
        let mut tray = Tray::default();
        let old = tray.epoch();
        tray.set_promoted(key(1), true);
        assert!(tray.refresh(old, vec![icon(1, 1)]));
        tray.restart();
        assert!(!tray.refresh(old, vec![icon(1, 1)]));
        assert!(tray.layout().0.is_empty());
        let mut new = icon(1, 1);
        new.version = None;
        assert!(tray.refresh(tray.epoch(), vec![new]));
        assert!(!tray.refresh(tray.epoch(), vec![icon(2, 1), icon(2, 2)]));
        assert_eq!(tray.layout().0[0].version, None);
    }
}
