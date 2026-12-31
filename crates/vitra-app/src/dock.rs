//! Translate native snapshots and atomically commit user-approved pin profiles.
pub(crate) mod autohide;
mod profile;
mod tray;

use std::collections::BTreeMap;
use std::fs::{self, File};
use std::io::{self, Read, Write};
use std::os::windows::fs::MetadataExt;
use std::path::{Component, Path, PathBuf, Prefix};
use vitra_core::dock::{window_cycle::WindowCycles, Edit, Pins, Window};
use vitra_sys as sys;

const ORDER: &str = "dock-v1.txt";
const BACKUP: &str = "dock-v1.bak";
const MAGIC: &[u8] = b"VITRA2\0";
// 40 records with at most 5,316 UTF-16 units each, plus framing and DPAPI.
const MAX_FILE: usize = 768 * 1024;

pub(crate) struct Dock {
    profile: Profile,
    // Only stable IDs and their exact order. The sole retired launch binding
    // stays in the host, separate from settings undo and never persisted here.
    undo: Option<Undo>,
    cycles: WindowCycles,
    directory: Option<PathBuf>,
    pub(crate) safe_start: bool,
}

enum Undo {
    Order(Vec<u64>),
    Binding(u64),
}

#[derive(Clone, Default, PartialEq, Eq)]
struct Profile {
    pins: Pins,
    launches: Vec<sys::VgDockPin>,
}

fn edit(reason: u32) -> Option<Edit> {
    match reason {
        0x101..=0x108 | 0x110..=0x137 => Some(Edit::Toggle((reason & 255).into())),
        0x10000..=0x1ffff => Some(Edit::Move {
            from: ((reason >> 8) & 255).into(),
            to: (reason & 255).into(),
        }),
        _ => None,
    }
}

fn label(text: &str) -> [u16; 64] {
    let mut result = [0; 64];
    let mut used = 0;
    for ch in text.chars() {
        if ch == '\0' || used + ch.len_utf16() >= result.len() {
            break;
        }
        used += ch.encode_utf16(&mut result[used..]).len();
    }
    result
}

fn items(pins: &Pins, cycles: &mut WindowCycles, windows: Vec<sys::VgDockWindow>) -> Vec<sys::VgDockItem> {
    let windows = windows.into_iter().map(|w| {
        let n = w.label.iter().position(|&unit| unit == 0).unwrap_or(w.label.len());
        Window {
            app: w.app,
            token: w.token,
            active: w.active != 0,
            label: if n == 0 { "应用".into() } else { String::from_utf16_lossy(&w.label[..n]) },
        }
    });
    cycles.groups(pins, windows, sys::VG_DOCK_ITEMS)
        .into_iter()
        .map(|g| sys::VgDockItem {
            app: g.app,
            flags: (u32::from(g.pinned) * sys::VG_DOCK_PINNED)
                | (u32::from(g.active) * sys::VG_DOCK_ACTIVE),
            count: g.count,
            label: label(&g.label),
            cycle_token: cycles.target(g.app).unwrap_or(0),
        })
        .collect()
}

fn local(base: &Path) -> bool {
    let mut parts = base.components();
    let Some(Component::Prefix(prefix)) = parts.next() else {
        return false;
    };
    matches!(prefix.kind(), Prefix::Disk(_) | Prefix::VerbatimDisk(_))
        && parts.next() == Some(Component::RootDir)
        && parts.all(|part| matches!(part, Component::Normal(_)))
}

fn settings_dir(base: &Path) -> Option<PathBuf> {
    local(base).then(|| base.join("Vitra"))
}

pub(crate) fn local_settings_dir() -> Option<PathBuf> {
    let base = std::env::var_os("LOCALAPPDATA")?;
    display_dir(Path::new(&base), sys::profile_scope()?.0)
}

fn display_root() -> Option<PathBuf> {
    settings_dir(Path::new(&std::env::var_os("LOCALAPPDATA")?))
}

// Recheck the original scope under the very same lock used for rebinding.
// A staged edit may have waited for the renderer or another panel for seconds.
pub(crate) fn scope_guard() -> io::Result<Option<File>> {
    let scope = sys::profile_scope().ok_or(io::ErrorKind::PermissionDenied)?;
    if !scope.1 { return Ok(None); }
    let root = display_root().ok_or(io::ErrorKind::InvalidInput)?;
    regular_path(&root, true)?;
    let writer = profile_writer(&root.join("display-links.v1.lock"))?;
    if sys::profile_scope() != Some(scope) { return Err(io::ErrorKind::WouldBlock.into()); }
    Ok(Some(writer))
}

fn display_dir(base: &Path, key: u64) -> Option<PathBuf> {
    let root = settings_dir(base)?;
    if key == 0 { return Some(root); }
    Some(root.join(format!("display-{key:016x}")))
}

fn display_parent(directory: &Path) -> Option<&Path> {
    let parent = directory.parent()?;
    (directory.file_name()?.to_str()?.starts_with("display-")
        && parent.file_name()? == "Vitra").then_some(parent)
}

pub(crate) fn create_settings_dir(directory: &Path) -> io::Result<()> {
    sys::profile_scope().ok_or(io::ErrorKind::PermissionDenied)?;
    create_directory(directory)
}

fn create_directory(directory: &Path) -> io::Result<()> {
    // Check the application root before creating even a single display folder.
    if let Some(root) = display_parent(directory) {
        fs::create_dir_all(root)?;
        regular_path(root, true)?;
        match fs::create_dir(directory) {
            Err(e) if e.kind() == io::ErrorKind::AlreadyExists => {}
            result => result?,
        }
    } else {
        fs::create_dir_all(directory)?;
    }
    regular_path(directory, true)
}

pub(crate) fn regular_path(path: &Path, directory: bool) -> io::Result<()> {
    // Decline junctions and other reparse points inside the app directory.
    const REPARSE: u32 = 0x400;
    if directory {
        if let Some(root) = display_parent(path) { regular_path(root, true)?; }
    }
    let metadata = fs::symlink_metadata(path)?;
    if metadata.file_attributes() & REPARSE != 0 || metadata.is_dir() != directory {
        return Err(io::ErrorKind::InvalidInput.into());
    }
    Ok(())
}

fn fields(pin: &sys::VgDockPin) -> [&[u16]; 6] {
    [&pin.label, &pin.source, &pin.target, &pin.args, &pin.workdir, &pin.model]
}

fn text(field: &[u16]) -> Option<String> {
    let end = field.iter().position(|&u| u == 0)?;
    String::from_utf16(&field[..end]).ok()
}

fn wide<const N: usize>(s: &str) -> Option<[u16; N]> {
    let mut out = [0; N];
    for (index, unit) in s.encode_utf16().enumerate() {
        *out.get_mut(index)? = unit;
    }
    (out[N - 1] == 0).then_some(out)
}

// Reject unknown or incomplete records before they can enter the initial
// scene. Only the native resolver can check the current on-disk target.
fn checked_name(pin: &sys::VgDockPin) -> Option<String> {
    let [label, source, target, args, workdir, model] = fields(pin).map(text);
    let (label, source, target, args, workdir, model) = (label?, source?, target?, args?, workdir?, model?);
    let valid = if target.is_empty() {
        model.contains('!') && source == format!(r"shell:AppsFolder\{model}")
            && args.is_empty() && workdir.is_empty()
    } else {
        let src = Path::new(&source);
        let dst = Path::new(&target);
        local(src) && local(dst) && (workdir.is_empty() || local(Path::new(&workdir)))
            && src.extension().and_then(|v| v.to_str())
                .is_some_and(|ext| ext.eq_ignore_ascii_case("exe") || ext.eq_ignore_ascii_case("lnk"))
            && dst.extension().and_then(|v| v.to_str()).is_some_and(|ext| ext.eq_ignore_ascii_case("exe"))
    };
    valid.then_some(label)
}

impl Profile {
    fn new(ids: Vec<u64>, mut launches: Vec<sys::VgDockPin>) -> Option<Self> {
        launches.sort_by_key(|pin| pin.app);
        let mut names = BTreeMap::new();
        for pin in &launches {
            if names.insert(pin.app, checked_name(pin)?).is_some() {
                return None;
            }
        }
        Some(Self { pins: Pins::from_catalog(ids, names)?, launches })
    }

    fn edited(&self, reason: u32, resolve: impl FnOnce(u64) -> Option<sys::VgDockPin>) -> Option<Self> {
        if (0x310..=0x337).contains(&reason) {
            let app = u64::from(reason - 0x300);
            let pin = resolve(app)?;
            if pin.app != app || self.pins.ids().contains(&app) {
                return None;
            }
            let mut ids = self.pins.ids().to_vec();
            let mut launches = self.launches.clone();
            ids.push(app);
            launches.push(pin);
            return Self::new(ids, launches);
        }
        let pins = self.pins.edited(edit(reason)?)?;
        let launches = self.launches.iter().filter(|p| pins.ids().contains(&p.app)).cloned().collect();
        Some(Self { pins, launches })
    }

    fn repaired(&self, slot: u64, pin: sys::VgDockPin) -> Option<Self> {
        if !(16..=55).contains(&slot) || pin.app != slot {
            return None;
        }
        let mut launches = self.launches.clone();
        let record = launches.iter_mut().find(|p| p.app == slot)?;
        if *record == pin { return None; }
        *record = pin;
        Self::new(self.pins.ids().to_vec(), launches)
    }

    fn restore_ids(&self, ids: &[u64], restored: Option<sys::VgDockPin>) -> Option<Self> {
        let mut launches: Vec<_> = self.launches.iter().filter(|p| ids.contains(&p.app)).cloned().collect();
        if let Some(pin) = restored { launches.push(pin); }
        Self::new(ids.to_vec(), launches)
    }

    fn removed_from(&self, ids: &[u64]) -> Option<u64> {
        ids.iter().copied().find(|app| (16..=55).contains(app) && !self.pins.ids().contains(app))
    }

    // Original built-in-only files remain plain decimal IDs. Mixed profiles
    // contain NUL-delimited UTF-8 records under user-scoped DPAPI. No escaping,
    // quoting or argument normalization is needed to preserve the exact strings.
    fn encode(&self) -> io::Result<Vec<u8>> {
        let mut body = String::new();
        for id in self.pins.ids() {
            body.push_str(&id.to_string());
            if self.launches.is_empty() {
                body.push('\n');
                continue;
            }
            body.push('\0');
            if let Some(pin) = self.launches.iter().find(|p| p.app == *id) {
                for field in fields(pin) {
                    body.push_str(&text(field).ok_or(io::ErrorKind::InvalidData)?);
                    body.push('\0');
                }
            }
        }
        if self.launches.is_empty() {
            return Ok(body.into_bytes());
        }
        let mut body = body.into_bytes();
        let result = sys::dock_storage::protect(&body);
        body.fill(0);
        let mut protected = MAGIC.to_vec();
        protected.extend(result?);
        Ok(protected)
    }

    fn decode(body: &[u8]) -> Option<Self> {
        let mut records = std::str::from_utf8(body).ok()?.strip_suffix('\0')?.split('\0');
        let mut ids = Vec::new();
        let mut launches = Vec::new();
        while let Some(record) = records.next() {
            if ids.len() >= sys::VG_DOCK_ITEMS {
                return None;
            }
            let app = record.parse().ok()?;
            ids.push(app);
            if (16..=55).contains(&app) {
                launches.push(sys::VgDockPin {
                    app, label: wide(records.next()?)?, source: wide(records.next()?)?,
                    target: wide(records.next()?)?, args: wide(records.next()?)?,
                    workdir: wide(records.next()?)?, model: wide(records.next()?)?,
                });
            }
        }
        Self::new(ids, launches)
    }
}

fn read(path: &Path) -> io::Result<Profile> {
    regular_path(path, false)?;
    let mut bytes = Vec::new();
    File::open(path)?.take(MAX_FILE as u64 + 1).read_to_end(&mut bytes)?;
    if bytes.len() > MAX_FILE {
        return Err(io::ErrorKind::InvalidData.into());
    }
    if let Some(encrypted) = bytes.strip_prefix(MAGIC) {
        let mut body = sys::dock_storage::unprotect(encrypted)?;
        let profile = Profile::decode(&body);
        body.fill(0);
        return profile.ok_or_else(|| io::ErrorKind::InvalidData.into());
    }
    if bytes.len() > 64 {
        return Err(io::ErrorKind::InvalidData.into());
    }
    let text = std::str::from_utf8(&bytes).map_err(|_| io::ErrorKind::InvalidData)?;
    let ids = text
        .split_ascii_whitespace()
        .map(str::parse::<u64>)
        .collect::<Result<Vec<_>, _>>()
        .map_err(|_| io::ErrorKind::InvalidData)?;
    Profile::new(ids, vec![]).ok_or_else(|| io::ErrorKind::InvalidData.into())
}

// A leftover temp file cannot tell us whether a transaction is still live.
// Both profile stores hold an OS lock until commit or rollback.
pub(crate) fn profile_writer(lock: &Path) -> io::Result<File> {
    if let Err(e) = regular_path(lock, false) {
        if e.kind() != io::ErrorKind::NotFound {
            return Err(e);
        }
    }
    let writer = fs::OpenOptions::new().create(true).truncate(false).read(true).write(true).open(lock)?;
    writer.try_lock().map_err(io::Error::from)?;
    Ok(writer)
}

// A temporary file belongs to this edit only. Never clean up a preexisting file.
pub(crate) struct Staged {
    temp: PathBuf,
    _writer: Option<File>,
}

impl Staged {
    fn write(path: &Path, profile: &Profile) -> io::Result<Self> {
        Self::write_bytes(path, &profile.encode()?)
    }

    pub(crate) fn write_bytes(path: &Path, bytes: &[u8]) -> io::Result<Self> {
        // MacDock e625164 src/config/storage.rs (MIT): a serial suffix prevents a
        // reused PID after a crash from blocking the next transaction. Never
        // read, truncate or remove the old file, even if it looks like ours.
        let pid = std::process::id();
        let mut suffix = 0;
        let (temp, mut file) = loop {
            let mut name = path.as_os_str().to_owned();
            name.push(if suffix == 0 { format!(".{pid}.tmp") } else { format!(".{pid}.{suffix}.tmp") });
            let temp = PathBuf::from(name);
            match File::create_new(&temp) {
                Ok(file) => break (temp, file),
                Err(e) if e.kind() == io::ErrorKind::AlreadyExists && suffix < 32 => suffix += 1,
                Err(e) => return Err(e),
            }
        };
        let staged = Self { temp, _writer: None };
        let result = (|| {
            file.write_all(bytes)?;
            file.sync_all()
        })();
        drop(file);
        result?;
        Ok(staged)
    }

    pub(crate) fn commit(self, destination: &Path) -> io::Result<()> {
        let _scope = scope_guard()?;
        self.publish(destination)
    }

    fn publish(mut self, destination: &Path) -> io::Result<()> {
        fs::rename(&self.temp, destination)?;
        self.temp.clear();
        Ok(())
    }
}

impl Drop for Staged {
    fn drop(&mut self) {
        if !self.temp.as_os_str().is_empty() {
            let _ = fs::remove_file(&self.temp);
        }
    }
}

impl Dock {
    pub(crate) fn load() -> Self {
        let directory = local_settings_dir();
        let (profile, safe_start) = directory.as_deref().map_or((Profile::default(), false), Self::restore);
        Self { profile, undo: None, cycles: WindowCycles::default(), directory, safe_start }
    }

    fn restore(directory: &Path) -> (Profile, bool) {
        match regular_path(directory, true) {
            Ok(()) => {}
            Err(e) => return (Profile::default(), e.kind() != io::ErrorKind::NotFound),
        }
        match read(&directory.join(ORDER)) {
            Ok(pins) => (pins, false),
            Err(first) => match read(&directory.join(BACKUP)) {
                Ok(pins) => (pins, false),
                Err(second) => (
                    Profile::default(),
                    first.kind() != io::ErrorKind::NotFound || second.kind() != io::ErrorKind::NotFound,
                ),
            },
        }
    }

    fn stage(&self, profile: &Profile) -> io::Result<(Staged, PathBuf)> {
        let directory = self.directory.as_deref().ok_or(io::ErrorKind::NotFound)?;
        create_settings_dir(directory)?;
        let path = directory.join(ORDER);
        let backup = directory.join(BACKUP);
        for target in [&path, &backup] {
            if let Err(e) = regular_path(target, false) {
                if e.kind() != io::ErrorKind::NotFound {
                    return Err(e);
                }
            }
        }
        let writer = profile_writer(&path.with_extension("txt.lock"))?;
        if Self::restore(directory).0 != self.profile {
            return Err(io::ErrorKind::WouldBlock.into());
        }
        let mut draft = Staged::write(&path, profile)?;
        draft._writer = Some(writer);
        Staged::write(&backup, &self.profile)?.commit(&backup)?;
        Ok((draft, path))
    }

    pub(crate) fn start(&self) -> Result<sys::Host, i32> {
        sys::install_preferences(profile::replace);
        sys::install_tray_preferences(tray::preferences);
        let initial = items(&self.profile.pins, &mut WindowCycles::default(), Vec::new());
        sys::Host::create_dock_with_pins(&initial, &self.profile.launches)
    }

    fn publish(host: &mut sys::Host, pins: &Pins, cycles: &mut WindowCycles, rollback: bool) -> Result<(), i32> {
        let (revision, windows) = host.dock_read()?;
        host.dock_set(revision, &items(pins, cycles, windows), rollback)
    }

    fn replace_binding(&mut self, host: &mut sys::Host, slot: u64, undo: bool) -> Result<(), i32> {
        let Ok(pin) = host.read_repair(slot, undo) else {
            return Self::publish(host, &self.profile.pins, &mut self.cycles, true);
        };
        // The old launch record remains active throughout staging. Unlike an
        // order-only edit there is no safe optimistic publication of a path.
        let next = self.profile.repaired(slot, pin);
        let saved = next.as_ref().is_some_and(|draft| {
            self.stage(draft).and_then(|(file, path)| file.commit(&path)).is_ok()
        });
        host.finish_repair(slot, saved)?;
        if let Some(next) = next.filter(|_| saved) {
            self.profile = next;
            self.undo = (!undo).then_some(Undo::Binding(slot));
            self.cycles = WindowCycles::default();
        }
        Self::publish(host, &self.profile.pins, &mut self.cycles, !saved)
    }

    pub(crate) fn update(&mut self, host: &mut sys::Host, reason: Option<u32>) -> Result<(), i32> {
        let Some(reason) = reason else {
            return Self::publish(host, &self.profile.pins, &mut self.cycles, false);
        };
        let undoing = reason == sys::VG_DOCK_UNDO;
        if let Some(slot @ 16..=55) = reason.checked_sub(sys::VG_DOCK_REPAIR) {
            return self.replace_binding(host, u64::from(slot), false);
        }
        let mut proposed = None;
        let next = if undoing {
            let ids = match &self.undo {
                None => return Ok(()),
                Some(Undo::Order(ids)) => ids,
                Some(Undo::Binding(slot)) => return self.replace_binding(host, *slot, true),
            };
            let restored = if let Some(slot) = self.profile.removed_from(ids) {
                // The host refuses a collision with a newer, pending proposal.
                // Never forget a slot we did not successfully recover ourselves.
                let Ok(pin) = host.restore_pin(slot) else {
                    return Self::publish(host, &self.profile.pins, &mut self.cycles, true);
                };
                proposed = Some(slot);
                Some(pin)
            } else { None };
            self.profile.restore_ids(ids, restored)
        } else {
            self.profile.edited(reason, |app| {
                if !self.profile.pins.ids().contains(&app) { proposed = Some(app); }
                host.dock_pin(app).ok()
            })
        };
        let Some(next) = next else {
            if let Some(slot) = proposed { host.forget_pin(slot)?; }
            return Self::publish(host, &self.profile.pins, &mut self.cycles, true);
        };
        if next == self.profile {
            return Self::publish(host, &self.profile.pins, &mut self.cycles, false);
        }
        if let Ok((draft, path)) = self.stage(&next) {
            // A foreground change can invalidate the inventory between read and set.
            let mut result = Self::publish(host, &next.pins, &mut self.cycles, false);
            if result == Err(sys::VG_EXPIRED) {
                result = Self::publish(host, &next.pins, &mut self.cycles, false);
            }
            if result.is_ok() && draft.commit(&path).is_ok() {
                let removed = next.removed_from(self.profile.pins.ids());
                // Mutation of history is fenced by publication AND replacement.
                // Failed writes keep both the last undo and its archived binding.
                self.committed(next, undoing);
                if undoing {
                    if let Some(slot) = removed { host.forget_pin(slot)?; }
                    host.archive_pin(None)?;
                } else {
                    host.archive_pin(removed)?;
                }
                return Ok(());
            }
        }
        if let Some(slot) = proposed { host.forget_pin(slot)?; }
        Self::publish(host, &self.profile.pins, &mut self.cycles, true)
    }

    fn committed(&mut self, next: Profile, undoing: bool) {
        self.undo = (!undoing).then(|| Undo::Order(self.profile.pins.ids().to_vec()));
        self.profile = next;
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::{SystemTime, UNIX_EPOCH};

    fn cycle_target(cycles: &mut WindowCycles, windows: &[(u64, bool)]) -> u64 {
        let windows = windows.iter().map(|&(token, active)| sys::VgDockWindow {
            app: 1,
            token,
            active: u32::from(active),
            reserved: 0,
            label: [0; 64],
        }).collect();
        items(&Pins::default(), cycles, windows)[0].cycle_token
    }

    #[test]
    fn scene_cycles_by_observed_focus_despite_z_order_changes() {
        let mut cycles = WindowCycles::default();
        let first = [(11, true), (22, false), (33, false)];
        assert_eq!(cycle_target(&mut cycles, &first), 22);
        // A refused activation leaves the same foreground window.
        assert_eq!(cycle_target(&mut cycles, &first), 22);
        assert_eq!(cycle_target(&mut cycles, &[(22, true), (11, false), (33, false)]), 33);
        assert_eq!(cycle_target(&mut cycles, &[(33, true), (22, false), (11, false)]), 11);
        // Returning from another app should first raise this group's top window.
        assert_eq!(cycle_target(&mut cycles, &[(22, false), (33, false), (11, false)]), 22);
    }

    #[test]
    fn scene_drops_closed_windows_and_declines_ambiguous_targets() {
        let mut cycles = WindowCycles::default();
        assert_eq!(cycle_target(&mut cycles, &[(1, true), (2, false), (3, false)]), 2);
        assert_eq!(cycle_target(&mut cycles, &[(1, true), (4, false), (3, false)]), 3);
        assert_eq!(cycle_target(&mut cycles, &[(1, true), (4, true)]), 0);
        assert_eq!(cycle_target(&mut cycles, &[(1, true), (0, false), (1, false)]), 0);
        assert_eq!(cycle_target(&mut cycles, &[(1, false)]), 0);
        assert_eq!(cycle_target(&mut cycles, &[]), 0);
    }

    #[test]
    fn dock_updates_respect_ids_and_utf16_boundaries() {
        assert!(edit(0x109).is_none());
        assert!(edit(0x213).is_none());
        let moved = Pins::default().edited(edit(0x10103).unwrap()).unwrap();
        assert_eq!(moved.ids(), &[2, 3, 1, 4, 5, 6]);
        assert!(moved.edited(edit(0x10f01).unwrap()).is_none());
        let text = "界".repeat(62);
        let data = label(&format!("{text}🚀"));
        assert_eq!(data[62], 0);
        assert_eq!(String::from_utf16(&data[..62]).unwrap(), text);
        assert_eq!(label("a\0b"), label("a"));
    }

    fn shortcut(app: u64, args: &str) -> sys::VgDockPin {
        sys::VgDockPin {
            app,
            label: wide("编辑器 🚀").unwrap(),
            source: wide(r"C:\Start Menu\编辑器.lnk").unwrap(),
            target: wide(r"C:\Tools\editor.exe").unwrap(),
            args: wide(args).unwrap(),
            workdir: wide(r"C:\Tools").unwrap(),
            model: wide("Vitra.Editor").unwrap(),
        }
    }

    #[test]
    fn pin_undo_restores_order_and_exact_removed_binding_once() {
        let mut dock = Dock {
            profile: Profile::default(), undo: None, cycles: WindowCycles::default(),
            directory: None, safe_start: false,
        };
        assert!(dock.undo.is_none());
        let pin = shortcut(16, "--old-profile");
        let added = dock.profile.edited(0x310, |_| Some(pin.clone())).unwrap();
        let moved = added.edited(0x11001, |_| None).unwrap();
        let removed = moved.edited(0x110, |_| None).unwrap();
        for (previous, next, restore) in [
            (Profile::default(), added.clone(), false),
            (added, moved.clone(), false),
            (moved, removed, true),
        ] {
            dock.profile = previous.clone();
            dock.committed(next, false);
            let Some(Undo::Order(ids)) = &dock.undo else { panic!("missing pin undo"); };
            assert_eq!(dock.profile.removed_from(ids), restore.then_some(16));
            if restore {
                assert!(dock.profile.restore_ids(ids, None).is_none());
                assert!(dock.profile.restore_ids(ids, Some(shortcut(17, ""))).is_none());
            }
            let recovered = dock.profile.restore_ids(ids, restore.then(|| pin.clone())).unwrap();
            assert!(recovered == previous);
            dock.committed(recovered, true);
            assert!(dock.undo.is_none());
        }
        assert!(dock.profile.restore_ids(&[], None).is_none());
    }

    #[test]
    fn display_stores_keep_the_primary_and_other_screens_separate() {
        let base = std::env::temp_dir().join(format!("vitra-display-{}", std::process::id()));
        let root = display_dir(&base, 0).unwrap();
        let a = display_dir(&base, 42).unwrap();
        let b = display_dir(&base, 43).unwrap();
        assert_eq!(a, root.join("display-000000000000002a"));
        create_settings_dir(&a).unwrap();
        create_settings_dir(&b).unwrap();
        fs::write(root.join(ORDER), "3\n").unwrap();
        fs::write(a.join(ORDER), "2\n1\n").unwrap();
        assert_eq!(Dock::restore(&root).0.pins.ids(), &[3]);
        assert_eq!(Dock::restore(&a).0.pins.ids(), &[2, 1]);
        assert!(Dock::restore(&b).0 == Profile::default());
        fs::remove_dir_all(base).unwrap();
    }

    #[test]
    fn custom_edits_require_a_matching_verified_record() {
        let profile = Profile::default();
        assert!(profile.edited(0x110, |_| None).is_none());
        assert!(profile.edited(0x310, |_| None).is_none());
        assert!(profile.edited(0x310, |_| Some(shortcut(17, ""))).is_none());
        assert!(profile.edited(0x338, |_| Some(shortcut(56, ""))).is_none());
        let mut invalid = shortcut(16, "");
        invalid.target = wide(r"\\share\dir\tool.exe").unwrap();
        assert!(profile.edited(0x310, |_| Some(invalid)).is_none());
        let profile = profile.edited(0x310, |app| Some(shortcut(app, "-a"))).unwrap();
        assert!(profile.edited(0x310, |app| Some(shortcut(app, "-a"))).is_none());
        let store = sys::VgDockPin {
            app: 55,
            label: wide("Store").unwrap(),
            source: wide(r"shell:AppsFolder\Vendor_123!App").unwrap(),
            model: wide("Vendor_123!App").unwrap(),
            ..sys::VgDockPin::default()
        };
        let profile = profile.edited(0x337, |_| Some(store)).unwrap();
        let moved = profile.edited(0x13710, |_| None).unwrap();
        assert_eq!(moved.pins.ids(), &[1, 2, 3, 4, 5, 6, 55, 16]);
        let bytes = moved.encode().unwrap();
        let body = sys::dock_storage::unprotect(bytes.strip_prefix(MAGIC).unwrap()).unwrap();
        assert!(Profile::decode(&body) == Some(moved));
        assert!(Profile::decode(&body[..body.len() - 1]).is_none());
        assert!(Profile::decode(b"16\0").is_none());
    }

    #[test]
    fn repair_reuses_the_slot_and_conflicts_leave_the_last_good_binding() {
        let dir = std::env::temp_dir().join(format!("vitra-repair-{}", std::process::id()));
        let mut model = Dock {
            profile: Profile::default(), undo: None, cycles: WindowCycles::default(),
            directory: Some(dir.clone()), safe_start: false,
        };
        let old = shortcut(16, "--Profile=Work");
        let first = model.profile.edited(0x310, |_| Some(old.clone())).unwrap()
            .edited(0x11001, |_| None).unwrap();
        let (draft, path) = model.stage(&first).unwrap();
        draft.commit(&path).unwrap();
        model.profile = first.clone();
        assert!(first.repaired(16, old.clone()).is_none());
        assert!(first.repaired(17, old.clone()).is_none());
        assert!(first.repaired(17, shortcut(17, "unknown")).is_none());
        let mut candidate = shortcut(16, "--Profile=work");
        candidate.target = wide(r"C:\Tools\2\editor.exe").unwrap();
        let repaired = first.repaired(16, candidate.clone()).unwrap();
        assert_eq!(first.pins.ids(), repaired.pins.ids());
        let busy = profile_writer(&dir.join("dock-v1.txt.lock")).unwrap();
        assert!(model.stage(&repaired).is_err());
        drop(busy);
        assert!(Dock::restore(&dir) == (first.clone(), false));
        let (draft, path) = model.stage(&repaired).unwrap();
        draft.commit(&path).unwrap();
        assert!(model.stage(&first).is_err(), "stale instance rewrote a repaired record");
        model.profile = Dock::restore(&dir).0;
        assert!(model.profile == repaired && model.profile.launches[0] == candidate);
        let undo = model.profile.repaired(16, old).unwrap();
        let (draft, path) = model.stage(&undo).unwrap();
        draft.commit(&path).unwrap();
        assert!(Dock::restore(&dir) == (first, false));
        fs::remove_dir_all(dir).unwrap();
    }

    #[test]
    fn custom_profiles_are_protected_recoverable_and_revert_to_plain_ids_on_removal() {
        let nonce = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_nanos();
        let dir = std::env::temp_dir().join(format!("vitra-custom-{}-{nonce}", std::process::id()));
        let mut model = Dock {
            profile: Profile::default(),
            undo: None,
            cycles: WindowCycles::default(),
            directory: Some(dir.clone()),
            safe_start: false,
        };
        let args = r#"--profile "Private value" --Case=AbC"#;
        let first = model.profile.edited(0x310, |id| Some(shortcut(id, args))).unwrap();
        let (draft, path) = model.stage(&first).unwrap();
        draft.commit(&path).unwrap();
        model.profile = first.clone();
        assert!(Dock::restore(&dir) == (first.clone(), false));
        let data = fs::read(&path).unwrap();
        assert!(data.starts_with(MAGIC));
        assert!(!data.windows(args.len()).any(|s| s == args.as_bytes()));
        let reordered = model.profile.edited(0x11001, |_| None).unwrap();
        let (draft, _) = model.stage(&reordered).unwrap();
        draft.commit(&path).unwrap();
        assert!(Dock::restore(&dir) == (reordered, false));
        let mut corrupt = fs::read(&path).unwrap();
        let middle = corrupt.len() / 2;
        corrupt[middle] ^= 1;
        fs::write(&path, corrupt).unwrap();
        assert!(read(&path).is_err());
        assert!(Dock::restore(&dir) == (first, false));
        let removed = model.profile.edited(0x110, |_| None).unwrap();
        assert!(removed.launches.is_empty());
        let (draft, _) = model.stage(&removed).unwrap();
        draft.commit(&path).unwrap();
        assert_eq!(fs::read_to_string(&path).unwrap(), "1\n2\n3\n4\n5\n6\n");
        assert!(Dock::restore(&dir) == (Profile::default(), false));
        fs::remove_file(&path).unwrap();
        fs::remove_file(dir.join(BACKUP)).unwrap();
        fs::remove_file(dir.join("dock-v1.txt.lock")).unwrap();
        fs::remove_dir(&dir).unwrap();
    }

    #[test]
    fn config_targets_local_absolute_paths_only() {
        for base in [r"Vitra", r"C:Vitra", r"C:\user\..\other", r"\\server\share\app"] {
            assert!(settings_dir(Path::new(base)).is_none());
        }
        assert_eq!(settings_dir(Path::new(r"D:\User")), Some(PathBuf::from(r"D:\User\Vitra")));
    }

    #[test]
    fn only_committed_ids_are_restored_and_corruption_falls_back() {
        let nonce = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_nanos();
        let root = std::env::temp_dir().join(format!("vitra-pins-{}-{nonce}", std::process::id()));
        fs::create_dir(&root).unwrap();
        let dir = root.join("Vitra");
        assert!(Dock::restore(&dir) == (Profile::default(), false));
        assert!(!dir.exists());
        let model = Dock {
            profile: Profile::default(),
            undo: None,
            cycles: WindowCycles::default(),
            directory: Some(dir.clone()),
            safe_start: false,
        };
        let next = model.profile.edited(0x108, |_| None).unwrap();
        fs::create_dir(&dir).unwrap();
        let orphan = dir.join(format!("{ORDER}.{}.tmp", std::process::id()));
        fs::write(&orphan, b"uncommitted").unwrap();
        let (draft, path) = model.stage(&next).unwrap();
        assert!(!path.exists());
        assert!(model.stage(&next).is_err());
        draft.commit(&path).unwrap();
        assert!(model.stage(&next).is_err(), "stale model overwrote another commit");
        assert_eq!(fs::read(&orphan).unwrap(), b"uncommitted");
        fs::remove_file(orphan).unwrap();
        assert_eq!(fs::read_to_string(&path).unwrap(), "1\n2\n3\n4\n5\n6\n8\n");
        assert!(Dock::restore(&dir) == (next.clone(), false));
        fs::write(&path, r"C:\invalid.exe").unwrap();
        assert!(Dock::restore(&dir) == (Profile::default(), false));
        let backup = dir.join(BACKUP);
        fs::write(&backup, "1 1").unwrap();
        assert!(Dock::restore(&dir) == (Profile::default(), true));
        fs::remove_file(&path).unwrap();
        fs::create_dir(&path).unwrap();
        assert!(model.stage(&next).is_err());
        fs::remove_dir(&path).unwrap();
        fs::remove_file(&backup).unwrap();
        fs::remove_file(dir.join("dock-v1.txt.lock")).unwrap();
        fs::remove_dir(&dir).unwrap();
        fs::remove_dir(&root).unwrap();
    }
}
