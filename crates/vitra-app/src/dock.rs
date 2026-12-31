//! Translate native snapshots and commit only validated built-in pin IDs.
use std::fs::{self, File};
use std::io::{self, Read, Write};
use std::os::windows::fs::MetadataExt;
use std::path::{Component, Path, PathBuf, Prefix};
use vitra_core::dock::{Edit, Pins, Window};
use vitra_sys as sys;

const ORDER: &str = "dock-v1.txt";
const BACKUP: &str = "dock-v1.bak";

pub(crate) struct Dock {
    pins: Pins,
    directory: Option<PathBuf>,
    pub(crate) safe_start: bool,
}

fn edit(reason: u32) -> Option<Edit> {
    match reason {
        0x101..=0x108 => Some(Edit::Toggle((reason & 15).into())),
        0x200..=0x2ff => Some(Edit::Move {
            from: ((reason >> 4) & 15).into(),
            to: (reason & 15).into(),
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

fn items(pins: &Pins, windows: Vec<sys::VgDockWindow>) -> Vec<sys::VgDockItem> {
    let windows = windows.into_iter().map(|w| {
        let n = w.label.iter().position(|&unit| unit == 0).unwrap_or(w.label.len());
        Window {
            app: w.app,
            token: w.token,
            active: w.active != 0,
            label: if n == 0 { "应用".into() } else { String::from_utf16_lossy(&w.label[..n]) },
        }
    });
    pins.groups(windows, sys::VG_DOCK_ITEMS)
        .into_iter()
        .map(|g| sys::VgDockItem {
            app: g.app,
            flags: (u32::from(g.pinned) * sys::VG_DOCK_PINNED)
                | (u32::from(g.active) * sys::VG_DOCK_ACTIVE),
            count: g.count,
            label: label(&g.label),
        })
        .collect()
}

fn settings_dir(base: &Path) -> Option<PathBuf> {
    let mut parts = base.components();
    let Component::Prefix(prefix) = parts.next()? else {
        return None;
    };
    if !matches!(prefix.kind(), Prefix::Disk(_) | Prefix::VerbatimDisk(_))
        || parts.next()? != Component::RootDir
        || !parts.all(|part| matches!(part, Component::Normal(_)))
    {
        return None;
    }
    Some(base.join("Vitra"))
}

fn regular_path(path: &Path, directory: bool) -> io::Result<()> {
    // Decline junctions and other reparse points inside the app directory.
    const REPARSE: u32 = 0x400;
    let metadata = fs::symlink_metadata(path)?;
    if metadata.file_attributes() & REPARSE != 0 || metadata.is_dir() != directory {
        return Err(io::ErrorKind::InvalidInput.into());
    }
    Ok(())
}

fn read(path: &Path) -> io::Result<Pins> {
    regular_path(path, false)?;
    let mut text = String::new();
    File::open(path)?.take(65).read_to_string(&mut text)?;
    if text.len() > 64 {
        return Err(io::ErrorKind::InvalidData.into());
    }
    let ids = text
        .split_ascii_whitespace()
        .map(str::parse::<u64>)
        .collect::<Result<Vec<_>, _>>()
        .map_err(|_| io::ErrorKind::InvalidData)?;
    Pins::from_ids(ids).ok_or_else(|| io::ErrorKind::InvalidData.into())
}

// A temporary file belongs to this edit only. Never clean up a preexisting file.
struct Staged(PathBuf);

impl Staged {
    fn write(path: &Path, pins: &Pins) -> io::Result<Self> {
        let mut name = path.as_os_str().to_owned();
        name.push(format!(".{}.tmp", std::process::id()));
        let temp = PathBuf::from(name);
        let mut file = File::create_new(&temp)?;
        let staged = Self(temp);
        let result = (|| {
            for id in pins.ids() {
                writeln!(file, "{id}")?;
            }
            file.sync_all()
        })();
        drop(file);
        result?;
        Ok(staged)
    }

    fn commit(mut self, destination: &Path) -> io::Result<()> {
        fs::rename(&self.0, destination)?;
        self.0.clear();
        Ok(())
    }
}

impl Drop for Staged {
    fn drop(&mut self) {
        if !self.0.as_os_str().is_empty() {
            let _ = fs::remove_file(&self.0);
        }
    }
}

impl Dock {
    pub(crate) fn load() -> Self {
        let directory = std::env::var_os("LOCALAPPDATA")
            .and_then(|base| settings_dir(Path::new(&base)));
        let (pins, safe_start) = directory.as_deref().map_or((Pins::default(), false), Self::restore);
        Self { pins, directory, safe_start }
    }

    fn restore(directory: &Path) -> (Pins, bool) {
        match regular_path(directory, true) {
            Ok(()) => {}
            Err(e) => return (Pins::default(), e.kind() != io::ErrorKind::NotFound),
        }
        match read(&directory.join(ORDER)) {
            Ok(pins) => (pins, false),
            Err(first) => match read(&directory.join(BACKUP)) {
                Ok(pins) => (pins, false),
                Err(second) => (
                    Pins::default(),
                    first.kind() != io::ErrorKind::NotFound || second.kind() != io::ErrorKind::NotFound,
                ),
            },
        }
    }

    fn stage(&self, pins: &Pins) -> io::Result<(Staged, PathBuf)> {
        let directory = self.directory.as_deref().ok_or(io::ErrorKind::NotFound)?;
        fs::create_dir_all(directory)?;
        regular_path(directory, true)?;
        let path = directory.join(ORDER);
        let backup = directory.join(BACKUP);
        for target in [&path, &backup] {
            if let Err(e) = regular_path(target, false) {
                if e.kind() != io::ErrorKind::NotFound {
                    return Err(e);
                }
            }
        }
        let draft = Staged::write(&path, pins)?;
        Staged::write(&backup, &self.pins)?.commit(&backup)?;
        Ok((draft, path))
    }

    pub(crate) fn initial(&self) -> Vec<sys::VgDockItem> {
        items(&self.pins, Vec::new())
    }

    fn publish(host: &mut sys::Host, pins: &Pins, rollback: bool) -> Result<(), i32> {
        let (revision, windows) = host.dock_read()?;
        host.dock_set(revision, &items(pins, windows), rollback)
    }

    pub(crate) fn update(&mut self, host: &mut sys::Host, reason: Option<u32>) -> Result<(), i32> {
        let Some(reason) = reason else {
            return Self::publish(host, &self.pins, false);
        };
        let Some(next) = edit(reason).and_then(|change| self.pins.edited(change)) else {
            return Self::publish(host, &self.pins, true);
        };
        if next == self.pins {
            return Self::publish(host, &self.pins, false);
        }
        if let Ok((draft, path)) = self.stage(&next) {
            // A foreground change can invalidate the inventory between read and set.
            let mut result = Self::publish(host, &next, false);
            if result == Err(sys::VG_EXPIRED) {
                result = Self::publish(host, &next, false);
            }
            if result.is_ok() && draft.commit(&path).is_ok() {
                self.pins = next;
                return Ok(());
            }
        }
        Self::publish(host, &self.pins, true)
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::{SystemTime, UNIX_EPOCH};

    #[test]
    fn dock_updates_respect_ids_and_utf16_boundaries() {
        assert!(edit(0x109).is_none());
        let moved = Pins::default().edited(edit(0x213).unwrap()).unwrap();
        assert_eq!(moved.ids(), &[2, 3, 1, 4, 5, 6]);
        assert!(moved.edited(edit(0x2f1).unwrap()).is_none());
        let text = "界".repeat(62);
        let data = label(&format!("{text}🚀"));
        assert_eq!(data[62], 0);
        assert_eq!(String::from_utf16(&data[..62]).unwrap(), text);
        assert_eq!(label("a\0b"), label("a"));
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
        assert_eq!(Dock::restore(&dir), (Pins::default(), false));
        assert!(!dir.exists());
        let model = Dock {
            pins: Pins::default(),
            directory: Some(dir.clone()),
            safe_start: false,
        };
        let next = model.pins.edited(edit(0x108).unwrap()).unwrap();
        let (draft, path) = model.stage(&next).unwrap();
        assert!(!path.exists());
        assert!(model.stage(&next).is_err());
        draft.commit(&path).unwrap();
        assert_eq!(fs::read_to_string(&path).unwrap(), "1\n2\n3\n4\n5\n6\n8\n");
        assert_eq!(Dock::restore(&dir), (next.clone(), false));
        fs::write(&path, r"C:\invalid.exe").unwrap();
        assert_eq!(Dock::restore(&dir), (Pins::default(), false));
        let backup = dir.join(BACKUP);
        fs::write(&backup, "1 1").unwrap();
        assert_eq!(Dock::restore(&dir), (Pins::default(), true));
        fs::remove_file(&path).unwrap();
        fs::create_dir(&path).unwrap();
        assert!(model.stage(&next).is_err());
        fs::remove_dir(&path).unwrap();
        fs::remove_file(&backup).unwrap();
        fs::remove_dir(&dir).unwrap();
        fs::remove_dir(&root).unwrap();
    }
}
