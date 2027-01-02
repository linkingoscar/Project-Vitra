//! One desktop revision spans all monitors. A display-specific process still
//! needs a valid scope, and must leave the session-wide Shell choice alone.
use crate::dock::{create_settings_dir, local_settings_dir, profile_writer, regular_path, Staged};
use serde::{Deserialize, Serialize};
use std::fs::{self, File};
use std::io::{self, ErrorKind, Read};
use std::path::{Path, PathBuf};
use std::sync::{Mutex, OnceLock};
use vitra_core::taskbar::{preference, Mode};
use vitra_sys::{self as sys, dock_storage, VgDesktopStore, VgPlacement};

const FILE: &str = "desktop.v1";
const BACKUP: &str = "desktop.v1.bak";
const LIMIT: usize = 96 * 1024;
const COEXIST: u32 = 1;
const TOP_BAR: u32 = 1;
static DESKTOP: OnceLock<Mutex<Store>> = OnceLock::new();

// Restrict the disk representation to the approved fields. In particular
// fresh, safe, session identifiers and capture grants never survive a restart.
#[derive(Serialize, Deserialize)]
#[serde(deny_unknown_fields)]
struct Layout {
    version: u32,
    revision: u64,
    mode: u32,
    items: Vec<Item>,
}

#[derive(Serialize, Deserialize)]
struct Item(#[serde(with = "Placement")] VgPlacement);

#[derive(Serialize, Deserialize)]
#[serde(remote = "VgPlacement", deny_unknown_fields)]
struct Placement {
    id: u64,
    screen: u64,
    x: f32,
    y: f32,
    width: f32,
    height: f32,
    kind: u32,
    style: u32,
    locked: u32,
    visible: u32,
}

fn validate(snapshot: &VgDesktopStore) -> io::Result<()> {
    if !(1..=3).contains(&snapshot.mode) || snapshot.count as usize > snapshot.items.len() {
        return Err(ErrorKind::InvalidData.into());
    }
    let fits = |offset: f32, size: f32| {
        offset >= 0.0 && size > 0.0 && f64::from(offset) + f64::from(size) <= f64::from(i32::MAX)
    };
    for (i, p) in snapshot.items[..snapshot.count as usize].iter().enumerate() {
        if p.id == 0 || p.screen == 0 || !(1..=3).contains(&p.kind) || p.style > 2
            || p.visible > 1 || p.locked > 1 || !fits(p.x, p.width) || !fits(p.y, p.height)
            || snapshot.items[..i].iter().any(|other| {
                other.id == p.id || (p.kind == TOP_BAR && other.kind == TOP_BAR && other.screen == p.screen)
            })
        {
            return Err(ErrorKind::InvalidData.into());
        }
    }
    Ok(())
}

fn encode(snapshot: &VgDesktopStore) -> io::Result<Vec<u8>> {
    validate(snapshot)?;
    let layout = Layout {
        version: 1,
        revision: snapshot.revision,
        mode: snapshot.mode,
        items: snapshot.items[..snapshot.count as usize].iter().copied().map(Item).collect(),
    };
    let sealed = dock_storage::protect(&serde_json::to_vec(&layout)?)?;
    if sealed.len() > LIMIT { return Err(ErrorKind::FileTooLarge.into()); }
    Ok(sealed)
}

fn decode(bytes: &[u8]) -> io::Result<VgDesktopStore> {
    let data = dock_storage::unprotect(bytes)?;
    if data.len() > LIMIT { return Err(ErrorKind::FileTooLarge.into()); }
    let layout: Layout = serde_json::from_slice(&data)?;
    let mut snapshot = VgDesktopStore {
        revision: layout.revision, mode: layout.mode, ..VgDesktopStore::default()
    };
    if layout.version != 1 || layout.revision == 0 || layout.items.len() > snapshot.items.len() {
        return Err(ErrorKind::InvalidData.into());
    }
    snapshot.count = layout.items.len() as u32;
    for (slot, item) in snapshot.items.iter_mut().zip(layout.items) { *slot = item.0; }
    validate(&snapshot)?;
    Ok(snapshot)
}

fn read(path: &Path) -> io::Result<Option<Vec<u8>>> {
    match regular_path(path, false) {
        Err(e) if e.kind() == ErrorKind::NotFound => return Ok(None),
        result => result?,
    }
    let mut bytes = Vec::new();
    File::open(path)?.take((LIMIT + 1) as u64).read_to_end(&mut bytes)?;
    if bytes.len() > LIMIT { return Err(ErrorKind::FileTooLarge.into()); }
    Ok(Some(bytes))
}

// Cache the exact sealed bytes as the compare-and-swap baseline. An unrelated
// directory notification need not incur another DPAPI decryption.
struct Seen {
    bytes: Option<Vec<u8>>,
    snapshot: VgDesktopStore,
}

pub(crate) struct Store {
    root: PathBuf,
    fresh: bool,
    safe: bool,
    satellite: bool,
    seen: Option<Seen>,
}

pub(crate) fn discover() -> Option<Store> {
    let (key, _) = sys::profile_scope()?;
    let mut root = local_settings_dir()?;
    if key != 0 {
        if root.file_name()?.to_str()? != format!("display-{key:016x}") { return None; }
        root.pop();
    }
    Store::open(root, sys::display_key() != 0).ok()
}

impl Store {
    fn open(root: PathBuf, satellite: bool) -> io::Result<Self> {
        let empty = match regular_path(&root, true) {
            Ok(()) => fs::read_dir(&root)?.next().is_none(),
            Err(e) if e.kind() == ErrorKind::NotFound => true,
            Err(e) => return Err(e),
        };
        Ok(Self { root, fresh: !satellite && empty, safe: false, satellite, seen: None })
    }

    pub(crate) fn install(mut self, recovery: bool) {
        // The UI can appear before the editor is initialized. Fail closed
        // even if only the appearance profile requires a recovery start.
        self.safe = recovery || (!self.fresh && crate::materials::Store::open(true).0.safe_start);
        if DESKTOP.set(Mutex::new(self)).is_ok() {
            sys::install_desktop_store(transact);
        }
    }

    fn load(&mut self) -> io::Result<VgDesktopStore> {
        regular_path(&self.root, true)?;
        let bytes = read(&self.root.join(FILE))?;
        if let Some(old) = &self.seen {
            if old.bytes == bytes { return Ok(old.snapshot); }
        }
        let mut snapshot = match bytes.as_deref() {
            Some(data) => decode(data)?,
            None => {
                if self.seen.is_some() || read(&self.root.join(BACKUP))?.is_some() {
                    return Err(ErrorKind::InvalidData.into());
                }
                let fresh = self.fresh && !self.safe;
                let mode = match preference(fresh, None) {
                    Mode::Coexist => COEXIST, Mode::Fusion => 2, Mode::Immersive => 3,
                };
                VgDesktopStore { mode, fresh: fresh.into(), ..VgDesktopStore::default() }
            }
        };
        // A different payload with a reused revision cannot satisfy an
        // outstanding request, even after a refresh.
        if self.seen.as_ref().is_some_and(|old| snapshot.revision <= old.snapshot.revision) {
            return Err(ErrorKind::InvalidData.into());
        }
        snapshot.safe = self.safe.into();
        if self.safe { snapshot.mode = COEXIST; }
        self.seen = Some(Seen { bytes, snapshot });
        Ok(snapshot)
    }

    fn recover(&self) -> io::Result<VgDesktopStore> {
        regular_path(&self.root, true)?;
        let bytes = read(&self.root.join(BACKUP))?.ok_or(ErrorKind::NotFound)?;
        let mut snapshot = decode(&bytes)?;
        // Never use a backup to re-enable takeover or write over a damaged file.
        snapshot.safe = 1;
        snapshot.mode = COEXIST;
        Ok(snapshot)
    }

    fn commit(&mut self, draft: &mut VgDesktopStore) -> io::Result<i32> {
        let old = self.seen.as_ref().ok_or(ErrorKind::InvalidInput)?;
        if self.safe || (self.satellite && (old.bytes.is_none() || old.snapshot.mode != draft.mode)) {
            return Err(ErrorKind::PermissionDenied.into());
        }
        if old.snapshot.revision != draft.revision { return Ok(-1); }
        validate(draft)?;
        let mut next = *draft;
        next.fresh = 0;
        next.safe = 0;
        next.revision = next.revision.checked_add(1).ok_or(ErrorKind::InvalidData)?;
        next.items[next.count as usize..].fill(VgPlacement::default());
        create_settings_dir(&self.root)?;
        let _writer = profile_writer(&self.root.join("desktop.v1.lock"))?;
        let path = self.root.join(FILE);
        let backup = self.root.join(BACKUP);
        if read(&path)? != old.bytes { return Ok(-1); }
        if let Some(bytes) = read(&backup)? {
            if old.bytes.is_none() { return Ok(-1); }
            decode(&bytes)?;
        }
        let bytes = encode(&next)?;
        let staged = Staged::write_bytes(&path, &bytes)?;
        if let Some(previous) = &old.bytes {
            Staged::write_bytes(&backup, previous)?.commit(&backup)?;
        }
        staged.commit(&path)?;
        self.seen = Some(Seen { bytes: Some(bytes), snapshot: next });
        *draft = next;
        Ok(1)
    }
}

fn transact(write: bool, value: &mut VgDesktopStore) -> i32 {
    let Some(store) = DESKTOP.get() else { return 0 };
    let Ok(mut store) = store.try_lock() else { return 0 };
    let Some(scope) = sys::profile_scope() else { return 0 };
    if write { return store.commit(value).unwrap_or(0); }
    let Ok(snapshot) = store.load().or_else(|_| store.recover()) else { return 0 };
    if sys::profile_scope() != Some(scope) { return 0; }
    *value = snapshot;
    1
}

#[cfg(test)]
mod tests {
    use super::*;

    struct Scratch(PathBuf);

    impl Scratch {
        fn new(tag: &str) -> Self {
            let root = std::env::temp_dir().join(format!("vitra-desktop-{tag}-{}", std::process::id()));
            fs::create_dir(&root).unwrap();
            Self(root)
        }

        fn store(&self, satellite: bool) -> Store {
            Store::open(self.0.clone(), satellite).unwrap()
        }
    }

    impl Drop for Scratch {
        fn drop(&mut self) { let _ = fs::remove_dir_all(&self.0); }
    }

    fn item(id: u64, screen: u64, kind: u32) -> VgPlacement {
        VgPlacement {
            id, screen, kind, width: 230.25, height: 81.75, visible: 1,
            ..VgPlacement::default()
        }
    }

    #[test]
    fn fresh_is_decided_before_startup_and_lost_after_commit() {
        let root = Scratch::new("start");
        let mut first = root.store(false);
        fs::write(root.0.join("dock-startup.pending"), b"1").unwrap();
        let mut value = first.load().unwrap();
        assert_eq!((value.fresh, value.mode, value.revision), (1, 3, 0));
        let legacy = root.store(false).load().unwrap();
        assert_eq!((legacy.fresh, legacy.mode), (0, COEXIST));
        value.count = 2;
        value.items[0] = item(1, 10, TOP_BAR);
        value.items[1] = item(2, 20, TOP_BAR);
        assert_eq!(first.commit(&mut value).unwrap(), 1);
        assert_eq!((value.fresh, value.revision), (0, 1));
        assert_eq!(root.store(false).load().unwrap(), value);
        let mut protected = root.store(false);
        protected.safe = true;
        let mut read_only = protected.load().unwrap();
        assert_eq!((read_only.safe, read_only.mode), (1, COEXIST));
        assert!(protected.commit(&mut read_only).is_err());
        assert_eq!(root.store(false).load().unwrap(), value);
    }

    #[test]
    fn moving_between_monitors_is_a_single_conflict_checked_write() {
        let root = Scratch::new("screens");
        let mut owner = root.store(false);
        let mut current = owner.load().unwrap();
        current.count = 1;
        current.items[0] = item(21, 10, 2);
        current.mode = 2;
        assert_eq!(owner.commit(&mut current).unwrap(), 1);
        let mut secondary = root.store(true);
        let mut other = secondary.load().unwrap();
        other.mode = 3;
        assert!(secondary.commit(&mut other).is_err());
        other.mode = 2;
        other.items[0].screen = 20;
        assert_eq!(secondary.commit(&mut other).unwrap(), 1);
        assert_eq!(owner.commit(&mut current).unwrap(), -1);
        assert_eq!(current.revision, 1);
        assert_eq!(owner.load().unwrap(), other);
        // Same revision with changed content must also fail compare-and-swap.
        let mut foreign = other;
        foreign.items[0].locked = 1;
        let bytes = encode(&foreign).unwrap();
        fs::write(root.0.join(FILE), &bytes).unwrap();
        assert_eq!(owner.commit(&mut other).unwrap(), -1);
        assert!(owner.load().is_err());
        assert_eq!(fs::read(root.0.join(FILE)).unwrap(), bytes);
    }

    #[test]
    fn desktop_corruption_preserves_both_files_and_never_rearms_a_backup() {
        let root = Scratch::new("damaged");
        let mut owner = root.store(false);
        let mut value = owner.load().unwrap();
        value.count = 1;
        value.items[0] = item(1, 4, 3);
        assert_eq!(owner.commit(&mut value).unwrap(), 1);
        let lock = profile_writer(&root.0.join("desktop.v1.lock")).unwrap();
        assert!(owner.commit(&mut value).is_err());
        assert_eq!(value.revision, 1);
        drop(lock);
        value.mode = COEXIST;
        assert_eq!(owner.commit(&mut value).unwrap(), 1);
        let backup = fs::read(root.0.join(BACKUP)).unwrap();
        for bad in [vec![0; 3], vec![1; LIMIT + 1]] {
            fs::write(root.0.join(FILE), &bad).unwrap();
            let mut restart = root.store(false);
            assert!(restart.load().is_err());
            let mut restored = restart.recover().unwrap();
            assert_eq!((restored.mode, restored.safe, restored.fresh), (COEXIST, 1, 0));
            assert_eq!(restored.items[0], value.items[0]);
            assert!(restart.commit(&mut restored).is_err());
            assert_eq!(fs::read(root.0.join(FILE)).unwrap(), bad);
            assert_eq!(fs::read(root.0.join(BACKUP)).unwrap(), backup);
        }
    }

    #[test]
    fn validate_all_items_before_writing_any_byte() {
        let root = Scratch::new("invalid");
        let mut store = root.store(false);
        let mut value = store.load().unwrap();
        value.count = 2;
        value.items[0] = item(11, 3, TOP_BAR);
        for bad in [
            item(11, 4, 2), item(12, 3, TOP_BAR), item(12, 0, 2), item(0, 9, 2),
            item(12, 4, 4), VgPlacement { style: 3, ..item(12, 4, 2) },
            VgPlacement { x: f32::NAN, ..item(12, 4, 2) },
            VgPlacement { width: f32::INFINITY, ..item(12, 4, 2) },
            VgPlacement { visible: 2, ..item(12, 4, 2) },
        ] {
            value.items[1] = bad;
            assert!(store.commit(&mut value).is_err());
        }
        value.count = 65;
        assert!(store.commit(&mut value).is_err());
        assert_eq!(fs::read_dir(&root.0).unwrap().count(), 0);
        value.count = 64;
        for (i, p) in value.items.iter_mut().enumerate() { *p = item(1 + i as u64, 2, 2); }
        assert_eq!(store.commit(&mut value).unwrap(), 1);
        assert_eq!(root.store(false).load().unwrap(), value);
    }

    // Frozen v1 wire sample independent of the current Layout serializer.
    // Protect locally in the scratch profile, never check in a user's DPAPI blob.
    fn legacy() -> serde_json::Value {
        serde_json::json!({
            "version": 1, "revision": 11, "mode": 2,
            "items": [{
                "id": 27, "screen": 9, "x": 1.25, "y": 2.5, "width": 230.25,
                "height": 81.75, "kind": 2, "style": 0, "locked": 0, "visible": 1
            }]
        })
    }

    fn seal(value: &serde_json::Value) -> Vec<u8> {
        dock_storage::protect(&serde_json::to_vec(value).unwrap()).unwrap()
    }

    #[test]
    fn i91_v1_roundtrip_across_rollback() {
        let root = Scratch::new("i91-rollback");
        let file = root.0.join(FILE);
        let backup = root.0.join(BACKUP);
        let mut wire = legacy();
        let old = seal(&wire);
        fs::write(&file, &old).unwrap();
        let mut current = root.store(false);
        let mut snapshot = current.load().unwrap();
        assert_eq!((snapshot.revision, snapshot.fresh, snapshot.safe), (11, 0, 0));
        snapshot.items[0].locked = 1;
        assert_eq!(current.commit(&mut snapshot).unwrap(), 1);
        assert_eq!(fs::read(&backup).unwrap(), old);

        // Compare the entire projected payload, including the absence of
        // consent, startup flags, tokens or new fields the old reader rejects.
        wire["revision"] = 12.into();
        wire["items"][0]["locked"] = 1.into();
        let saved = fs::read(&file).unwrap();
        let json = dock_storage::unprotect(&saved).unwrap();
        assert_eq!(serde_json::from_slice::<serde_json::Value>(&json).unwrap(), wire);

        // An older editor writes a newer revision while the modern editor
        // still has a draft. It must win, including after the next restart.
        wire["revision"] = 13.into();
        wire["mode"] = 1.into();
        wire["items"][0]["screen"] = 22.into();
        let rollback = seal(&wire);
        fs::write(&backup, &saved).unwrap();
        fs::write(&file, &rollback).unwrap();
        assert_eq!(current.commit(&mut snapshot).unwrap(), -1);
        assert_eq!(fs::read(&file).unwrap(), rollback);
        let mut upgraded = root.store(false);
        let mut again = upgraded.load().unwrap();
        assert_eq!(again, current.load().unwrap());
        assert_eq!((again.revision, again.mode, again.items[0].screen), (13, COEXIST, 22));
        assert_eq!((again.items[0].id, again.items[0].locked), (27, 1));
        again.items[0].visible = 0;
        assert_eq!(upgraded.commit(&mut again).unwrap(), 1);
        assert_eq!(again.revision, 14);
        assert_eq!(fs::read(backup).unwrap(), rollback);
        assert_eq!(root.store(false).load().unwrap(), again);
    }

    #[test]
    fn i91_rejects_unknown_and_interrupted_writes() {
        use std::os::windows::fs::OpenOptionsExt;
        let root = Scratch::new("i91-interrupt");
        let file = root.0.join(FILE);
        let backup = root.0.join(BACKUP);
        let old = seal(&legacy());
        fs::write(&file, &old).unwrap();
        let mut writer = root.store(false);
        let mut draft = writer.load().unwrap();
        draft.items[0].visible = 0;

        // Allow the CAS read but deny replacement of the destination. The
        // actual Windows rename fails after the backup has been published.
        let held = fs::OpenOptions::new().read(true).share_mode(1).open(&file).unwrap();
        assert!(writer.commit(&mut draft).is_err());
        drop(held);
        assert_eq!(draft.revision, 11);
        assert_eq!(fs::read(&file).unwrap(), old);
        assert_eq!(fs::read(&backup).unwrap(), old);
        assert!(fs::read_dir(&root.0).unwrap().all(|e| {
            !e.unwrap().file_name().to_string_lossy().ends_with(".tmp")
        }));
        assert_eq!(root.store(false).load().unwrap().items[0].visible, 1);

        for n in 0..3 {
            let mut unknown = legacy();
            match n {
                0 => unknown["version"] = 2.into(),
                1 => unknown["unrecognized"] = true.into(),
                _ => unknown["items"][0]["unrecognized"] = 3.into(),
            }
            let future = seal(&unknown);
            fs::write(&file, &future).unwrap();
            let mut restart = root.store(false);
            assert!(restart.load().is_err());
            let mut safe = restart.recover().unwrap();
            assert_eq!((safe.safe, safe.mode, safe.fresh), (1, COEXIST, 0));
            assert!(restart.commit(&mut safe).is_err());
            assert_eq!(writer.commit(&mut draft).unwrap(), -1);
            assert_eq!(fs::read(&file).unwrap(), future);
            assert_eq!(fs::read(&backup).unwrap(), old);
        }
    }
}
