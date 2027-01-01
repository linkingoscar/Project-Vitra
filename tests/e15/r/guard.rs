//! Deterministic D01 input sequences for the actual I7 recovery planner.
//! No files, processes, Shell calls, timers or independent recovery policy.
#![forbid(unsafe_code)]

#[path = "../../../crates/vitra-core/src/taskbar.rs"]
mod taskbar;

use taskbar::{
    effective, preference, Context, Field::*, Lease, Mode::*, Recovery::*, Shell,
};

const READY: Context = Context {
    owner: 19,
    explorer: 71,
    guard_alive: true,
    screen_ready: true,
    verified: true,
};

fn main() {
    assert_eq!(preference(true, None), Immersive);
    assert_eq!(preference(false, None), Coexist);
    assert_eq!(preference(true, Some(Fusion)), Fusion);
    for bits in [0, 2] {
        let original = Shell { bits, visible: true };
        let lease = Lease::prepare(preference(true, None), READY, original).unwrap();
        let target = lease.target;
        let plan = Some(lease);
        assert_eq!(lease.apply(READY, original, None), None);
        for blocked in [
            Context { guard_alive: false, ..READY },
            Context { screen_ready: false, ..READY },
            Context { verified: false, ..READY },
        ] {
            assert_eq!(lease.apply(blocked, original, plan), None);
            assert_eq!(effective(blocked, plan, Some(target)), Coexist);
        }
        assert_eq!(lease.apply(READY, original, plan), Some(target));
        for (partial, auto, window) in [
            (Shell { bits: bits | 1, ..original }, Owned, Unknown),
            (Shell { visible: false, ..original }, Unknown, Owned),
        ] {
            assert_eq!(effective(READY, plan, Some(partial)), Coexist);
            assert_eq!(lease.recover(READY, Some(partial), false), Pending);
            assert_eq!(lease.recover_fields(READY, Some(partial), auto, window), Restore(original));
            assert_eq!(lease.recover_fields(READY, None, auto, window), Pending);
            assert_eq!(lease.recover(READY, Some(original), false), Clear);
        }
        // User edits survive, including a different Shell bit. Only the
        // independently attributable window visibility is returned.
        let edit = Shell { bits: target.bits ^ 2, ..target };
        let returned = Shell { visible: true, ..edit };
        assert_eq!(lease.recover_fields(READY, Some(edit), External, Owned), Restore(returned));
        assert_eq!(lease.recover_fields(READY, Some(returned), External, Owned), Preserve);
        assert_eq!(lease.recover_fields(READY, Some(target), Owned, External),
                   Restore(Shell { bits, visible: false }));
        assert_eq!(lease.recover_fields(READY, Some(target), External, External), Preserve);

        // Drive a 2 s synthetic watchdog with a heartbeat at 1 s. Missing the
        // 15 s deadline changes the recovery inputs, never the lease identity.
        let mut requests = Vec::new();
        for tick in (2..=16).step_by(2) {
            let live = tick - 1 < 15;
            let ctx = Context { screen_ready: live, ..READY };
            if effective(ctx, plan, Some(target)) == Coexist {
                requests.push((tick, lease.recover(ctx, Some(target), false)));
            }
        }
        assert_eq!(requests, [(16, Restore(original))]);
        for ctx in [
            Context { guard_alive: false, ..READY },
            Context { screen_ready: false, ..READY },
        ] {
            assert_eq!(lease.recover(ctx, Some(target), false), Restore(original));
            assert_eq!(lease.recover(ctx, None, false), Pending);
            assert_eq!(lease.recover(ctx, Some(original), false), Clear);
        }
        for stale in [
            Context { explorer: 72, ..READY },
            Context { owner: 20, ..READY },
        ] {
            assert_eq!(lease.apply(stale, original, plan), None);
            assert_eq!(lease.recover(stale, Some(target), false), Pending);
            assert_eq!(lease.recover(stale, Some(original), false), Pending);
            assert_eq!(effective(stale, plan, Some(target)), Coexist);
        }
        println!("D01 I7 planner bits={bits} split=2 heartbeat=1s recovery=16s external=preserved stale=pending");
    }
}
