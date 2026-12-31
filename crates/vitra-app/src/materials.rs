//! Persistent optical settings only. Capture consent and application pins never enter this format.
// Adapted 2026-12-31 from MacDock 0.8.4 e625164 src/config/storage.rs (MIT).
// Copyright (c) 2026 Jayson Christopher Lim. See third-party/licenses/MacDock.txt.
// Vitra keeps the bounded reader, writer lock and backup-before-replace transaction,
// splitting replacement at the renderer receipt and reusing the Dock's Staged files.

use crate::dock::{local_settings_dir, regular_path, Staged};
use serde::{Deserialize, Serialize};
use std::fs::{self, File};
use std::io::{self, Error, ErrorKind, Read};
use std::path::{Path, PathBuf};
use vitra_core::{Material, Preset};

const VERSION: u32 = 1;
const MAX_CONFIG_BYTES: u64 = 16 * 1024;

// Remote derives keep the core independent of the on-disk schema.
#[derive(Serialize, Deserialize)]
#[serde(remote = "Material", deny_unknown_fields)]
struct Optical {
    transparency: f32,
    blur: f32,
    refraction: f32,
    highlight: f32,
    dispersion: f32,
    radius: f32,
    edge: f32,
    shadow: f32,
    tint_rgb: u32,
}

#[derive(Serialize, Deserialize)]
#[serde(remote = "Preset", rename_all = "lowercase")]
enum Selection {
    Clear,
    Frost,
}

#[derive(Clone, Copy, Debug, PartialEq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub(crate) struct Profiles {
    #[serde(with = "Optical")]
    pub clear: Material,
    #[serde(with = "Optical")]
    pub frost: Material,
    #[serde(with = "Selection")]
    pub selected: Preset,
}

impl Profiles {
    pub(crate) fn defaults(dock: bool) -> Self {
        let mut profiles = Self {
            clear: Preset::Clear.material(),
            frost: Preset::Frost.material(),
            selected: Preset::Clear,
        };
        if dock {
            profiles.clear.radius = 27.0;
            profiles.frost.radius = 27.0;
        }
        profiles
    }

    pub(crate) fn get(&self, preset: Preset) -> Material {
        match preset {
            Preset::Clear => self.clear,
            Preset::Frost => self.frost,
        }
    }

    pub(crate) fn set(&mut self, preset: Preset, material: Material) {
        match preset {
            Preset::Clear => self.clear = material,
            Preset::Frost => self.frost = material,
        }
        self.selected = preset;
    }

    pub(crate) fn valid(&self) -> bool {
        self.clear.valid() && self.frost.valid()
            && self.frost.refraction == 0.0 && self.frost.dispersion == 0.0
    }
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Config {
    version: u32,
    profiles: Profiles,
}

fn decode(text: &str) -> io::Result<Profiles> {
    let text = text.trim_start_matches('\u{feff}');
    let value: serde_json::Value = serde_json::from_str(text)
        .map_err(|error| Error::new(ErrorKind::InvalidData, error))?;
    // A newer format may have no recognizable profile fields. Check its
    // envelope first so that fallback never authorizes a downgrade on save.
    if value.get("version").is_some_and(|v| v.as_u64() != Some(VERSION.into())) {
        return Err(ErrorKind::Unsupported.into());
    }
    // Deserialize from the original text so duplicate keys are rejected.
    let mut parser = serde_json::Deserializer::from_str(text);
    let config: Config = serde_path_to_error::deserialize(&mut parser)
        .map_err(|error| Error::new(ErrorKind::InvalidData, error))?;
    // Serde can also deserialize positional arrays into structs.
    let profiles = &value["profiles"];
    if !profiles["clear"].is_object() || !profiles["frost"].is_object()
        || !profiles["selected"].is_string() || !config.profiles.valid()
    {
        return Err(ErrorKind::InvalidData.into());
    }
    Ok(config.profiles)
}

fn checked_read(path: &Path) -> io::Result<Option<Profiles>> {
    match regular_path(path, false) {
        Ok(()) => {}
        Err(e) if e.kind() == ErrorKind::NotFound => return Ok(None),
        Err(e) => return Err(e),
    }
    let handle = File::open(path)?;
    if handle.metadata()?.len() > MAX_CONFIG_BYTES {
        return Err(ErrorKind::FileTooLarge.into());
    }
    let mut text = String::new();
    handle.take(MAX_CONFIG_BYTES + 1).read_to_string(&mut text)?;
    if text.len() as u64 > MAX_CONFIG_BYTES {
        return Err(ErrorKind::FileTooLarge.into());
    }
    decode(&text).map(Some)
}

fn encode_config(profiles: &Profiles) -> io::Result<Vec<u8>> {
    if !profiles.valid() {
        return Err(ErrorKind::InvalidData.into());
    }
    let bytes = serde_json::to_vec_pretty(&Config { version: VERSION, profiles: *profiles })?;
    if bytes.len() as u64 > MAX_CONFIG_BYTES {
        return Err(ErrorKind::FileTooLarge.into());
    }
    Ok(bytes)
}

pub(crate) struct Store {
    path: Option<PathBuf>,
    dock: bool,
    pub(crate) safe_start: bool,
}

pub(crate) struct Draft {
    path: PathBuf,
    previous: Profiles,
    dock: bool,
    next: Staged,
    backup: Staged,
    _writer: File,
}

// Check both destinations even if the primary is healthy. A newer backup
// must survive too. Only corrupt data is recoverable on an explicit save.
fn check_current(path: &Path, dock: bool, expected: &Profiles) -> io::Result<()> {
    regular_path(path.parent().ok_or(ErrorKind::InvalidInput)?, true)?;
    let recover = |file: &Path| match checked_read(file) {
        Err(e) if e.kind() == ErrorKind::InvalidData => Ok(None),
        result => result,
    };
    let primary = recover(path)?;
    let backup = recover(&path.with_extension("json.bak"))?;
    if primary.or(backup).unwrap_or_else(|| Profiles::defaults(dock)) != *expected {
        return Err(ErrorKind::AlreadyExists.into());
    }
    Ok(())
}

impl Store {
    pub(crate) fn open(dock: bool) -> (Self, Profiles) {
        Self::load(local_settings_dir(), dock)
    }

    fn load(directory: Option<PathBuf>, dock: bool) -> (Self, Profiles) {
        let name = if dock { "dock-materials.json" } else { "glass-materials.json" };
        let path = directory.map(|dir| dir.join(name));
        let mut safe_start = false;
        let saved = path.as_deref().and_then(|path| {
            if let Err(error) = regular_path(path.parent()?, true) {
                safe_start = error.kind() != ErrorKind::NotFound;
                return None;
            }
            let primary = checked_read(path);
            if let Ok(Some(valid)) = primary {
                return Some(valid);
            }
            let backup = checked_read(&path.with_extension("json.bak"));
            if let Ok(Some(valid)) = backup {
                return Some(valid);
            }
            // An empty first install is distinct from unreadable or damaged settings.
            safe_start = primary.is_err() || backup.is_err();
            None
        });
        (Self { path, dock, safe_start }, saved.unwrap_or_else(|| Profiles::defaults(dock)))
    }

    pub(crate) fn stage(&self, previous: &Profiles, next: &Profiles) -> io::Result<Draft> {
        let path = self.path.as_ref().ok_or(ErrorKind::NotFound)?;
        let directory = path.parent().ok_or(ErrorKind::InvalidInput)?;
        fs::create_dir_all(directory)?;
        regular_path(directory, true)?;
        let lock = path.with_extension("json.lock");
        if let Err(e) = regular_path(&lock, false) {
            if e.kind() != ErrorKind::NotFound {
                return Err(e);
            }
        }
        // One writer per profile, held across the asynchronous renderer reply.
        let writer = fs::OpenOptions::new().create(true).truncate(false).read(true).write(true).open(lock)?;
        writer.try_lock().map_err(Error::from)?;
        check_current(path, self.dock, previous)?;
        Ok(Draft {
            path: path.clone(),
            previous: *previous,
            dock: self.dock,
            next: Staged::write_bytes(path, &encode_config(next)?)?,
            backup: Staged::write_bytes(&path.with_extension("json.bak"), &encode_config(previous)?)?,
            _writer: writer,
        })
    }
}

impl Draft {
    pub(crate) fn commit(self) -> io::Result<()> {
        check_current(&self.path, self.dock, &self.previous)?;
        self.backup.commit(&self.path.with_extension("json.bak"))?;
        self.next.commit(&self.path)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn folder(case: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("vitra-materials-{case}-{}", std::process::id()));
        fs::create_dir(&dir).unwrap();
        dir
    }

    #[test]
    fn strict_schema_rejects_unknown_duplicate_and_out_of_range_values() {
        let profiles = Profiles::defaults(false);
        let text = String::from_utf8(encode_config(&profiles).unwrap()).unwrap();
        assert_eq!(decode(&format!("\u{feff}{text}")).unwrap(), profiles);
        assert!(decode(&format!("{text} null")).is_err());
        assert!(decode(&text.replacen('{', r#"{"version":1,"#, 1)).is_err());
        let mut value: serde_json::Value = serde_json::from_str(&text).unwrap();
        value["profiles"]["frost"]["tint_rgb"] = "rgb".into();
        let error = decode(&value.to_string()).unwrap_err();
        assert!(error.to_string().contains("profiles.frost.tint_rgb"), "{error}");
        value["profiles"]["frost"]["tint_rgb"] = 0x100_0000.into();
        assert!(decode(&value.to_string()).is_err());
        value["profiles"]["frost"]["tint_rgb"] = 0.into();
        value["profiles"]["frost"]["refraction"] = 1.into();
        assert!(decode(&value.to_string()).is_err());
        value["profiles"]["frost"]["refraction"] = 0.into();
        value["profiles"]["clear"]["capture"] = true.into();
        assert!(decode(&value.to_string()).is_err());
        let mut invalid = profiles;
        invalid.clear.shadow = f32::NAN;
        assert!(encode_config(&invalid).is_err());
    }

    #[test]
    fn only_acknowledged_edits_persist_and_restore_the_previous_good_backup() {
        let dir = folder("apply");
        let load = |dock| Store::load(Some(dir.clone()), dock);
        let (store, defaults) = load(false);
        assert_eq!(defaults.clear.radius, 38.0);
        let path = store.path.as_ref().unwrap();
        let backup = path.with_extension("json.bak");
        let mut first = defaults;
        let mut material = first.get(Preset::Frost);
        material.blur = 0.27;
        first.set(Preset::Frost, material);
        assert_eq!(first.selected, Preset::Frost);
        assert_eq!(first.clear, defaults.clear);
        let draft = store.stage(&defaults, &first).unwrap();
        assert!(!path.exists() && !backup.exists());
        assert!(store.stage(&defaults, &first).is_err());
        drop(draft);
        assert_eq!(fs::read_dir(&dir).unwrap().count(), 1); // Only the lock file.
        store.stage(&defaults, &first).unwrap().commit().unwrap();
        assert_eq!(load(false).1, first);
        assert_eq!(load(true).1.clear.radius, 27.0);
        assert_eq!(load(true).1.frost.radius, 27.0);
        assert!(store.stage(&defaults, &first).is_err()); // Stale instance.
        store.stage(&first, &defaults).unwrap().commit().unwrap();
        assert_eq!(load(false).1, defaults);
        assert_eq!(checked_read(&backup).unwrap(), Some(first));
        fs::write(path, "{").unwrap();
        assert_eq!(load(false).1, first);
        store.stage(&first, &defaults).unwrap().commit().unwrap();
        assert_eq!(checked_read(&backup).unwrap(), Some(first));
        assert_eq!(load(false).1, defaults);
        fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn start_solid_only_if_no_valid_copy_can_recover_damaged_settings() {
        let dir = folder("recovery");
        let load = || Store::load(Some(dir.clone()), false).0;
        let store = load();
        assert!(!store.safe_start);
        let path = store.path.unwrap();
        fs::write(&path, "{").unwrap();
        assert!(load().safe_start);
        let backup = path.with_extension("json.bak");
        fs::write(&backup, encode_config(&Profiles::defaults(false)).unwrap()).unwrap();
        assert!(!load().safe_start);
        fs::write(&backup, "null").unwrap();
        assert!(load().safe_start);
        fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn oversized_and_newer_files_survive_fallback_and_delayed_receipts() {
        let dir = folder("version");
        let (store, initial) = Store::load(Some(dir.clone()), true);
        let path = store.path.as_ref().unwrap();
        let backup = path.with_extension("json.bak");
        let mut next = initial;
        next.clear.edge = 5.0;
        let draft = store.stage(&initial, &next).unwrap();
        let future = r#"{"version":2,"new_profiles":[]}"#;
        fs::write(path, future).unwrap();
        assert!(draft.commit().is_err());
        assert_eq!(fs::read_to_string(path).unwrap(), future);
        assert!(!backup.exists());
        fs::write(&backup, encode_config(&next).unwrap()).unwrap();
        assert_eq!(Store::load(Some(dir.clone()), true).1, next);
        assert!(store.stage(&next, &initial).is_err());
        fs::write(path, encode_config(&initial).unwrap()).unwrap();
        fs::write(&backup, future).unwrap();
        assert!(store.stage(&initial, &next).is_err());
        assert_eq!(fs::read_to_string(&backup).unwrap(), future);
        fs::remove_file(&backup).unwrap();
        File::create(path).unwrap().set_len(MAX_CONFIG_BYTES + 1).unwrap();
        assert_eq!(checked_read(path).unwrap_err().kind(), ErrorKind::FileTooLarge);
        assert!(store.stage(&initial, &next).is_err());
        assert_eq!(fs::metadata(path).unwrap().len(), MAX_CONFIG_BYTES + 1);
        fs::remove_dir_all(dir).unwrap();
    }
}
