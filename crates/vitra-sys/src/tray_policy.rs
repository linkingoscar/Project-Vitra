//! The native menu owns session IDs. Seelen's adapted policy decides which
//! entries are promoted and how the two lists are ordered. No shell calls.
use vitra_core::tray::{Icon, Tray, TrayKey};
use std::sync::OnceLock;

const PROMOTED: u32 = 1 << 31;
const LIMIT: usize = 64;
type Preferences = fn(&mut [u32], &[u64], bool, bool) -> bool;
static PREFERENCES: OnceLock<Preferences> = OnceLock::new();

unsafe extern "C" {
    fn vg_register_tray_policy(policy: unsafe extern "C" fn(*mut u32, u32, u32, u32) -> i32);
    fn vg_register_tray_preferences(
        callback: unsafe extern "C" fn(*mut u32, *const u64, u32, u32, u32) -> i32,
    );
}

/// Install before host creation. Rows and opaque keys live for one menu call.
pub fn install_tray_preferences(callback: Preferences) {
    let _ = PREFERENCES.set(callback);
    // SAFETY: the function pointer and store are process-lifetime values.
    unsafe { vg_register_tray_preferences(preferences) }
}

unsafe extern "C" fn preferences(
    rows: *mut u32, keys: *const u64, count: u32, system: u32, save: u32,
) -> i32 {
    let Some(callback) = PREFERENCES.get() else { return 0; };
    if count == 0 || count as usize > LIMIT || system > 1 || save > 1 ||
        rows.is_null() || keys.is_null() || !rows.is_aligned() || !keys.is_aligned()
    {
        return 0;
    }
    // SAFETY: the organizer owns distinct arrays of count rows and keys.
    let rows = unsafe { std::slice::from_raw_parts_mut(rows, count as usize) };
    let keys = unsafe { std::slice::from_raw_parts(keys, count as usize) };
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        i32::from(callback(rows, keys, system == 1, save == 1))
    })).unwrap_or(0)
}

pub(super) fn register() {
    // SAFETY: the callback lives for the lifetime of the linked application.
    unsafe { vg_register_tray_policy(apply) }
}

unsafe extern "C" fn apply(ptr: *mut u32, count: u32, id: u32, edit: u32) -> i32 {
    if ptr.is_null() || !ptr.is_aligned() || count == 0 || count as usize > LIMIT {
        return 0;
    }
    // SAFETY: the host supplies a private writable array for this call only.
    let rows = unsafe { std::slice::from_raw_parts_mut(ptr, count as usize) };
    std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        i32::from(arrange(rows, id, edit).is_some())
    }))
    .unwrap_or(0)
}

fn arrange(rows: &mut [u32], id: u32, edit: u32) -> Option<()> {
    let key = |uid| TrayKey::key_for("Vitra.Dock", Some(uid), None);
    let mut tray = Tray::default();
    let mut icons = Vec::with_capacity(rows.len());
    for &row in rows.iter() {
        let uid = row & !PROMOTED;
        tray.set_promoted(key(uid)?, row & PROMOTED != 0);
        icons.push(Icon { session_id: uid.into(), key: key(uid), version: None });
    }
    if !tray.refresh(tray.epoch(), icons) {
        return None;
    }
    match edit {
        0 if id == 0 => {}
        1..=3 if id != 0 && id & PROMOTED == 0 => {
            let (bar, overflow) = tray.layout();
            let promoted = bar.iter().any(|icon| icon.session_id == u64::from(id));
            let group = if promoted { bar } else { overflow };
            let index = group.iter().position(|icon| icon.session_id == u64::from(id))?;
            if edit == 1 {
                tray.set_promoted(key(id)?, !promoted);
            } else {
                let next = if edit == 2 { index.checked_sub(1)? } else { index + 1 };
                let mut keys: Vec<_> = group.iter().filter_map(|icon| icon.key.clone()).collect();
                if next >= keys.len() {
                    return None;
                }
                keys.swap(index, next);
                tray.reorder(&keys);
            }
        }
        _ => return None,
    }
    let (bar, overflow) = tray.layout();
    let ordered = bar.into_iter().map(|icon| icon.session_id as u32 | PROMOTED)
        .chain(overflow.into_iter().map(|icon| icon.session_id as u32));
    for (slot, value) in rows.iter_mut().zip(ordered) {
        *slot = value;
    }
    Some(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn native_menu_promotes_and_reorders_within_each_group() {
        let p = PROMOTED;
        let mut rows = [1, p | 2, p | 3, 4];
        // SAFETY: the callback receives the full, exclusive array.
        assert_eq!(unsafe { apply(rows.as_mut_ptr(), 4, 0, 0) }, 1);
        assert_eq!(rows, [p | 2, p | 3, 1, 4]);
        arrange(&mut rows, 2, 3).unwrap();
        arrange(&mut rows, 4, 2).unwrap();
        assert_eq!(rows, [p | 3, p | 2, 4, 1]);
        arrange(&mut rows, 4, 1).unwrap();
        assert_eq!(rows, [p | 3, p | 2, p | 4, 1]);
        arrange(&mut rows, 3, 1).unwrap();
        assert_eq!(rows, [p | 2, p | 4, 3, 1]);
    }

    #[test]
    fn rejects_stale_and_duplicate_ids_or_out_of_range_moves_without_partial_edits() {
        for (mut rows, id, edit) in [
            ([1, 1], 1, 1), ([0, 2], 0, 0), ([1, 2], 3, 1), ([1, 2], 1, 2),
            ([1, 2], 2, 3), ([1, 2], 1, 4), ([1, PROMOTED | 2], 1, 3),
        ] {
            let original = rows;
            assert_eq!(arrange(&mut rows, id, edit), None);
            assert_eq!(rows, original);
        }
    }
}
