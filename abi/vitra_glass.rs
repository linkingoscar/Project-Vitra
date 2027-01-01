//! Windows x64 ABI. Keep the numeric values in sync with vitra_glass.h.

use core::mem::{align_of, offset_of, size_of};

pub const VG_ABI_VERSION: u32 = 0x0003_0000;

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
pub const VG_DOCK_CHANGED: u32 = 8;
pub const VG_DOCK_EDIT: u32 = 9;
pub const VG_DOCK_ACTIVITY: u32 = 10;
pub const VG_MATERIAL: u32 = 11;
pub const VG_EDIT_PREVIEW: u32 = 1;
pub const VG_EDIT_APPLY: u32 = 2;
pub const VG_EDIT_CANCEL: u32 = 3;
pub const VG_EDIT_UNDO: u32 = 4;
pub const VG_EDIT_VISIBILITY: u32 = 5;

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct VgDockStyle {
    pub alignment: u32,
    pub icon_dip: u32,
    pub spacing: u32,
    pub margin: u32,
    pub intensity: u32,
    pub visibility: u32,
    pub theme: u32,
    pub edge: u32,
    pub window_behavior: u32,
}
const _: () = assert!(std::mem::size_of::<VgDockStyle>() == 36);
const _: () = assert!(std::mem::offset_of!(VgDockStyle, theme) == 24);
const _: () = assert!(std::mem::offset_of!(VgDockStyle, edge) == 28);
const _: () = assert!(std::mem::offset_of!(VgDockStyle, window_behavior) == 32);

pub const VG_DOCK_VERSION: u32 = 0x0003_0000;
pub const VG_DOCK_ROLLBACK: u32 = 1;
pub const VG_DOCK_UNDO: u32 = 0x400;
pub const VG_DOCK_REPAIR: u32 = 0x500;
pub const VG_DOCK_PINNED: u32 = 1;
pub const VG_DOCK_ACTIVE: u32 = 2;
pub const VG_DOCK_ITEMS: usize = 40;
pub const VG_DOCK_WINDOWS: usize = 128;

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

#[repr(C)]
#[derive(Clone, PartialEq, Eq)]
pub struct VgDockPin {
    pub app: u64,
    pub label: [u16; 64],
    pub source: [u16; 1024],
    pub target: [u16; 1024],
    pub args: [u16; 2048],
    pub workdir: [u16; 1024],
    pub model: [u16; 132],
}

impl Default for VgDockPin {
    fn default() -> Self {
        Self {
            app: 0, label: [0; 64], source: [0; 1024], target: [0; 1024],
            args: [0; 2048], workdir: [0; 1024], model: [0; 132],
        }
    }
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct VgDockWindow {
    pub app: u64,
    pub token: u64,
    pub active: u32,
    pub reserved: u32,
    pub label: [u16; 64],
}

#[repr(C)]
pub struct VgDockInventory {
    pub size: u32,
    pub version: u32,
    pub count: u32,
    pub reserved: u32,
    pub revision: u64,
    pub windows: [VgDockWindow; VG_DOCK_WINDOWS],
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct VgDockItem {
    pub app: u64,
    pub flags: u32,
    pub count: u32,
    pub label: [u16; 64],
    pub cycle_token: u64,
}

#[repr(C)]
pub struct VgDockScene {
    pub size: u32,
    pub version: u32,
    pub count: u32,
    pub reserved: u32,
    pub revision: u64,
    pub items: [VgDockItem; VG_DOCK_ITEMS],
}

unsafe extern "C" {
    pub fn vg_confirm_recovery(dock: u32) -> u32;
    pub fn vg_display_key() -> u64;
    pub fn vg_prepare_displays() -> i32;
    pub fn vg_claim_dock_instance() -> i32;
    pub fn vg_profile_scope(key: *mut u64) -> i32;
    pub fn vg_create(abi: u32, out: *mut *mut VgHost) -> i32;
    pub fn vg_create_dock(abi: u32, initial: *const VgDockScene, out: *mut *mut VgHost) -> i32;
    pub fn vg_create_dock_with_pins(
        abi: u32, initial: *const VgDockScene, pins: *const VgDockPin,
        count: u32, out: *mut *mut VgHost,
    ) -> i32;
    pub fn vg_dock_pin(h: *mut VgHost, app: u64, out: *mut VgDockPin) -> i32;
    pub fn vg_dock_forget_pin(h: *mut VgHost, app: u64) -> i32;
    pub fn vg_dock_archive_pin(h: *mut VgHost, app: u64) -> i32;
    pub fn vg_dock_restore_pin(h: *mut VgHost, app: u64, out: *mut VgDockPin) -> i32;
    pub fn vg_dock_read_repair(h: *mut VgHost, app: u64, undo: u32, out: *mut VgDockPin) -> i32;
    pub fn vg_dock_finish_repair(h: *mut VgHost, app: u64, commit: u32) -> i32;
    pub fn vg_dock_read(h: *mut VgHost, out: *mut VgDockInventory) -> i32;
    pub fn vg_dock_set(h: *mut VgHost, scene: *const VgDockScene) -> i32;
    pub fn vg_submit(h: *mut VgHost, cmd: *const VgCmd) -> i32;
    pub fn vg_material_defaults(h: *mut VgHost, clear: *const VgCmd, frost: *const VgCmd) -> i32;
    pub fn vg_material_read(h: *mut VgHost, ticket: u64, out: *mut VgCmd) -> i32;
    pub fn vg_material_finish(h: *mut VgHost, ticket: u64, success: u32) -> i32;
    pub fn vg_settings_read(h: *mut VgHost, ticket: u64, out: *mut VgCmd, style: *mut VgDockStyle) -> i32;
    pub fn vg_settings_submit(h: *mut VgHost, cmd: *const VgCmd, style: *const VgDockStyle) -> i32;
    pub fn vg_dock_style(h: *mut VgHost, saved: *const VgDockStyle) -> i32;
    pub fn vg_poll(h: *mut VgHost, timeout_ms: u32, out: *mut VgEvent) -> i32;
    pub fn vg_stop(h: *mut VgHost, timeout_ms: u32) -> i32;
    pub fn vg_destroy(h: *mut *mut VgHost) -> i32;
}

const _: () = {
    assert!(VG_ABI_VERSION == 0x0003_0000);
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
    assert!(size_of::<VgDockPin>() == 10640);
    assert!(offset_of!(VgDockPin, label) == 8);
    assert!(offset_of!(VgDockPin, source) == 136);
    assert!(offset_of!(VgDockPin, target) == 2184);
    assert!(offset_of!(VgDockPin, args) == 4232);
    assert!(offset_of!(VgDockPin, workdir) == 8328);
    assert!(offset_of!(VgDockPin, model) == 10376);
    assert!(size_of::<VgDockWindow>() == 152);
    assert!(offset_of!(VgDockWindow, label) == 24);
    assert!(size_of::<VgDockInventory>() == 19480);
    assert!(offset_of!(VgDockInventory, windows) == 24);
    assert!(size_of::<VgDockItem>() == 152);
    assert!(offset_of!(VgDockItem, label) == 16);
    assert!(offset_of!(VgDockItem, cycle_token) == 144);
    assert!(size_of::<VgDockScene>() == 6104);
    assert!(offset_of!(VgDockScene, items) == 24);
};
