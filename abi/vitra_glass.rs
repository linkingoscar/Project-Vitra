//! Windows x64 ABI. Keep the numeric values in sync with vitra_glass.h.

use core::mem::{align_of, offset_of, size_of};

pub const VG_ABI_VERSION: u32 = 0x0001_0000;

pub const VG_SYNC: u32 = 1;
pub const VG_PREVIEW: u32 = 2;
pub const VG_APPLY: u32 = 3;
pub const VG_RETRY: u32 = 4;
pub const VG_INHIBIT: u32 = 5;

pub const VG_ALLOW: u32 = 1;
pub const VG_PAUSE: u32 = 2;
pub const VG_DEMO: u32 = 4;
pub const VG_HIDE: u32 = 8;
pub const VG_REDUCED: u32 = 16;
pub const VG_RESUME: u32 = 32;

pub const VG_CLEAR: u32 = 0;
pub const VG_FROST: u32 = 1;

pub const VG_STATE: u32 = 1;
pub const VG_APPLIED: u32 = 2;
pub const VG_REJECTED: u32 = 3;
pub const VG_QUIESCED: u32 = 4;
pub const VG_FAULT: u32 = 5;
pub const VG_INTENT: u32 = 6;
pub const VG_CLOSED: u32 = 7;

pub const VG_SOLID: u32 = 0;
pub const VG_STARTING: u32 = 1;
pub const VG_LIVE: u32 = 2;
pub const VG_STOPPING: u32 = 3;
pub const VG_HIDDEN: u32 = 4;

pub const VG_MANUAL: u32 = 1;
pub const VG_FULLSCREEN: u32 = 2;
pub const VG_LOCKED: u32 = 4;
pub const VG_SLEEP: u32 = 8;
pub const VG_DISPLAY: u32 = 16;
pub const VG_PRESENTATION: u32 = 32;

pub const VG_WANT_CLEAR: u32 = 1;
pub const VG_WANT_FROST: u32 = 2;
pub const VG_DENIED: u32 = 3;
pub const VG_DEVICE: u32 = 4;
pub const VG_EXCLUSION: u32 = 5;
pub const VG_REVOKED: u32 = 6;
pub const VG_STALE: u32 = 7;
pub const VG_SHUTDOWN: u32 = 8;

pub const VG_OK: i32 = 0;
pub const VG_TIMEOUT: i32 = 1;
pub const VG_INVALID: i32 = -1;
pub const VG_VERSION: i32 = -2;
pub const VG_EXPIRED: i32 = -3;
pub const VG_BUSY: i32 = -4;
pub const VG_CLOSING: i32 = -5;
pub const VG_FAILED: i32 = -6;

#[repr(C)]
pub struct VgHost {
    _private: [u8; 0],
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VgCmd {
    pub size: u32,
    pub op: u32,
    pub seq: u64,
    pub epoch: u64,
    pub flags: u32,
    pub preset: u32,
    pub transparency: f32,
    pub blur: f32,
    pub refraction: f32,
    pub highlight: f32,
    pub dispersion: f32,
    pub radius: f32,
    pub edge: f32,
    pub shadow: f32,
    pub tint_rgb: u32,
    pub reserved: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, Default)]
pub struct VgEvent {
    pub size: u32,
    pub kind: u32,
    pub seq: u64,
    pub epoch: u64,
    pub hr: i32,
    pub state: u32,
    pub blockers: u32,
    pub reason: u32,
}

unsafe extern "C" {
    pub fn vg_create(abi: u32, out: *mut *mut VgHost) -> i32;
    pub fn vg_submit(h: *mut VgHost, cmd: *const VgCmd) -> i32;
    pub fn vg_poll(h: *mut VgHost, timeout_ms: u32, out: *mut VgEvent) -> i32;
    pub fn vg_stop(h: *mut VgHost, timeout_ms: u32) -> i32;
    pub fn vg_destroy(h: *mut *mut VgHost) -> i32;
}

const _: () = {
    assert!(VG_ABI_VERSION == 0x0001_0000);
    assert!(size_of::<VgCmd>() == 72);
    assert!(align_of::<VgCmd>() == 8);
    assert!(offset_of!(VgCmd, size) == 0);
    assert!(offset_of!(VgCmd, op) == 4);
    assert!(offset_of!(VgCmd, seq) == 8);
    assert!(offset_of!(VgCmd, epoch) == 16);
    assert!(offset_of!(VgCmd, flags) == 24);
    assert!(offset_of!(VgCmd, preset) == 28);
    assert!(offset_of!(VgCmd, transparency) == 32);
    assert!(offset_of!(VgCmd, blur) == 36);
    assert!(offset_of!(VgCmd, refraction) == 40);
    assert!(offset_of!(VgCmd, highlight) == 44);
    assert!(offset_of!(VgCmd, dispersion) == 48);
    assert!(offset_of!(VgCmd, radius) == 52);
    assert!(offset_of!(VgCmd, edge) == 56);
    assert!(offset_of!(VgCmd, shadow) == 60);
    assert!(offset_of!(VgCmd, tint_rgb) == 64);
    assert!(offset_of!(VgCmd, reserved) == 68);

    assert!(size_of::<VgEvent>() == 40);
    assert!(align_of::<VgEvent>() == 8);
    assert!(offset_of!(VgEvent, size) == 0);
    assert!(offset_of!(VgEvent, kind) == 4);
    assert!(offset_of!(VgEvent, seq) == 8);
    assert!(offset_of!(VgEvent, epoch) == 16);
    assert!(offset_of!(VgEvent, hr) == 24);
    assert!(offset_of!(VgEvent, state) == 28);
    assert!(offset_of!(VgEvent, blockers) == 32);
    assert!(offset_of!(VgEvent, reason) == 36);
};
