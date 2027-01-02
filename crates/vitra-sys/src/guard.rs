//! Value-only policy bridge. Window identity and durable readback are checked
//! by the Windows owner before committing a plan.
use vitra_core::taskbar::{target, Mode, Shell};

type Plan = extern "C" fn(u32, u32, u32) -> i32;
unsafe extern "C" {
    // A synthetic build cannot resolve its entry point against the shipping host.
    #[cfg_attr(feature = "synthetic", link_name = "vg_fixture_guard_entry")]
    fn vg_guard_entry(plan: Plan) -> i32;
}

extern "C" fn plan(mode: u32, flags: u32, visible: u32) -> i32 {
    if flags > 3 || visible > 1 { return -1; }
    let requested = match mode {
        2 => Mode::Fusion,
        3 => Mode::Immersive,
        _ => return -1,
    };
    let original = Shell { bits: flags as u8, visible: visible != 0 };
    let Some(target) = target(requested, original) else { return -1 };
    i32::from(target.bits) | if target.visible { 4 } else { 0 }
}

pub fn guard_entry() -> Option<bool> {
    // SAFETY: static, non-panicking function pointer. No owned values cross
    // this boundary and the host does not take input from a Rust pointer.
    match unsafe { vg_guard_entry(plan) } {
        -1 => None,
        code => Some(code == 0),
    }
}

#[test]
fn desired_shell_flags_preserve_non_owned_bits() {
    for bits in 0..=3 {
        assert_eq!(plan(3, bits, 1), (bits | 1) as i32);
        assert_eq!(plan(2, bits, 1), (bits | 5) as i32);
        assert_eq!(plan(2, bits, 0), -1);
    }
    assert_eq!(plan(3, 4, 0), -1);
}
