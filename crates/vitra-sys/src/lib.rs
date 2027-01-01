//! Safe single-threaded ownership of the native glass host.

use std::marker::PhantomData;
use std::mem::{forget, size_of};
use std::ptr::{self, NonNull};
use std::rc::Rc;

mod damage;
#[cfg(not(feature = "synthetic"))]
mod guard;
#[cfg(not(feature = "synthetic"))]
pub use guard::guard_entry;
mod desktop_store;
pub use desktop_store::{install_desktop_store, VgDesktopStore, VgPlacement};
#[path = "../../../abi/vitra_glass.rs"]
mod ffi;
mod grouping;
mod search;
mod preferences;
pub use preferences::{install_preferences, VG_DISPLAYS, VG_DISPLAY_LINKS, VG_ICONS, VG_LAUNCHER, VG_LAYOUT};
mod tray_policy;
pub use tray_policy::install_tray_preferences;
mod visibility;
pub use visibility::*;

// Only fixed-layout value types and protocol constants leave this crate.
pub use ffi::{
    VgCmd, VgEvent, VG_ABI_VERSION, VG_ALLOW, VG_APPLIED, VG_APPLY, VG_BUSY, VG_CLEAR, VG_CLOSED,
    VG_CLOSING, VG_DEMO, VG_DENIED, VG_DEVICE, VG_DISPLAY, VG_EXCLUSION, VG_EXPIRED, VG_FAILED,
    VG_FAULT, VG_FROST, VG_FULLSCREEN, VG_HIDDEN, VG_HIDE, VG_INHIBIT, VG_INTENT, VG_INVALID,
    VG_LIVE, VG_LOCKED, VG_MANUAL, VG_OK, VG_PAUSE, VG_PRESENTATION, VG_PREVIEW, VG_QUIESCED,
    VG_REDUCED, VG_REJECTED, VG_RESUME, VG_RETRY, VG_REVOKED, VG_SHUTDOWN, VG_SLEEP, VG_SOLID,
    VG_STALE, VG_STARTING, VG_STATE, VG_STOPPING, VG_SYNC, VG_TIMEOUT, VG_VERSION, VG_WANT_CLEAR,
    VG_WANT_FROST,
    VG_MATERIAL, VG_EDIT_PREVIEW, VG_EDIT_APPLY, VG_EDIT_CANCEL, VG_EDIT_UNDO,
    VG_EDIT_VISIBILITY, VgDockStyle,
    VG_DOCK_ACTIVE, VG_DOCK_ACTIVITY, VG_DOCK_CHANGED, VG_DOCK_EDIT, VG_DOCK_ITEMS, VG_DOCK_PINNED, VG_DOCK_UNDO,
    VG_DOCK_REPAIR, VgDockItem, VgDockPin, VgDockWindow,
};

/// Unique, thread-affine owner. Native events are polled on the creating thread.
///
/// ```compile_fail
/// fn must_be_send<T: Send>() {}
/// must_be_send::<vitra_sys::Host>();
/// ```
/// ```compile_fail
/// fn must_be_sync<T: Sync>() {}
/// must_be_sync::<vitra_sys::Host>();
/// ```
pub struct Host {
    raw: NonNull<ffi::VgHost>,
    owner: PhantomData<Rc<()>>,
}

fn check(code: i32) -> Result<(), i32> {
    match code {
        VG_OK => Ok(()),
        other => Err(other),
    }
}

/// Zero for the main profile and a stable per-monitor key for satellite Docks.
pub fn display_key() -> u64 {
    // SAFETY: reads only the immutable display selector for this process.
    unsafe { ffi::vg_display_key() }
}

pub fn prepare_displays() -> bool {
    // SAFETY: synchronous, value-only startup before spawning the native host.
    unsafe { ffi::vg_prepare_displays() >= 0 }
}

/// Returns false when a duplicate launch was redirected without opening a store.
pub fn claim_dock_instance() -> Result<bool, i32> {
    // SAFETY: no pointers cross the boundary. Native code owns the lifetime
    // of the per-session lease through host shutdown.
    match unsafe { ffi::vg_claim_dock_instance() } {
        1 => Ok(true),
        0 => Ok(false),
        _ => Err(VG_FAILED),
    }
}

/// Physical selectors and approved storage keys may differ after a rebind.
/// None suppresses all access. The bool enables the cross-process commit fence.
pub fn profile_scope() -> Option<(u64, bool)> {
    let mut key = 0;
    // SAFETY: writes one u64 synchronously and retains no pointer.
    let state = unsafe { ffi::vg_profile_scope(&mut key) };
    (state >= 0).then_some((key, state > 0))
}

/// Independent Win32 recovery prompt, before host or renderer creation.
pub fn confirm_recovery(dock: bool) -> bool {
    // SAFETY: a synchronous value-only call without pointers or a live host.
    unsafe { ffi::vg_confirm_recovery(dock.into()) == 1 }
}

impl Host {
    pub fn create() -> Result<Self, i32> {
        damage::register();
        let mut raw = ptr::null_mut();
        // SAFETY: the output slot is local, writable and initially null.
        check(unsafe { ffi::vg_create(VG_ABI_VERSION, &mut raw) })?;
        Ok(Self {
            raw: NonNull::new(raw).ok_or(VG_FAILED)?,
            owner: PhantomData,
        })
    }

    pub fn create_dock(items: &[VgDockItem]) -> Result<Self, i32> {
        Self::create_dock_with_pins(items, &[])
    }

    pub fn create_dock_with_pins(items: &[VgDockItem], pins: &[VgDockPin]) -> Result<Self, i32> {
        if pins.len() > VG_DOCK_ITEMS {
            return Err(VG_INVALID);
        }
        let scene = dock_scene(0, items, false)?;
        damage::register();
        grouping::register();
        search::register();
        tray_policy::register();
        let mut raw = ptr::null_mut();
        // SAFETY: native startup copies the bounded slices before spawning the UI thread.
        check(unsafe {
            if pins.is_empty() {
                ffi::vg_create_dock(VG_ABI_VERSION, &scene, &mut raw)
            } else {
                ffi::vg_create_dock_with_pins(
                    VG_ABI_VERSION, &scene, pins.as_ptr(), pins.len() as u32, &mut raw,
                )
            }
        })?;
        Ok(Self {
            raw: NonNull::new(raw).ok_or(VG_FAILED)?,
            owner: PhantomData,
        })
    }

    pub fn dock_pin(&mut self, app: u64) -> Result<VgDockPin, i32> {
        let mut pin = VgDockPin::default();
        // SAFETY: the native host writes one owned value to this fixed-size buffer.
        check(unsafe { ffi::vg_dock_pin(self.raw.as_ptr(), app, &mut pin) })?;
        if pin.app != app {
            return Err(VG_INVALID);
        }
        Ok(pin)
    }

    pub fn forget_pin(&mut self, app: u64) -> Result<(), i32> {
        // SAFETY: the controller owns the live host and passes only a slot ID.
        check(unsafe { ffi::vg_dock_forget_pin(self.raw.as_ptr(), app) })
    }

    pub fn archive_pin(&mut self, app: Option<u64>) -> Result<(), i32> {
        // SAFETY: the controller supplies an existing slot or zero to clear it.
        check(unsafe { ffi::vg_dock_archive_pin(self.raw.as_ptr(), app.unwrap_or(0)) })
    }

    pub fn restore_pin(&mut self, app: u64) -> Result<VgDockPin, i32> {
        let mut pin = VgDockPin::default();
        // SAFETY: the host copies one previously approved binding to our output.
        check(unsafe { ffi::vg_dock_restore_pin(self.raw.as_ptr(), app, &mut pin) })?;
        Ok(pin)
    }

    pub fn read_repair(&mut self, app: u64, undo: bool) -> Result<VgDockPin, i32> {
        let mut pin = VgDockPin::default();
        // SAFETY: the host copies one pending or archived approval into our buffer.
        check(unsafe { ffi::vg_dock_read_repair(self.raw.as_ptr(), app, u32::from(undo), &mut pin) })?;
        Ok(pin)
    }

    pub fn finish_repair(&mut self, app: u64, commit: bool) -> Result<(), i32> {
        // SAFETY: the native side retains ownership and validates the pending slot.
        check(unsafe { ffi::vg_dock_finish_repair(self.raw.as_ptr(), app, u32::from(commit)) })
    }

    pub fn dock_read(&mut self) -> Result<(u64, Vec<VgDockWindow>), i32> {
        let mut inventory = ffi::VgDockInventory {
            size: size_of::<ffi::VgDockInventory>() as u32,
            version: ffi::VG_DOCK_VERSION,
            count: 0,
            reserved: 0,
            revision: 0,
            windows: [VgDockWindow {
                app: 0,
                token: 0,
                active: 0,
                reserved: 0,
                label: [0; 64],
            }; ffi::VG_DOCK_WINDOWS],
        };
        // SAFETY: this output buffer is writable for the entire fixed-size inventory.
        check(unsafe { ffi::vg_dock_read(self.raw.as_ptr(), &mut inventory) })?;
        if inventory.size as usize != size_of::<ffi::VgDockInventory>()
            || inventory.version != ffi::VG_DOCK_VERSION
            || inventory.reserved != 0
        {
            return Err(VG_VERSION);
        }
        let windows = inventory.windows.get(..inventory.count as usize).ok_or(VG_INVALID)?;
        if windows.iter().any(|w| w.reserved != 0 || w.active > 1 || !w.label.contains(&0)) {
            return Err(VG_INVALID);
        }
        Ok((inventory.revision, windows.to_vec()))
    }

    pub fn dock_set(&mut self, revision: u64, items: &[VgDockItem], rollback: bool) -> Result<(), i32> {
        let scene = dock_scene(revision, items, rollback)?;
        // SAFETY: the scene has no pointers and the native host copies it synchronously.
        check(unsafe { ffi::vg_dock_set(self.raw.as_ptr(), &scene) })
    }

    pub fn material_defaults(&mut self, mut clear: VgCmd, mut frost: VgCmd) -> Result<(), i32> {
        clear.size = size_of::<VgCmd>() as u32;
        frost.size = clear.size;
        // SAFETY: both fixed-size commands are copied synchronously.
        check(unsafe { ffi::vg_material_defaults(self.raw.as_ptr(), &clear, &frost) })
    }

    pub fn material_read(&mut self, ticket: u64) -> Result<VgCmd, i32> {
        let mut cmd = VgCmd { size: size_of::<VgCmd>() as u32, ..VgCmd::default() };
        // SAFETY: exclusive access to an initialized, checked output buffer.
        check(unsafe { ffi::vg_material_read(self.raw.as_ptr(), ticket, &mut cmd) })?;
        Ok(cmd)
    }

    pub fn settings_read(&mut self, ticket: u64) -> Result<(VgCmd, VgDockStyle), i32> {
        let mut cmd = VgCmd { size: size_of::<VgCmd>() as u32, ..VgCmd::default() };
        let mut style = VgDockStyle::default();
        // SAFETY: the exclusive owner passes two initialized fixed-size outputs.
        check(unsafe { ffi::vg_settings_read(self.raw.as_ptr(), ticket, &mut cmd, &mut style) })?;
        Ok((cmd, style))
    }

    pub fn submit_settings(&mut self, mut cmd: VgCmd, style: Option<VgDockStyle>) -> Result<(), i32> {
        let Some(style) = style else { return self.submit(cmd) };
        cmd.size = size_of::<VgCmd>() as u32;
        // SAFETY: both value objects are copied in one queue operation.
        check(unsafe { ffi::vg_settings_submit(self.raw.as_ptr(), &cmd, &style) })
    }

    pub fn saved_style(&mut self, style: VgDockStyle) -> Result<(), i32> {
        // SAFETY: the host copies a validated, pointer-free style before returning.
        check(unsafe { ffi::vg_dock_style(self.raw.as_ptr(), &style) })
    }

    pub fn material_finish(&mut self, ticket: u64, success: bool) -> Result<(), i32> {
        // SAFETY: only an opaque ticket and a scalar cross the boundary.
        match unsafe { ffi::vg_material_finish(self.raw.as_ptr(), ticket, success.into()) } {
            VG_EXPIRED => Ok(()), // Native revocation already closed this editor.
            result => check(result),
        }
    }

    /// Success indicates acceptance. Terminal results arrive through poll.
    pub fn submit(&mut self, mut cmd: VgCmd) -> Result<(), i32> {
        cmd.size = size_of::<VgCmd>() as u32;
        // SAFETY: the native queue copies cmd before returning. No pointers are retained.
        check(unsafe { ffi::vg_submit(self.raw.as_ptr(), &cmd) })
    }

    pub fn poll(&mut self, timeout_ms: u32) -> Result<Option<VgEvent>, i32> {
        let mut event = VgEvent {
            size: size_of::<VgEvent>() as u32,
            ..VgEvent::default()
        };
        // SAFETY: exclusive host access and a correctly sized, initialized output buffer.
        match unsafe { ffi::vg_poll(self.raw.as_ptr(), timeout_ms, &mut event) } {
            VG_OK if event.size as usize == size_of::<VgEvent>() => Ok(Some(event)),
            VG_OK => Err(VG_VERSION),
            VG_TIMEOUT => Ok(None),
            code => Err(code),
        }
    }

    fn release(&mut self, timeout_ms: u32) -> Result<(), i32> {
        let mut raw = self.raw.as_ptr();
        // SAFETY: stop must confirm that both native threads have exited before destruction.
        check(unsafe { ffi::vg_stop(raw, timeout_ms) })?;
        // SAFETY: this is the sole owner and stop succeeded. Failure retains ownership.
        check(unsafe { ffi::vg_destroy(&mut raw) })?;
        debug_assert!(raw.is_null());
        Ok(())
    }

    /// On timeout retain the owner for another stop attempt or diagnostic polling.
    pub fn close(mut self, timeout_ms: u32) -> Result<(), (Self, i32)> {
        match self.release(timeout_ms) {
            Ok(()) => {
                forget(self); // Already destroyed. Do not run Drop on the former address.
                Ok(())
            }
            Err(code) => Err((self, code)),
        }
    }
}

fn dock_scene(revision: u64, items: &[VgDockItem], rollback: bool) -> Result<ffi::VgDockScene, i32> {
    if items.is_empty() || items.len() > VG_DOCK_ITEMS || items.iter().any(|i| !i.label.contains(&0)) {
        return Err(VG_INVALID);
    }
    let mut scene = ffi::VgDockScene {
        size: size_of::<ffi::VgDockScene>() as u32,
        version: ffi::VG_DOCK_VERSION,
        count: items.len() as u32,
        reserved: if rollback { ffi::VG_DOCK_ROLLBACK } else { 0 },
        revision,
        items: [VgDockItem { app: 0, flags: 0, count: 0, label: [0; 64], cycle_token: 0 }; VG_DOCK_ITEMS],
    };
    scene.items[..items.len()].copy_from_slice(items);
    Ok(scene)
}

impl Drop for Host {
    fn drop(&mut self) {
        // Keep a timed-out native host allocated rather than freeing live thread state.
        let _ = self.release(1_000);
    }
}

/// Shortcut arguments may contain private data. Keep the protected payload
/// specific to the Dock and this Windows user, including in the backup.
pub mod dock_storage {
    use std::{ffi::c_void, io, ptr};

    #[repr(C)]
    struct Blob {
        len: u32,
        data: *mut u8,
    }

    #[link(name = "crypt32")]
    unsafe extern "system" {
        fn CryptProtectData(
            input: *const Blob, description: *const u16, entropy: *const Blob,
            reserved: *mut c_void, prompt: *mut c_void, flags: u32, output: *mut Blob,
        ) -> i32;
        fn CryptUnprotectData(
            input: *const Blob, description: *mut *mut u16, entropy: *const Blob,
            reserved: *mut c_void, prompt: *mut c_void, flags: u32, output: *mut Blob,
        ) -> i32;
    }

    #[link(name = "kernel32")]
    unsafe extern "system" {
        fn LocalFree(memory: *mut c_void) -> *mut c_void;
    }

    pub fn protect(data: &[u8]) -> io::Result<Vec<u8>> {
        transform(data, false)
    }

    pub fn unprotect(data: &[u8]) -> io::Result<Vec<u8>> {
        transform(data, true)
    }

    fn transform(data: &[u8], decrypt: bool) -> io::Result<Vec<u8>> {
        const UI_FORBIDDEN: u32 = 1;
        const PURPOSE: &[u8] = b"Vitra:Dock:2";
        if data.is_empty() || data.len() > u32::MAX as usize {
            return Err(io::ErrorKind::InvalidData.into());
        }
        let input = Blob { len: data.len() as u32, data: data.as_ptr().cast_mut() };
        let entropy = Blob { len: PURPOSE.len() as u32, data: PURPOSE.as_ptr().cast_mut() };
        let mut output = Blob { len: 0, data: ptr::null_mut() };
        // SAFETY: the API only reads the two input slices during the call.
        // No description, UI callback or reserved storage is supplied.
        let ok = unsafe {
            if decrypt {
                CryptUnprotectData(&input, ptr::null_mut(), &entropy, ptr::null_mut(),
                    ptr::null_mut(), UI_FORBIDDEN, &mut output)
            } else {
                CryptProtectData(&input, ptr::null(), &entropy, ptr::null_mut(),
                    ptr::null_mut(), UI_FORBIDDEN, &mut output)
            }
        };
        if ok == 0 {
            return Err(io::Error::last_os_error());
        }
        if output.data.is_null() {
            return Err(io::ErrorKind::InvalidData.into());
        }
        // SAFETY: DPAPI allocated this many bytes on success. Clear any
        // plaintext in its buffer and release that allocation exactly once.
        unsafe {
            let bytes = std::slice::from_raw_parts_mut(output.data, output.len as usize);
            let copy = bytes.to_vec();
            if decrypt {
                for byte in bytes {
                    ptr::write_volatile(byte, 0);
                }
            }
            LocalFree(output.data.cast());
            Ok(copy)
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::{Duration, Instant};

    #[test]
    fn real_host_starts_solid_and_stops_without_capture() {
        let mut host = Host::create().expect("create native host");
        let initial = host.poll(5_000).unwrap().expect("initial state");
        assert_eq!((initial.kind, initial.state, initial.seq), (VG_STATE, VG_SOLID, 0));
        let cmd = VgCmd {
            op: VG_SYNC,
            seq: 1,
            epoch: initial.epoch,
            flags: VG_PAUSE,
            edge: 1.0,
            ..VgCmd::default()
        };
        host.submit(cmd).expect("submit pure solid state");
        let end = Instant::now() + Duration::from_secs(5);
        loop {
            assert!(Instant::now() < end, "missing terminal receipt");
            if let Some(event) = host.poll(100).unwrap() {
                assert_ne!(event.state, VG_LIVE);
                if event.seq == cmd.seq {
                    assert_eq!(event.kind, VG_QUIESCED);
                    break;
                }
            }
        }
        let stopped = match host.close(0) {
            Ok(()) => return,
            Err((owner, VG_TIMEOUT)) => owner,
            Err((_, code)) => panic!("stop failed: {code}"),
        };
        assert!(stopped.close(5_000).is_ok());
    }
}
