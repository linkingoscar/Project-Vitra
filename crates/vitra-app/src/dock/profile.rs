//! Native profiles use the same writer and atomic replacement as Dock pins.
//! Compare opaque snapshots while holding the writer. Never retain a backup
//! of a launcher history the user may just have disabled and erased.
use super::{create_settings_dir, local_settings_dir, profile_writer, regular_path, Staged};
use std::fs::{self, File};
use std::io::{self, ErrorKind, Read};
use std::path::Path;
use vitra_sys::{VG_DISPLAYS, VG_LAUNCHER};

fn transact(directory: &Path, kind: u32, before: &[u8], after: &[u8]) -> io::Result<bool> {
    let valid_home = |bytes: &[u8]| bytes.is_empty() || (bytes.len() == 8 && bytes != [0; 8]);
    let name = match kind {
        VG_LAUNCHER if !after.is_empty() && before.len().max(after.len()) <= 96 * 1024 => "launcher.v1",
        VG_DISPLAYS if valid_home(before) && valid_home(after) => "displays.v1",
        _ => return Ok(false),
    };
    create_settings_dir(directory)?;
    let path = directory.join(name);
    let _writer = profile_writer(&directory.join(format!("{name}.lock")))?;
    match regular_path(&path, false) {
        Ok(()) => {
            if before.is_empty() { return Ok(false); }
            let mut latest = Vec::new();
            File::open(&path)?.take(before.len() as u64 + 1).read_to_end(&mut latest)?;
            if latest != before { return Ok(false); }
        }
        Err(e) if e.kind() == ErrorKind::NotFound => {
            if !before.is_empty() { return Ok(false); }
        }
        Err(e) => return Err(e),
    }
    if after.is_empty() {
        if !before.is_empty() { fs::remove_file(path)?; }
    } else {
        Staged::write_bytes(&path, after)?.commit(&path)?;
    }
    Ok(true)
}

pub(super) fn replace(kind: u32, before: &[u8], after: &[u8]) -> bool {
    if kind == VG_DISPLAYS && vitra_sys::display_key() != 0 { return false; }
    local_settings_dir().is_some_and(|directory| {
        transact(&directory, kind, before, after).unwrap_or(false)
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn native_preferences_require_an_exclusive_writer_and_matching_snapshot() {
        let root = std::env::temp_dir().join(format!("vitra-native-profiles-{}", std::process::id()));
        fs::create_dir(&root).unwrap();
        let launcher = root.join("launcher.v1");
        let lock = root.join("launcher.v1.lock");
        let put = |old: &[u8], new: &[u8]| transact(&root, VG_LAUNCHER, old, new);
        assert!(put(b"", b"enabled").unwrap());
        let writer = profile_writer(&lock).unwrap();
        assert!(put(b"enabled", b"blocked").is_err());
        assert_eq!(fs::read(&launcher).unwrap(), b"enabled");
        drop(writer);
        assert!(put(b"enabled", b"disabled").unwrap());
        assert!(!put(b"enabled", b"replay").unwrap());
        assert!(!put(b"", b"fresh").unwrap());
        assert!(!put(b"disable", b"partial").unwrap());
        assert!(!put(b"disabled", b"").unwrap());
        assert_eq!(fs::read(&launcher).unwrap(), b"disabled");
        let home = |old: &[u8], new: &[u8]| transact(&root, VG_DISPLAYS, old, new).unwrap();
        let key = 123u64.to_le_bytes();
        assert!(!home(b"", &[0; 8]));
        assert!(home(b"", &key));
        assert!(!home(&[1; 8], b""));
        assert!(home(&key, b""));
        assert!(!home(&key, &key));
        fs::remove_file(launcher).unwrap();
        fs::remove_file(lock).unwrap();
        fs::remove_file(root.join("displays.v1.lock")).unwrap();
        fs::remove_dir(root).unwrap();
    }
}
