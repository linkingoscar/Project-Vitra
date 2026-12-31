//! Private Dock callback. The catalog owns every buffer for this call only.
use std::{panic, slice};
use vitra_core::grouping::group_index;

#[repr(C)]
#[derive(Clone, Copy)]
struct Path {
    data: *const u16,
    length: u32,
    verified_parent: u32,
}

const _: () = assert!(std::mem::size_of::<Path>() == 16);

type Policy = unsafe extern "C" fn(Path, *const Path, u32) -> u32;

unsafe extern "C" {
    fn vg_register_grouping(policy: Policy);
}

pub(super) fn register() {
    // SAFETY: the function is static, reentrant and has no controller state.
    unsafe { vg_register_grouping(select) }
}

unsafe fn decode(path: Path, limit: u32) -> Option<String> {
    if path.data.is_null() || !path.data.is_aligned() || path.length == 0 || path.length > limit {
        return None;
    }
    // SAFETY: the ABI supplies a live aligned buffer of exactly length units.
    let units = unsafe { slice::from_raw_parts(path.data, path.length as usize) };
    if units.contains(&0) {
        return None;
    }
    String::from_utf16(units).ok()
}

unsafe extern "C" fn select(child: Path, pins: *const Path, count: u32) -> u32 {
    if child.verified_parent != 0 || pins.is_null() || !pins.is_aligned()
        || count == 0 || count > super::VG_DOCK_ITEMS as u32
    {
        return 0;
    }
    panic::catch_unwind(|| {
        // SAFETY: the catalog lends a contiguous array of count descriptors
        // and all referenced UTF-16 buffers until this function returns.
        let pins = unsafe { slice::from_raw_parts(pins, count as usize) };
        let child = unsafe { decode(child, 32767) }?;
        let mut parent = None;
        let mut paths = Vec::with_capacity(pins.len());
        for (i, &pin) in pins.iter().enumerate() {
            if pin.verified_parent > 1 || (pin.verified_parent == 1 && parent.replace(i).is_some()) {
                return None;
            }
            // SAFETY: each pin buffer belongs to the same borrowed array.
            paths.push(unsafe { decode(pin, 1023) }?);
        }
        let paths: Vec<_> = paths.iter().map(String::as_str).collect();
        group_index(&child, &paths, parent).map(|index| index as u32 + 1)
    })
    .ok()
    .flatten()
    .unwrap_or(0)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn path(units: &[u16]) -> Path {
        Path { data: units.as_ptr(), length: units.len() as u32, verified_parent: 0 }
    }

    #[test]
    fn policy_respects_utf16_indices_and_verified_ancestry() {
        let text = |s: &str| s.encode_utf16().collect::<Vec<_>>();
        let worker = text(r"D:\示例\bin\Worker.exe");
        let parent = text(r"D:\示例\Main.exe");
        let launcher = text(r"D:\示例\启动器.exe");
        let pins = [path(&parent), path(&launcher)];
        let tracked = Path { verified_parent: 1, ..pins[0] };
        // SAFETY: all descriptors and owned buffers outlive these calls.
        unsafe {
            assert_eq!(select(path(&worker), pins.as_ptr(), 2), 2);
            assert_eq!(select(path(&worker), pins.as_ptr(), 1), 0);
            assert_eq!(select(path(&worker), &tracked, 1), 1);
            assert_eq!(select(path(&worker), [tracked, pins[1]].as_ptr(), 2), 0);
            assert_eq!(select(path(&[0xd800]), pins.as_ptr(), 2), 0);
            assert_eq!(select(path(&worker), std::ptr::null(), 0), 0);
            assert_eq!(select(path(&worker), &path(&[0]), 1), 0);
        }
    }
}
