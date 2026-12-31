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
    fn native_profile_bounds_reject_changes_without_replacing_the_last_snapshot() {
        let root = std::env::temp_dir().join(format!("vitra-profile-bounds-{}", std::process::id()));
        fs::create_dir(&root).unwrap();
        let key = 123u64.to_le_bytes();
        assert!(!transact(&root, u32::MAX, b"", &key).unwrap());
        assert_eq!(fs::read_dir(&root).unwrap().count(), 0);

        // The bound applies to opaque ciphertext, including embedded zeroes.
        let mut bytes = vec![0u8; 96 * 1024 + 1];
        bytes[0] = 7;
        let at_limit = &bytes[..bytes.len() - 1];
        assert!(transact(&root, VG_LAUNCHER, b"", at_limit).unwrap());
        assert!(!transact(&root, VG_LAUNCHER, at_limit, &bytes).unwrap());
        assert_eq!(fs::read(root.join("launcher.v1")).unwrap(), at_limit);
        assert!(transact(&root, VG_LAUNCHER, at_limit, b"cleared").unwrap());

        assert!(transact(&root, VG_DISPLAYS, b"", &key).unwrap());
        assert!(!transact(&root, VG_DISPLAYS, &key, &key[..7]).unwrap());
        assert!(!transact(&root, VG_DISPLAYS, &key, &[1; 9]).unwrap());
        assert_eq!(fs::read(root.join("displays.v1")).unwrap(), key);
        assert_eq!(fs::read(root.join("launcher.v1")).unwrap(), b"cleared");
        fs::remove_dir_all(root).unwrap();
    }

    #[test]
    fn unreadable_history_blocks_only_its_own_store_and_retry_uses_the_latest_bytes() {
        use std::os::windows::fs::OpenOptionsExt;
        let root = std::env::temp_dir().join(format!("vitra-profile-busy-{}", std::process::id()));
        fs::create_dir(&root).unwrap();
        let path = root.join("launcher.v1");
        let old = 123u64.to_le_bytes();
        let cleared = 124u64.to_le_bytes();
        let put = |before: &[u8], after: &[u8]| transact(&root, VG_LAUNCHER, before, after);
        assert!(put(b"", &old).unwrap());

        // Deny opening the actual snapshot, independently of the writer lock.
        let busy = File::options().read(true).share_mode(0).open(&path).unwrap();
        assert!(put(&old, &cleared).is_err());
        assert!(transact(&root, VG_DISPLAYS, b"", &old).unwrap());
        drop(busy);
        assert_eq!(fs::read(&path).unwrap(), old);
        assert!(put(&old, &cleared).unwrap());

        // Same length and a matching revision in a different store do not
        // entitle a stale writer to replace the cleared history.
        assert!(!put(&old, b"revived").unwrap());
        assert_eq!(fs::read(&path).unwrap(), cleared);
        assert_eq!(fs::read(root.join("displays.v1")).unwrap(), old);
        // Only the two profiles and their writer locks. No history backup.
        assert_eq!(fs::read_dir(&root).unwrap().count(), 4);
        fs::remove_dir_all(root).unwrap();
    }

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
