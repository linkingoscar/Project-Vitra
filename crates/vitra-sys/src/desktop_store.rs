//! Process-lifetime bridge for abi/vitra_desktop_store.h.
use std::mem::size_of;
use std::sync::OnceLock;

#[repr(C)]
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct VgPlacement {
    pub id: u64,
    pub screen: u64,
    pub x: f32,
    pub y: f32,
    pub width: f32,
    pub height: f32,
    pub kind: u32,
    pub style: u32,
    pub locked: u32,
    pub visible: u32,
}

#[repr(C)]
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct VgDesktopStore {
    pub revision: u64,
    pub count: u32,
    pub mode: u32,
    pub fresh: u32,
    pub safe: u32,
    pub items: [VgPlacement; 64],
}

impl Default for VgDesktopStore {
    fn default() -> Self {
        Self {
            revision: 0, count: 0, mode: 0, fresh: 0, safe: 0,
            items: [VgPlacement::default(); 64],
        }
    }
}

const _: () = assert!(size_of::<VgPlacement>() == 48 && size_of::<VgDesktopStore>() == 3096);
type Store = fn(bool, &mut VgDesktopStore) -> i32;
static STORE: OnceLock<Store> = OnceLock::new();

unsafe extern "C" {
    fn vg_register_desktop_store(
        callback: unsafe extern "C" fn(u32, *mut VgDesktopStore, u32) -> i32,
    );
}

pub fn install_desktop_store(store: Store) {
    let _ = STORE.set(store);
    // SAFETY: the function and the store both live through process shutdown.
    unsafe { vg_register_desktop_store(transact) };
}

unsafe extern "C" fn transact(write: u32, ptr: *mut VgDesktopStore, size: u32) -> i32 {
    let Some(store) = STORE.get() else { return 0 };
    if write > 1 || size as usize != size_of::<VgDesktopStore>() || ptr.is_null() || !ptr.is_aligned() {
        return 0;
    }
    std::panic::catch_unwind(|| {
        let mut local = if write == 1 {
            // SAFETY: commit() supplies one initialized snapshot for this call.
            unsafe { ptr.read() }
        } else {
            VgDesktopStore::default()
        };
        let result = store(write == 1, &mut local);
        if result == 1 {
            // SAFETY: the caller grants exclusive access until return.
            unsafe { ptr.write(local) };
        }
        result
    }).unwrap_or(0)
}
