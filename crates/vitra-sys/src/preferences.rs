//! Synchronous comparison and replacement of fixed-size or bounded native profiles.
use std::sync::OnceLock;

pub const VG_LAUNCHER: u32 = 1;
pub const VG_DISPLAYS: u32 = 2;
pub const VG_ICONS: u32 = 3;
pub const VG_DISPLAY_LINKS: u32 = 4;
pub const VG_LAYOUT: u32 = 5;
const LIMIT: u32 = 96 * 1024;
type Replace = fn(u32, &[u8], &[u8]) -> bool;
static REPLACE: OnceLock<Replace> = OnceLock::new();

unsafe extern "C" {
    fn vg_register_preferences(
        callback: unsafe extern "C" fn(u32, *const u8, u32, *const u8, u32) -> i32,
    );
}

pub fn install_preferences(callback: Replace) {
    let _ = REPLACE.set(callback);
    // SAFETY: registration and the callback live for this process.
    unsafe { vg_register_preferences(replace) }
}

unsafe extern "C" fn replace(
    kind: u32, before: *const u8, before_len: u32, after: *const u8, after_len: u32,
) -> i32 {
    let Some(store) = REPLACE.get() else { return 0; };
    if !matches!(kind, VG_DISPLAYS | VG_LAUNCHER | VG_ICONS | VG_DISPLAY_LINKS | VG_LAYOUT)
        || before_len > LIMIT || after_len > LIMIT
        || (before_len > 0 && before.is_null()) || (after_len > 0 && after.is_null())
    {
        return 0;
    }
    // SAFETY: the synchronous caller owns both byte ranges for this call.
    // Empty std::span values may have null data, which from_raw_parts disallows.
    let old = if before_len == 0 { &[] } else {
        unsafe { std::slice::from_raw_parts(before, before_len as usize) }
    };
    let new = if after_len == 0 { &[] } else {
        unsafe { std::slice::from_raw_parts(after, after_len as usize) }
    };
    std::panic::catch_unwind(|| i32::from(store(kind, old, new))).unwrap_or(0)
}
