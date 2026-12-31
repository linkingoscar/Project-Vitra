//! R05. Count incomplete launches, independently for Dock and Glass. A marker
//! contains a single ASCII digit, never a command line, path or user data.
use crate::dock::{local_settings_dir, regular_path, Staged};
use std::fs::{self, File};
use std::io::{self, ErrorKind, Read};
use std::os::windows::fs::OpenOptionsExt;
use std::path::{Path, PathBuf};

struct Attempt {
    pending: PathBuf,
    _owner: File,
}

impl Attempt {
    fn claim(directory: &Path, dock: bool) -> io::Result<Self> {
        crate::dock::create_settings_dir(directory)?;
        let pending = directory.join(if dock { "dock-startup.pending" } else { "glass-startup.pending" });
        let lock = pending.with_extension("lock");
        if let Err(e) = regular_path(&lock, false) {
            if e.kind() != ErrorKind::NotFound { return Err(e); }
        }
        // Only one instance may count a given attempt. FILE_SHARE_DELETE
        // allows cleanup before releasing the handle, without a close/unlink race.
        let owner = fs::OpenOptions::new().read(true).write(true).create(true)
            .truncate(false).share_mode(0x4).open(lock)?;
        Ok(Self { pending, _owner: owner })
    }

    fn failures(&self) -> io::Result<u8> {
        match regular_path(&self.pending, false) {
            Err(e) if e.kind() == ErrorKind::NotFound => return Ok(0),
            result => result?,
        }
        let mut count = Vec::new();
        File::open(&self.pending)?.take(2).read_to_end(&mut count)?;
        // Empty, malformed or interrupted markers need an explicit retry.
        Ok(if count == b"1" { 1 } else { 2 })
    }

    fn record(&self, previous: u8) -> io::Result<()> {
        let count = if previous == 0 { b"1" } else { b"2" };
        Staged::write_bytes(&self.pending, count)?.commit(&self.pending)
    }
}

impl Drop for Attempt {
    fn drop(&mut self) {
        // A crash may leave this file in place. The OS releases the exclusive
        // handle, so its mere presence never counts as a failed attempt.
        let _ = fs::remove_file(self.pending.with_extension("lock"));
    }
}

pub(crate) struct Startup {
    attempt: Option<Attempt>,
    pub(crate) solid: bool,
}

impl Startup {
    pub(crate) fn begin(dock: bool, forced: bool) -> Option<Self> {
        Self::prepare(local_settings_dir().as_deref(), dock, forced, || vitra_sys::confirm_recovery(dock))
    }

    fn prepare(
        directory: Option<&Path>, dock: bool, forced: bool, confirm: impl FnOnce() -> bool,
    ) -> Option<Self> {
        let attempt = directory.and_then(|dir| Attempt::claim(dir, dock).ok());
        let previous = attempt.as_ref().and_then(|a| a.failures().ok());
        let recovery = forced || previous == Some(2);
        if recovery && !confirm() { return None; }
        // Read-only profiles or a concurrent initializer cannot safely update
        // the journal. Start solid without touching the owner's marker.
        let attempt = attempt.filter(|a| previous.is_some_and(|n| a.record(n).is_ok()));
        Some(Self { solid: recovery || attempt.is_none(), attempt })
    }

    pub(crate) fn ready(&mut self) {
        // Only the initial UI state, after creation of the input and tray
        // surfaces, clears the journal. A normal solid startup counts too.
        if let Some(attempt) = self.attempt.take() {
            if let Ok(_scope) = crate::dock::scope_guard() {
                let _ = fs::remove_file(&attempt.pending);
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn directory(test: &str) -> PathBuf {
        let path = std::env::temp_dir().join(format!("vitra-startup-{test}-{}", std::process::id()));
        fs::create_dir(&path).unwrap();
        path
    }

    #[test]
    fn two_incomplete_starts_require_confirmation_before_a_solid_retry() {
        let dir = directory("failures");
        let pending = dir.join("dock-startup.pending");
        for count in [b"1", b"2"] {
            let attempt = Startup::prepare(Some(&dir), true, false, || panic!()).unwrap();
            assert!(!attempt.solid);
            drop(attempt); // No ready event.
            assert_eq!(fs::read(&pending).unwrap(), count);
        }
        assert!(Startup::prepare(Some(&dir), true, false, || false).is_none());
        assert_eq!(fs::read(&pending).unwrap(), b"2");
        let mut retry = Startup::prepare(Some(&dir), true, false, || true).unwrap();
        assert!(retry.solid);
        retry.ready();
        assert!(!pending.exists());
        let mut normal = Startup::prepare(Some(&dir), true, false, || panic!()).unwrap();
        assert!(!normal.solid);
        normal.ready();
        fs::remove_dir(dir).unwrap();
    }

    #[test]
    fn forced_recovery_and_parallel_instances_cannot_clear_another_attempt() {
        let dir = directory("parallel");
        assert!(Startup::prepare(Some(&dir), true, true, || false).is_none());
        let mut first = Startup::prepare(Some(&dir), true, false, || panic!()).unwrap();
        let mut parallel = Startup::prepare(Some(&dir), true, false, || panic!()).unwrap();
        assert!(parallel.solid);
        parallel.ready();
        let mut other = Startup::prepare(Some(&dir), false, true, || true).unwrap();
        assert!(other.solid);
        other.ready();
        assert_eq!(fs::read(dir.join("dock-startup.pending")).unwrap(), b"1");
        first.ready();
        fs::remove_dir(dir).unwrap();
        assert!(Startup::prepare(None, false, false, || panic!()).unwrap().solid);
    }
}
