//! The shell is two bytes in a private directory. No Explorer or desktop APIs.
#![forbid(unsafe_code)]

#[path = "../../../third-party/macdock/taskbar_recovery.rs"]
mod recovery;

use std::{
    env, fs,
    io::Write,
    path::{Path, PathBuf},
    process::{self, Child, Command, Stdio},
    sync::atomic::{AtomicU64, Ordering},
    thread,
    time::{Duration, Instant, SystemTime, UNIX_EPOCH},
};
use vitra_core::taskbar::{effective, preference, Context, Lease, Mode, Recovery, Shell};

const ROLE: &str = "VITRA_E15_TASKBAR_FIXTURE";
const PREFIX: &str = "vitra-e15-taskbar-";
const JOURNAL: &str = "taskbar.state";
const TEST: &str = "independent_taskbar_guard";
const OWNER_CRASH: i32 = 71;
const GUARD_CRASH: i32 = 72;

struct Scratch(PathBuf);

impl Scratch {
    fn new() -> Self {
        static NEXT: AtomicU64 = AtomicU64::new(1);
        let now = SystemTime::now().duration_since(UNIX_EPOCH).unwrap().as_nanos();
        let id = NEXT.fetch_add(1, Ordering::Relaxed);
        let path = env::temp_dir().join(format!("{PREFIX}{}-{now}-{id}", process::id()));
        fs::create_dir(&path).unwrap();
        Self(path)
    }
}

impl Drop for Scratch {
    fn drop(&mut self) {
        let _ = fs::remove_dir_all(&self.0);
    }
}

// MacDock's own two tests call crate::config::dir(). Keep their files isolated too.
mod config {
    use super::{PathBuf, Scratch};
    thread_local! { static ROOT: Scratch = Scratch::new(); }

    pub fn dir() -> PathBuf {
        ROOT.with(|root| root.0.clone())
    }
}

fn write_shell(root: &Path, shell: Shell) {
    fs::write(root.join("shell"), [shell.bits, u8::from(shell.visible)]).unwrap();
}

fn shell(root: &Path) -> Shell {
    let bytes = fs::read(root.join("shell")).unwrap();
    assert!(bytes.len() == 2 && bytes[0] <= 3 && bytes[1] <= 1);
    Shell { bits: bytes[0], visible: bytes[1] == 1 }
}

fn context(owner: u32) -> Context {
    Context {
        owner: owner.into(),
        explorer: 42,
        guard_alive: true,
        screen_ready: true,
        verified: true,
    }
}

// Test-only companion to the unmodified one-byte MacDock journal. Require
// an exact readback of both files before accepting the peers' in-memory lease.
fn metadata(lease: Lease) -> Vec<u8> {
    let mut bytes = lease.owner.to_le_bytes().to_vec();
    bytes.extend_from_slice(&lease.explorer.to_le_bytes());
    bytes.extend_from_slice(&[
        u8::from(lease.original.visible), lease.target.bits, u8::from(lease.target.visible),
    ]);
    bytes
}

fn saved(root: &Path, lease: Lease) -> Option<Lease> {
    let bits = recovery::read(&root.join(JOURNAL)).ok()??;
    let bytes = fs::read(root.join("lease")).ok()?;
    (bits == isize::from(lease.original.bits) && bytes == metadata(lease)).then_some(lease)
}

fn prepare(root: &Path, ctx: Context) -> Lease {
    let mode = preference(true, None);
    assert_eq!(mode, Mode::Immersive);
    let original = shell(root);
    for blocked in [
        Context { guard_alive: false, ..ctx },
        Context { screen_ready: false, ..ctx },
    ] {
        assert!(Lease::prepare(mode, blocked, original).is_none());
        assert_eq!(effective(blocked, None, Some(original)), Mode::Coexist);
    }
    let lease = Lease::prepare(mode, ctx, original).unwrap();
    assert_eq!(lease.apply(ctx, original, None), None);
    let file = root.join(JOURNAL);
    assert_eq!(recovery::read(&file).unwrap(), None);
    let bits = isize::from(original.bits);
    assert_eq!(recovery::prepare(&file, bits).unwrap(), bits);
    assert_eq!(lease.apply(ctx, original, saved(root, lease)), None);
    let mut record = fs::OpenOptions::new().write(true).create_new(true)
        .open(root.join("lease")).unwrap();
    record.write_all(&metadata(lease)).unwrap();
    record.sync_all().unwrap();
    lease
}

fn apply(root: &Path, lease: Lease, ctx: Context) {
    let target = lease.apply(ctx, shell(root), saved(root, lease)).unwrap();
    assert_eq!(target, Shell { bits: lease.original.bits | 1, visible: false });
    assert_eq!(effective(ctx, Some(lease), Some(shell(root))), Mode::Coexist);
    write_shell(root, target);
    assert!(lease.committed(ctx, Some(shell(root))));
    assert_eq!(effective(ctx, Some(lease), Some(shell(root))), Mode::Immersive);
}

fn restore(root: &Path, lease: Lease, ctx: Context) {
    let file = root.join(JOURNAL);
    assert_eq!(shell(root), lease.target);
    assert_eq!(saved(root, lease), Some(lease));
    assert_eq!(lease.recover(ctx, None, false), Recovery::Pending);
    let Recovery::Restore(original) = lease.recover(ctx, Some(shell(root)), false) else {
        panic!("lost the recovery request");
    };
    assert_eq!(original, lease.original);
    assert_eq!(shell(root), lease.target);
    write_shell(root, original);
    assert_eq!(lease.recover(ctx, Some(shell(root)), false), Recovery::Clear);
    assert_eq!(effective(ctx, Some(lease), Some(shell(root))), Mode::Coexist);
    fs::remove_file(file).unwrap();
    fs::remove_file(root.join("lease")).unwrap();
}

fn wait_for(label: &str, mut poll: impl FnMut() -> bool) {
    let start = Instant::now();
    while !poll() {
        assert!(start.elapsed() < Duration::from_secs(10), "timeout: {label}");
        thread::sleep(Duration::from_millis(10));
    }
}

struct Peer(Child);

impl Peer {
    fn spawn(root: &Path, role: &str) -> Self {
        Self(Command::new(env::current_exe().unwrap())
            .args(["--exact", TEST, "--nocapture"])
            .env(ROLE, role)
            .current_dir(root)
            .stdout(Stdio::null())
            .spawn()
            .unwrap())
    }

    fn ready(&mut self, root: &Path) {
        wait_for("peer handshake", || {
            assert!(self.0.try_wait().unwrap().is_none(), "peer exited before handshake");
            root.join("ready").exists()
        });
    }

    fn exited(&mut self, code: i32) {
        wait_for("peer exit", || self.0.try_wait().unwrap().is_some());
        assert_eq!(self.0.wait().unwrap().code(), Some(code));
    }
}

impl Drop for Peer {
    fn drop(&mut self) {
        // Failure cleanup is limited to the exact test child we spawned.
        if let Ok(None) = self.0.try_wait() {
            let _ = self.0.kill();
            let start = Instant::now();
            while start.elapsed() < Duration::from_secs(2)
                && matches!(self.0.try_wait(), Ok(None))
            {
                thread::sleep(Duration::from_millis(10));
            }
        }
    }
}

fn child(role: &str) {
    let root = env::current_dir().unwrap().canonicalize().unwrap();
    let temp = env::temp_dir().canonicalize().unwrap();
    assert_eq!(root.parent(), Some(temp.as_path()));
    assert!(root.file_name().unwrap().to_string_lossy().starts_with(PREFIX));
    let original = shell(&root);
    let ctx = context(process::id());
    let lease = match role {
        "owner" | "owner-crash" => Some(prepare(&root, ctx)),
        "guard-crash" => None,
        _ => panic!("unknown test role"),
    };
    assert_eq!(recovery::read(&root.join(JOURNAL)).unwrap(), Some(isize::from(original.bits)));
    assert_eq!(shell(&root), original);
    fs::write(root.join("ready"), []).unwrap();
    wait_for("peer release", || root.join("release").exists());
    if let Some(lease) = lease {
        apply(&root, lease, ctx);
        if role == "owner-crash" {
            process::exit(OWNER_CRASH); // No destructor or cleanup in the owner.
        }
    } else {
        assert_eq!(shell(&root), Shell { bits: original.bits | 1, visible: false });
        process::exit(GUARD_CRASH);
    }
}

#[test]
fn independent_taskbar_guard() {
    if let Ok(role) = env::var(ROLE) {
        return child(&role);
    }

    for bits in 0..=3 {
        let original = Shell { bits, visible: true };
        for (role, code) in [("owner", 0), ("owner-crash", OWNER_CRASH)] {
            // This process is the independent guard. It observes a real child
            // handle, never a PID lookup, heartbeat timeout or "exiting" flag.
            let scratch = Scratch::new();
            let root = &scratch.0;
            write_shell(root, original);
            let mut owner = Peer::spawn(root, role);
            let ctx = context(owner.0.id());
            let lease = Lease::prepare(Mode::Immersive, ctx, original).unwrap();
            owner.ready(root);
            assert_eq!(shell(root), original);
            assert_eq!(saved(root, lease), Some(lease));
            fs::write(root.join("release"), []).unwrap();
            owner.exited(code);
            restore(root, lease, ctx);
            assert_eq!(shell(root), original);
            assert!(!root.join(JOURNAL).exists());
        }

        // Reverse the roles. The owner must roll back immediately if the
        // independent guard dies while the shell is hidden.
        let scratch = Scratch::new();
        let root = &scratch.0;
        write_shell(root, original);
        let mut ctx = context(process::id());
        let lease = prepare(root, ctx);
        let mut guard = Peer::spawn(root, "guard-crash");
        guard.ready(root);
        apply(root, lease, ctx);
        fs::write(root.join("release"), []).unwrap();
        guard.exited(GUARD_CRASH);
        ctx.guard_alive = false;
        assert_eq!(effective(ctx, Some(lease), Some(shell(root))), Mode::Coexist);
        restore(root, lease, ctx);
        assert_eq!(shell(root), original);
        assert!(!root.join(JOURNAL).exists());
    }
}
