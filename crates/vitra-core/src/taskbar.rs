//! D01 plans for one system taskbar. No settings, window or process access.
//! The host owns serialization, the independent guard and all fresh reads.

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Mode {
    Coexist,
    Fusion,
    Immersive,
}

/// A preference never proves that a taskbar change has taken effect.
pub fn preference(new_user: bool, saved: Option<Mode>) -> Mode {
    saved.unwrap_or(if new_user { Mode::Immersive } else { Mode::Coexist })
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Shell {
    /// Full appbar state (0..=3). Only the low auto-hide bit may be set.
    pub bits: u8,
    /// Window visibility is independent of the Shell auto-hide preference.
    pub visible: bool,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Context {
    /// Nonzero lease generation. The guard retains it if the owner dies.
    pub owner: u64,
    /// Validated Explorer generation. Zero if identity cannot be established.
    pub explorer: u64,
    pub guard_alive: bool,
    pub screen_ready: bool,
    /// The requested feature and the emergency return path are supported.
    pub verified: bool,
}

impl Context {
    fn ready(self) -> bool {
        self.guard_alive && self.screen_ready && self.verified
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Lease {
    pub owner: u64,
    pub explorer: u64,
    pub original: Shell,
    pub target: Shell,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Recovery {
    /// No write. Keep the recovery record for a fresh, attributable read.
    Pending,
    /// Relinquish the old intent. Never replay it over an external edit.
    Preserve,
    /// Compare again before writing. Keep the record through readback.
    Restore(Shell),
    /// Observed the original state in this generation. Retire its record.
    Clear,
}

impl Lease {
    /// Start only after settling any previous lease. An unchanged taskbar
    /// needs no journal, and Fusion never unhides a preexisting hidden bar.
    pub fn prepare(mode: Mode, ctx: Context, current: Shell) -> Option<Self> {
        if !ctx.ready() {
            return None;
        }
        Self::snapshot(mode, ctx, current)
    }

    fn snapshot(mode: Mode, ctx: Context, current: Shell) -> Option<Self> {
        if ctx.owner == 0 || ctx.explorer == 0 || current.bits > 3 {
            return None;
        }
        let visible = match mode {
            Mode::Fusion if current.visible => true,
            Mode::Immersive => false,
            _ => return None,
        };
        let target = Shell { bits: current.bits | 1, visible };
        (current != target).then_some(Self {
            owner: ctx.owner,
            explorer: ctx.explorer,
            original: current,
            target,
        })
    }

    fn mode(self) -> Mode {
        if self.target.visible { Mode::Fusion } else { Mode::Immersive }
    }

    /// Recheck gates, observed state and the *read-back* durable record.
    /// A one-byte backup alone cannot attest visibility or ownership.
    pub fn apply(self, ctx: Context, current: Shell, saved: Option<Self>) -> Option<Shell> {
        (saved == Some(self) && Self::prepare(self.mode(), ctx, current) == Some(self))
            .then_some(self.target)
    }

    /// Only a confirmed write in the same live generation can be committed.
    pub fn committed(self, ctx: Context, actual: Option<Shell>) -> bool {
        actual == Some(self.target) && Self::prepare(self.mode(), ctx, self.original) == Some(self)
    }

    /// Exit, guard loss, owner crash and failed apply share this path.
    /// Losing eligibility blocks new changes but must not block restoration.
    pub fn recover(self, ctx: Context, actual: Option<Shell>, user_changed: bool) -> Recovery {
        let Some(current) = actual else { return Recovery::Pending };
        if current.bits > 3 || Self::snapshot(self.mode(), ctx, self.original) != Some(self) {
            return Recovery::Pending;
        }
        if user_changed {
            return Recovery::Preserve;
        }
        if current == self.original {
            return Recovery::Clear;
        }
        if current == self.target {
            return Recovery::Restore(self.original);
        }
        // A split write can change the bit and window at different times.
        // Do not clear the record or guess who owns the remaining change.
        if (current.bits == self.original.bits || current.bits == self.target.bits)
            && (current.visible == self.original.visible || current.visible == self.target.visible)
        {
            Recovery::Pending
        } else {
            Recovery::Preserve
        }
    }
}

/// Startup and any unconfirmed transition remain in coexistence.
pub fn effective(ctx: Context, active: Option<Lease>, actual: Option<Shell>) -> Mode {
    active.filter(|lease| lease.committed(ctx, actual)).map_or(Mode::Coexist, Lease::mode)
}

#[cfg(test)]
mod tests {
    use super::*;
    use Mode::{Coexist, Fusion, Immersive};
    use Recovery::{Clear, Pending, Preserve, Restore};

    const READY: Context = Context {
        owner: 17,
        explorer: 42,
        guard_alive: true,
        screen_ready: true,
        verified: true,
    };
    const ORIGINAL: Shell = Shell { bits: 2, visible: true };

    #[test]
    fn first_run_prefers_immersion_but_starts_in_coexistence() {
        assert_eq!(preference(false, None), Coexist);
        for saved in [Coexist, Fusion, Immersive] {
            assert_eq!(preference(false, Some(saved)), saved);
            assert_eq!(preference(true, Some(saved)), saved);
        }
        let mode = preference(true, None);
        assert_eq!(mode, Immersive);
        assert_eq!(effective(READY, None, Some(ORIGINAL)), Coexist);
        let lease = Lease::prepare(mode, READY, ORIGINAL).unwrap();
        assert_eq!(effective(READY, Some(lease), None), Coexist);
        assert_eq!(effective(READY, Some(lease), Some(ORIGINAL)), Coexist);
        assert_eq!(effective(READY, Some(lease), Some(lease.target)), Immersive);
    }

    #[test]
    fn only_owned_changes_are_planned_and_round_trip_every_shell_bit() {
        for bits in 0..=3 {
            for visible in [true, false] {
                let original = Shell { bits, visible };
                assert_eq!(Lease::prepare(Coexist, READY, original), None);
                for mode in [Fusion, Immersive] {
                    let plan = Lease::prepare(mode, READY, original);
                    let target = Shell { bits: bits | 1, visible: mode == Fusion };
                    if original == target || (mode == Fusion && !visible) {
                        assert_eq!(plan, None);
                        continue;
                    }
                    let lease = plan.unwrap();
                    assert_eq!(lease.apply(READY, original, plan), Some(target));
                    assert_eq!(effective(READY, plan, Some(target)), mode);
                    assert_eq!(lease.recover(READY, Some(target), false), Restore(original));
                    assert_eq!(lease.recover(READY, Some(original), false), Clear);
                }
            }
        }
    }

    #[test]
    fn durable_snapshot_and_fresh_reads_must_match() {
        let lease = Lease::prepare(Immersive, READY, ORIGINAL).unwrap();
        let invalid = Shell { bits: 4, ..ORIGINAL };
        assert_eq!(Lease::prepare(Immersive, READY, invalid), None);
        assert_eq!(lease.apply(READY, ORIGINAL, None), None);
        assert_eq!(lease.apply(READY, lease.target, Some(lease)), None);
        let stale = Lease { owner: 16, ..lease };
        assert_eq!(lease.apply(READY, ORIGINAL, Some(stale)), None);
        let corrupt = Lease { target: invalid, ..lease };
        assert_eq!(corrupt.apply(READY, ORIGINAL, Some(corrupt)), None);
        assert!(!corrupt.committed(READY, Some(invalid)));
        assert_eq!(corrupt.recover(READY, Some(ORIGINAL), false), Pending);
        assert_eq!(lease.recover(READY, Some(invalid), false), Pending);
    }

    #[test]
    fn lost_readiness_allows_only_restore_in_the_same_generation() {
        let lease = Lease::prepare(Immersive, READY, ORIGINAL).unwrap();
        let actual = Some(lease.target);
        for ctx in [
            Context { guard_alive: false, ..READY },
            Context { screen_ready: false, ..READY },
            Context { verified: false, ..READY },
        ] {
            assert_eq!(Lease::prepare(Immersive, ctx, ORIGINAL), None);
            assert_eq!(lease.apply(ctx, ORIGINAL, Some(lease)), None);
            assert_eq!(effective(ctx, Some(lease), actual), Coexist);
            assert_eq!(lease.recover(ctx, actual, false), Restore(ORIGINAL));
        }
        for ctx in [
            Context { owner: 0, ..READY },
            Context { explorer: 0, ..READY },
            Context { owner: 18, ..READY },
            Context { explorer: 43, ..READY },
        ] {
            assert_eq!(lease.apply(ctx, ORIGINAL, Some(lease)), None);
            assert!(!lease.committed(ctx, actual));
            assert_eq!(lease.recover(ctx, actual, false), Pending);
            assert_eq!(lease.recover(ctx, Some(ORIGINAL), false), Pending);
        }
    }

    #[test]
    fn preserve_external_edits_and_retain_uncertain_journals() {
        let lease = Lease::prepare(Immersive, READY, ORIGINAL).unwrap();
        let external = Shell { bits: 1, visible: false };
        assert_eq!(lease.recover(READY, Some(external), false), Preserve);
        assert_eq!(lease.recover(READY, Some(lease.target), true), Preserve);
        for actual in [
            None,
            Some(Shell { visible: false, ..ORIGINAL }),
            Some(Shell { bits: 3, ..ORIGINAL }),
        ] {
            assert!(!lease.committed(READY, actual));
            assert_eq!(lease.recover(READY, actual, false), Pending);
        }
        // Requesting a restore never by itself confirms that a write worked.
        assert_eq!(lease.recover(READY, Some(lease.target), false), Restore(ORIGINAL));
        assert_eq!(lease.recover(READY, None, false), Pending);
        assert_eq!(lease.recover(READY, Some(ORIGINAL), false), Clear);
    }
}
