#![cfg_attr(not(test), windows_subsystem = "windows")]
#![forbid(unsafe_code)]

fn main() -> std::process::ExitCode {
    vitra_app::run_app(false)
}
