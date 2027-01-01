#![cfg_attr(not(test), windows_subsystem = "windows")]
#![forbid(unsafe_code)]

fn main() -> std::process::ExitCode {
    // Recovery runs before display preflight, the single-instance lease,
    // settings or the startup journal. A guard must never launch a Dock.
    #[cfg(not(feature = "synthetic"))]
    if let Some(ok) = vitra_sys::guard_entry() {
        return if ok { std::process::ExitCode::SUCCESS } else { std::process::ExitCode::FAILURE };
    }
    vitra_app::run_app(true)
}
