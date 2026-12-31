//! Persistent appearance settings. Capture consent and application pins never enter this format.
// Adapted 2026-12-31 from MacDock 0.8.4 e625164 src/config/{storage,codec}.rs (MIT).
// Copyright (c) 2026 Jayson Christopher Lim. See third-party/licenses/MacDock.txt.
// Vitra keeps the bounded reader, writer lock and backup-before-replace transaction,
// splitting replacement at the renderer receipt and reusing the Dock's Staged files.

use crate::dock::{autohide::read_mode, local_settings_dir, regular_path, Staged};
use serde::{Deserialize, Serialize};
use std::fs::File;
use std::io::{self, Error, ErrorKind, Read};
use std::path::{Path, PathBuf};
use vitra_core::{Material, Preset};

const OPTICS_VERSION: u32 = 1;
const LAYOUT_VERSION: u32 = 2;
const THEME_VERSION: u32 = 3;
const DOCK_VERSION: u32 = 4;
const MAX_CONFIG_BYTES: u64 = 16 * 1024;

#[derive(Clone, Copy, Debug, PartialEq, Eq, Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
pub(crate) struct DockStyle {
    pub alignment: u32,
    pub icon_dip: u32,
    pub spacing: u32,
    pub margin: u32,
    pub intensity: u32,
    pub visibility: u32,
    // The envelope check requires each field starting with its own version.
    #[serde(default)]
    pub theme: u32,
    #[serde(default)]
    pub edge: u32,
    #[serde(default)]
    pub window_behavior: u32,
}

impl Default for DockStyle {
    fn default() -> Self {
        Self {
            alignment: 0,
            icon_dip: 44,
            spacing: 18,
            margin: 12,
            intensity: 100,
            visibility: vitra_sys::DOCK_FLOAT,
            theme: 0,
            edge: 0,
            window_behavior: 0,
        }
    }
}

impl DockStyle {
    pub(crate) fn valid(&self) -> bool {
        self.alignment <= 2
            && (32..=64).contains(&self.icon_dip)
            && (8..=28).contains(&self.spacing)
            && (4..=48).contains(&self.margin)
            && self.intensity <= 100
            && self.theme <= 2
            && self.edge <= 3
            && self.window_behavior <= 2
            && matches!(self.visibility, vitra_sys::DOCK_FLOAT | vitra_sys::DOCK_AUTO | vitra_sys::DOCK_AVOID)
    }
}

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
    #[serde(skip_serializing_if = "Option::is_none")]
    pub dock: Option<DockStyle>,
}

impl Profiles {
    pub(crate) fn defaults(dock: bool) -> Self {
        let mut profiles = Self {
            clear: Preset::Clear.material(),
            frost: Preset::Frost.material(),
            selected: Preset::Clear,
            dock: dock.then(DockStyle::default),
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
            && self.dock.as_ref().is_none_or(DockStyle::valid)
    }
}

#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Config {
    version: u32,
    profiles: Profiles,
}

fn decode(text: &str, dock: bool) -> io::Result<Profiles> {
    let text = text.trim_start_matches('\u{feff}');
    let value: serde_json::Value = serde_json::from_str(text)
        .map_err(|error| Error::new(ErrorKind::InvalidData, error))?;
    // A newer format may have no recognizable profile fields. Check its
    // envelope first so that fallback never authorizes a downgrade on save.
    if let Some(version) = value.get("version") {
        let version = version.as_u64();
        let supported_layout = dock && version.is_some_and(|v| {
            (u64::from(LAYOUT_VERSION)..=u64::from(DOCK_VERSION)).contains(&v)
        });
        if version != Some(OPTICS_VERSION.into()) && !supported_layout {
            return Err(ErrorKind::Unsupported.into());
        }
    }
    // Deserialize from the original text so duplicate keys are rejected.
    let mut parser = serde_json::Deserializer::from_str(text);
    let config: Config = serde_path_to_error::deserialize(&mut parser)
        .map_err(|error| Error::new(ErrorKind::InvalidData, error))?;
    // Serde can also deserialize positional arrays into structs.
    let profiles = &value["profiles"];
    if !profiles["clear"].is_object() || !profiles["frost"].is_object()
        || !profiles["selected"].is_string() || !config.profiles.valid()
        || (config.version >= LAYOUT_VERSION && !profiles["dock"].is_object())
        || (config.version >= THEME_VERSION) != profiles["dock"].get("theme").is_some()
        || (config.version >= DOCK_VERSION) != profiles["dock"].get("edge").is_some()
        || (config.version >= DOCK_VERSION) != profiles["dock"].get("window_behavior").is_some()
        || (config.version == OPTICS_VERSION && profiles.get("dock").is_some())
    {
        return Err(ErrorKind::InvalidData.into());
    }
    Ok(config.profiles)
}

fn checked_read(path: &Path, dock: bool) -> io::Result<Option<Profiles>> {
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
    decode(&text, dock).map(Some)
}

fn encode_config(profiles: &Profiles) -> io::Result<Vec<u8>> {
    if !profiles.valid() {
        return Err(ErrorKind::InvalidData.into());
    }
    let version = if profiles.dock.is_some() { DOCK_VERSION } else { OPTICS_VERSION };
    let bytes = serde_json::to_vec_pretty(&Config { version, profiles: *profiles })?;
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

// The editor and both writer checks must see the same in-memory migration.
// As in MacDock's Config::from_value, reading old files never rewrites them.
fn snapshot(path: &Path, dock: bool, writing: bool) -> io::Result<(Profiles, bool)> {
    let directory = path.parent().ok_or(ErrorKind::InvalidInput)?;
    regular_path(directory, true)?;
    let read = |file: &Path| match checked_read(file, dock) {
        Ok(saved) => Ok((saved, false)),
        Err(e) if !writing || e.kind() == ErrorKind::InvalidData => Ok((None, true)),
        Err(e) => Err(e),
    };
    let (primary, bad_primary) = read(path)?;
    // On writes also check the backup when the primary is healthy. Unsupported
    // versions, oversized files and unsafe paths must survive untouched.
    let (backup, bad_backup) = if writing || primary.is_none() {
        read(&path.with_extension("json.bak"))?
    } else {
        (None, false)
    };
    let saved = primary.or(backup);
    let safe_start = saved.is_none() && (bad_primary || bad_backup);
    let mut profiles = saved.unwrap_or_else(|| Profiles::defaults(dock));
    if dock && !safe_start && saved.is_none_or(|p| p.dock.is_none()) {
        // Only v1 and first launch consult the old standalone visibility file.
        // A backup with layout settings takes precedence over any legacy file.
        profiles.dock = Some(DockStyle {
            visibility: read_mode(directory).unwrap_or(vitra_sys::DOCK_FLOAT),
            ..DockStyle::default()
        });
    }
    Ok((profiles, safe_start))
}

fn check_current(path: &Path, dock: bool, expected: &Profiles) -> io::Result<()> {
    if snapshot(path, dock, true)?.0 != *expected {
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
        let (saved, safe_start) = match path.as_deref() {
            Some(path) => snapshot(path, dock, false).unwrap_or_else(|e| {
                (Profiles::defaults(dock), e.kind() != ErrorKind::NotFound)
            }),
            None => (Profiles::defaults(dock), false),
        };
        (Self { path, dock, safe_start }, saved)
    }

    pub(crate) fn stage(&self, previous: &Profiles, next: &Profiles) -> io::Result<Draft> {
        if previous.dock.is_some() != self.dock || next.dock.is_some() != self.dock {
            return Err(ErrorKind::InvalidInput.into());
        }
        let path = self.path.as_ref().ok_or(ErrorKind::NotFound)?;
        let directory = path.parent().ok_or(ErrorKind::InvalidInput)?;
        crate::dock::create_settings_dir(directory)?;
        // One writer per profile, held across the asynchronous renderer reply.
        let writer = crate::dock::profile_writer(&path.with_extension("json.lock"))?;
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
    use std::fs;

    fn folder(case: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("vitra-materials-{case}-{}", std::process::id()));
        fs::create_dir(&dir).unwrap();
        dir
    }

    #[test]
    fn strict_schema_rejects_unknown_duplicate_and_out_of_range_values() {
        let profiles = Profiles::defaults(false);
        let text = String::from_utf8(encode_config(&profiles).unwrap()).unwrap();
        assert_eq!(decode(&format!("\u{feff}{text}"), false).unwrap(), profiles);
        assert!(decode(&format!("{text} null"), false).is_err());
        assert!(decode(&text.replacen('{', r#"{"version":1,"#, 1), false).is_err());
        let mut value: serde_json::Value = serde_json::from_str(&text).unwrap();
        value["profiles"]["frost"]["tint_rgb"] = "rgb".into();
        let error = decode(&value.to_string(), false).unwrap_err();
        assert!(error.to_string().contains("profiles.frost.tint_rgb"), "{error}");
        value["profiles"]["frost"]["tint_rgb"] = 0x100_0000.into();
        assert!(decode(&value.to_string(), false).is_err());
        value["profiles"]["frost"]["tint_rgb"] = 0.into();
        value["profiles"]["frost"]["refraction"] = 1.into();
        assert!(decode(&value.to_string(), false).is_err());
        value["profiles"]["frost"]["refraction"] = 0.into();
        value["profiles"]["clear"]["capture"] = true.into();
        assert!(decode(&value.to_string(), false).is_err());
        let mut invalid = profiles;
        invalid.clear.shadow = f32::NAN;
        assert!(encode_config(&invalid).is_err());
    }

    #[test]
    fn dock_schema_is_bounded_and_does_not_extend_glass_profiles() {
        let mut settings = Profiles::defaults(true);
        for style in [
            DockStyle { alignment: 1, icon_dip: 32, spacing: 8, margin: 4, intensity: 0, visibility: 0,
                        theme: 1, edge: 1, window_behavior: 1 },
            DockStyle { alignment: 2, icon_dip: 64, spacing: 28, margin: 48, intensity: 100, visibility: 2,
                        theme: 2, edge: 3, window_behavior: 2 },
        ] {
            settings.dock = Some(style);
            let text = String::from_utf8(encode_config(&settings).unwrap()).unwrap();
            assert_eq!(decode(&text, true).unwrap(), settings);
            assert_eq!(decode(&text, false).unwrap_err().kind(), ErrorKind::Unsupported);
        }
        let text = String::from_utf8(encode_config(&settings).unwrap()).unwrap();
        let source: serde_json::Value = serde_json::from_str(&text).unwrap();
        assert_eq!(source["version"], DOCK_VERSION);
        for (key, invalid) in [
            ("alignment", 3), ("icon_dip", 31), ("icon_dip", 65), ("spacing", 7),
            ("spacing", 29), ("margin", 3), ("margin", 49), ("intensity", 101),
            ("visibility", 3), ("theme", 3), ("edge", 4), ("window_behavior", 3), ("unknown", 1),
        ] {
            let mut value = source.clone();
            value["profiles"]["dock"][key] = invalid.into();
            assert!(decode(&value.to_string(), true).is_err(), "{key} accepted {invalid}");
        }
        for invalid in [serde_json::Value::Null, serde_json::json!({}), serde_json::json!([0,44,18,12,100,0])] {
            let mut value = source.clone();
            value["profiles"]["dock"] = invalid;
            assert!(decode(&value.to_string(), true).is_err());
        }
        assert!(decode(&text.replace("\"margin\":", "\"margin\":12,\"margin\":"), true).is_err());
        for old in 1..DOCK_VERSION {
            let mut value = source.clone();
            value["version"] = old.into();
            assert!(decode(&value.to_string(), true).is_err());
        }
        let glass = String::from_utf8(encode_config(&Profiles::defaults(false)).unwrap()).unwrap();
        assert!(glass.contains("\"version\": 1") && !glass.contains("\"dock\""));
        assert!(decode(&glass.replace("\"version\": 1", "\"version\": 2"), true).is_err());
    }

    #[test]
    fn v2_recovers_layout_from_backup_and_only_migrates_on_commit() {
        let dir = folder("v2");
        let path = dir.join("dock-materials.json");
        let backup = path.with_extension("json.bak");
        let mut expected = Profiles::defaults(true);
        let style = DockStyle { alignment: 1, icon_dip: 50, visibility: vitra_sys::DOCK_AUTO, ..DockStyle::default() };
        expected.dock = Some(style);
        let mut value: serde_json::Value = serde_json::from_slice(&encode_config(&expected).unwrap()).unwrap();
        value["profiles"]["dock"].as_object_mut().unwrap().remove("edge");
        assert!(decode(&value.to_string(), true).is_err()); // v4 requires an edge.
        value["profiles"]["dock"].as_object_mut().unwrap().remove("window_behavior");
        value["version"] = THEME_VERSION.into();
        assert_eq!(decode(&value.to_string(), true).unwrap(), expected); // Old docks were bottom-only.
        value["profiles"]["dock"].as_object_mut().unwrap().remove("theme");
        assert!(decode(&value.to_string(), true).is_err()); // v3 requires a theme.
        value["version"] = LAYOUT_VERSION.into();
        let bytes = value.to_string();
        fs::write(&path, "{").unwrap();
        fs::write(&backup, &bytes).unwrap();
        fs::write(dir.join("dock-visibility.txt"), "maximized\n").unwrap();
        let load = || Store::load(Some(dir.clone()), true);
        let (store, current) = load();
        assert!(!store.safe_start);
        assert_eq!(current, expected);
        let mut next = current;
        next.dock.as_mut().unwrap().theme = 2;
        drop(store.stage(&current, &next).unwrap());
        assert_eq!(fs::read_to_string(&path).unwrap(), "{");
        assert_eq!(fs::read_to_string(&backup).unwrap(), bytes);
        store.stage(&current, &next).unwrap().commit().unwrap();
        assert_eq!(load().1, next);
        assert_eq!(checked_read(&backup, true).unwrap(), Some(expected));
        assert_eq!(fs::read(&path).unwrap(), encode_config(&next).unwrap());
        fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn interrupted_temporary_files_are_never_promoted_or_overwritten_on_pid_reuse() {
        let dir = folder("abandoned");
        let (store, initial) = Store::load(Some(dir.clone()), true);
        let path = store.path.as_ref().unwrap();
        let pending = dir.join(format!("dock-materials.json.{}.tmp", std::process::id()));
        let abandoned = b"not committed";
        fs::write(&pending, abandoned).unwrap();
        let mut next = initial;
        next.dock.as_mut().unwrap().theme = 1;
        let draft = store.stage(&initial, &next).unwrap();
        assert_eq!(Store::load(Some(dir.clone()), true).1, initial);
        draft.commit().unwrap();
        assert_eq!(checked_read(path, true).unwrap(), Some(next));
        assert_eq!(fs::read(&pending).unwrap(), abandoned);
        fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn migration_preserves_optics_and_imports_legacy_visibility_only_until_first_save() {
        let dir = folder("migration");
        let load = || Store::load(Some(dir.clone()), true);
        let legacy = dir.join("dock-visibility.txt");
        let path = dir.join("dock-materials.json");
        fs::write(&legacy, "maximized\n").unwrap();
        assert_eq!(load().1.dock.unwrap().visibility, vitra_sys::DOCK_AVOID);
        assert!(!path.exists());
        let mut old = Profiles::defaults(true);
        old.dock = None;
        old.frost.radius = 15.0;
        old.clear.blur = 0.32;
        old.selected = Preset::Frost;
        let bytes = encode_config(&old).unwrap();
        fs::write(&path, &bytes).unwrap();
        let (store, previous) = load();
        assert!(!store.safe_start);
        assert_eq!(previous.dock.unwrap().visibility, vitra_sys::DOCK_AVOID);
        assert_eq!(Profiles { dock: None, ..previous }, old);
        assert!(store.stage(&previous, &old).is_err());
        let mut next = previous;
        next.dock = Some(DockStyle { icon_dip: 52, intensity: 70, ..DockStyle::default() });
        let draft = store.stage(&previous, &next).unwrap();
        assert_eq!(fs::read(&path).unwrap(), bytes);
        fs::write(&legacy, "auto\n").unwrap();
        assert_eq!(draft.commit().unwrap_err().kind(), ErrorKind::AlreadyExists);
        assert_eq!(fs::read(&path).unwrap(), bytes);
        let (store, current) = load();
        assert_eq!(current.dock.unwrap().visibility, vitra_sys::DOCK_AUTO);
        store.stage(&current, &next).unwrap().commit().unwrap();
        assert_eq!(fs::read_to_string(&legacy).unwrap(), "auto\n");
        assert_eq!(load().1, next);
        fs::write(&legacy, "maximized\n").unwrap();
        assert_eq!(load().1, next);
        assert!(store.stage(&current, &previous).is_err());
        fs::write(&path, "{").unwrap();
        let (recovered, restored) = load();
        assert!(!recovered.safe_start);
        assert_eq!(restored, current);
        fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn failed_primary_replace_keeps_the_last_complete_settings_even_after_backup_changes() {
        let dir = folder("replace");
        let load = || Store::load(Some(dir.clone()), true);
        let (store, first) = load();
        let mut saved = first;
        saved.clear.radius = 21.0;
        saved.dock.as_mut().unwrap().spacing = 25;
        store.stage(&first, &saved).unwrap().commit().unwrap();
        let path = store.path.as_ref().unwrap();
        let backup = path.with_extension("json.bak");
        assert_eq!(checked_read(&backup, true).unwrap(), Some(first));
        let draft = store.stage(&saved, &first).unwrap();
        // Inject failure after staging, without altering permissions or the saved file.
        let mut pending = path.as_os_str().to_owned();
        pending.push(format!(".{}.tmp", std::process::id()));
        fs::remove_file(pending).unwrap();
        assert!(draft.commit().is_err());
        assert_eq!(checked_read(&backup, true).unwrap(), Some(saved));
        assert_eq!(load().1, saved);
        fs::remove_dir_all(dir).unwrap();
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
        assert_eq!(checked_read(&backup, false).unwrap(), Some(first));
        fs::write(path, "{").unwrap();
        assert_eq!(load(false).1, first);
        store.stage(&first, &defaults).unwrap().commit().unwrap();
        assert_eq!(checked_read(&backup, false).unwrap(), Some(first));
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
        let future = r#"{"version":5,"new_profiles":[]}"#;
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
        assert_eq!(checked_read(path, true).unwrap_err().kind(), ErrorKind::FileTooLarge);
        assert!(store.stage(&initial, &next).is_err());
        assert_eq!(fs::metadata(path).unwrap().len(), MAX_CONFIG_BYTES + 1);
        fs::remove_dir_all(dir).unwrap();
    }
}
