//! Compile the same region policy into the standalone owned-window test.
//! No controller or production capture session is linked into this binary.
extern crate self as vitra_core;
#[path = "../../crates/vitra-core/src/positioning.rs"]
pub mod positioning;
#[path = "../../crates/vitra-core/src/regions.rs"]
pub mod regions;
#[path = "../../crates/vitra-sys/src/damage.rs"]
mod damage;

#[no_mangle]
pub extern "C" fn i91_register_window_policy() {
    damage::register();
}
