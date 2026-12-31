//! Keep only display preferences. Shell names, runtime IDs and actions never
//! enter the store. Seelen's ordering policy preserves slots for absent apps.
use super::{create_settings_dir, local_settings_dir, profile_writer, regular_path, Staged};
use serde::{Deserialize, Serialize};
use std::collections::{HashMap, HashSet};
use std::fs::File;
use std::io::{self, ErrorKind, Read};
use std::path::Path;
use vitra_core::tray::{Icon, Tray, TrayKey};
use vitra_sys::dock_storage;

const NAME: &str = "dock-tray-v1.dat";
const MAX_BYTES: u64 = 48 * 1024;
const MAX_SLOTS: usize = 256;
const PROMOTED: u32 = 1 << 31;

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Entry {
    key: u64,
    promoted: bool,
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Preferences {
    version: u32,
    shortcuts: Vec<Entry>,
    system: Vec<Entry>,
}

fn read(path: &Path) -> io::Result<Preferences> {
    match regular_path(path, false) {
        Err(e) if e.kind() == ErrorKind::NotFound => {
            return Ok(Preferences { version: 1, shortcuts: vec![], system: vec![] });
        }
        result => result?,
    }
    let mut bytes = Vec::new();
    File::open(path)?.take(MAX_BYTES + 1).read_to_end(&mut bytes)?;
    if bytes.len() as u64 > MAX_BYTES { return Err(ErrorKind::FileTooLarge.into()); }
    let mut clear = dock_storage::unprotect(&bytes)?;
    let data = serde_json::from_slice::<Preferences>(&clear);
    clear.fill(0);
    let prefs = data?;
    if prefs.version != 1 { return Err(ErrorKind::Unsupported.into()); }
    for group in [&prefs.shortcuts, &prefs.system] {
        let mut seen = HashSet::new();
        if group.len() > MAX_SLOTS || group.iter().any(|e| e.key == 0 || !seen.insert(e.key)) {
            return Err(ErrorKind::InvalidData.into());
        }
    }
    Ok(prefs)
}

fn apply(saved: &mut Vec<Entry>, rows: &mut [u32], keys: &[u64], save: bool) -> Option<bool> {
    if rows.is_empty() || rows.len() > 64 || rows.len() != keys.len() { return None; }
    let key_for = |id: u64| TrayKey::key_for("", None, Some(u128::from(id)));
    let mut tray = Tray::default();
    let mut stable = HashMap::new();
    for entry in saved.iter() {
        let key = key_for(entry.key)?;
        stable.insert(key.clone(), entry.key);
        tray.set_promoted(key, entry.promoted);
    }
    let mut visible = Vec::new();
    let mut icons = Vec::new();
    for &row in rows.iter() {
        let id = row & !PROMOTED;
        let identity = *keys.get(id.checked_sub(1)? as usize)?;
        let unique = identity != 0 && keys.iter().filter(|&&k| k == identity).count() == 1;
        let key = if unique {
            let key = key_for(identity)?;
            visible.push(key.clone());
            key
        } else {
            // Ambiguous icons stay independently editable for this menu only.
            TrayKey::key_for("temporary", Some(id), None)?
        };
        if save || !stable.contains_key(&key) {
            tray.set_promoted(key.clone(), row & PROMOTED != 0);
        }
        if unique { stable.insert(key.clone(), identity); }
        icons.push(Icon { session_id: id.into(), key: Some(key), version: None });
    }
    if !tray.refresh(tray.epoch(), icons) { return None; }
    if save {
        tray.reorder(&visible);
        let mut updated: Vec<_> = tray.preferences().filter_map(|(key, promoted)| {
            Some(Entry { key: *stable.get(key)?, promoted })
        }).collect();
        // Retain currently visible icons when pruning stale fingerprints.
        let mut excess = updated.len().saturating_sub(MAX_SLOTS);
        updated.retain(|entry| {
            if excess > 0 && !keys.contains(&entry.key) {
                excess -= 1;
                return false;
            }
            true
        });
        *saved = updated;
        return Some(visible.len() == rows.len());
    }
    let (bar, overflow) = tray.layout();
    let ordered = bar.into_iter().map(|icon| icon.session_id as u32 | PROMOTED)
        .chain(overflow.into_iter().map(|icon| icon.session_id as u32));
    for (row, value) in rows.iter_mut().zip(ordered) { *row = value; }
    Some(true)
}

fn transact(
    directory: &Path, rows: &mut [u32], keys: &[u64], system: bool, save: bool,
) -> io::Result<bool> {
    let path = directory.join(NAME);
    let _writer = if save {
        create_settings_dir(directory)?;
        Some(profile_writer(&path.with_extension("dat.lock"))?)
    } else {
        regular_path(directory, true)?;
        None
    };
    let mut prefs = read(&path)?;
    let group = if system { &mut prefs.system } else { &mut prefs.shortcuts };
    let complete = apply(group, rows, keys, save).ok_or(ErrorKind::InvalidData)?;
    if save {
        let mut clear = serde_json::to_vec(&prefs)?;
        let protected = dock_storage::protect(&clear);
        clear.fill(0);
        let bytes = protected?;
        if bytes.len() as u64 > MAX_BYTES { return Err(ErrorKind::FileTooLarge.into()); }
        Staged::write_bytes(&path, &bytes)?.commit(&path)?;
    }
    Ok(complete)
}

pub(super) fn preferences(rows: &mut [u32], keys: &[u64], system: bool, save: bool) -> bool {
    local_settings_dir().is_some_and(|directory| {
        transact(&directory, rows, keys, system, save).unwrap_or(false)
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    #[test]
    fn tray_preferences_survive_restart_new_ids_and_temporarily_missing_apps() {
        let dir = std::env::temp_dir().join(format!("vitra-tray-{}", std::process::id()));
        fs::create_dir(&dir).unwrap();
        let p = PROMOTED;
        let mut first = [p | 3, p | 1, 2];
        let mut shortcuts = [p | 2, 1];
        transact(&dir, &mut first, &[11, 22, 33], true, true).unwrap();
        transact(&dir, &mut shortcuts, &[1, 2], false, true).unwrap();
        let mut reloaded = [p | 1, p | 2, p | 3, p | 4];
        transact(&dir, &mut reloaded, &[22, 11, 33, 44], true, false).unwrap();
        assert_eq!(reloaded, [p | 3, p | 2, p | 4, 1]);
        transact(&dir, &mut [p | 1, p | 2], &[11, 33], true, true).unwrap();
        transact(&dir, &mut reloaded, &[22, 11, 33, 44], true, false).unwrap();
        assert_eq!(reloaded, [p | 2, p | 3, p | 4, 1]);
        let mut menu = [p | 1, 2];
        transact(&dir, &mut menu, &[1, 2], false, false).unwrap();
        assert_eq!(menu, shortcuts);
        let file = dir.join(NAME);
        assert!(!fs::read(&file).unwrap().windows(9).any(|s| s == b"shortcuts"));
        let lock = profile_writer(&file.with_extension("dat.lock")).unwrap();
        assert!(transact(&dir, &mut menu, &[1, 2], false, true).is_err());
        drop(lock);
        fs::write(&file, b"corrupt").unwrap();
        assert!(transact(&dir, &mut menu, &[1, 2], false, true).is_err());
        assert_eq!(fs::read(file).unwrap(), b"corrupt");
        fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn ambiguous_or_unidentified_entries_do_not_inherit_or_overwrite_preferences() {
        let p = PROMOTED;
        let mut saved = vec![Entry { key: 8, promoted: false }];
        let mut rows = [p | 1, p | 2, p | 3, p | 4];
        let keys = [8, 8, 0, 9];
        assert_eq!(apply(&mut saved, &mut rows, &keys, false), Some(true));
        assert_eq!(rows, [p | 1, p | 2, p | 3, p | 4]);
        assert_eq!(apply(&mut saved, &mut rows, &keys, true), Some(false));
        assert_eq!(saved.len(), 2);
        assert_eq!((saved[0].key, saved[0].promoted), (8, false));
        assert_eq!(apply(&mut saved, &mut [1, 1], &[7, 8], true), None);
        assert_eq!(apply(&mut saved, &mut [1, 3], &[7, 8], true), None);
    }
}
