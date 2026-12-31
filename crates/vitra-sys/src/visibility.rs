//! See abi/vitra_visibility.h. Only values cross this boundary.
use super::{check, ffi::VgHost, Host, VG_EXPIRED};

pub const DOCK_FLOAT: u32 = 0;
pub const DOCK_AUTO: u32 = 1;
pub const DOCK_AVOID: u32 = 2;
pub const DOCK_MODE: u32 = 3;
pub const DOCK_NEAR: u32 = 4;
pub const DOCK_MAXIMIZED: u32 = 8;
pub const DOCK_BLOCKED: u32 = 16;

extern "C" {
    fn vg_dock_visibility_init(host: *mut VgHost, mode: u32) -> i32;
    fn vg_dock_activity(host: *mut VgHost) -> u32;
    fn vg_dock_visibility_reply(host: *mut VgHost, sample: u32, retract: u32, error: u32) -> i32;
}

impl Host {
    pub fn init_visibility(&mut self, mode: u32) -> Result<(), i32> {
        // SAFETY: self owns the live host. The native side validates the mode.
        check(unsafe { vg_dock_visibility_init(self.raw.as_ptr(), mode) })
    }

    pub fn dock_activity(&self) -> u32 {
        // SAFETY: the operation reads one atomic value from the owned host.
        unsafe { vg_dock_activity(self.raw.as_ptr()) }
    }

    pub fn reply_visibility(&mut self, sample: u32, retract: bool, error: bool) -> Result<(), i32> {
        // SAFETY: the call only copies integers. A changed sample invalidates this reply.
        let code = unsafe {
            vg_dock_visibility_reply(self.raw.as_ptr(), sample, retract.into(), error.into())
        };
        if code == VG_EXPIRED { Ok(()) } else { check(code) }
    }
}
