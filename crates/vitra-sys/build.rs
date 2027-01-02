use std::env;
use std::path::{Path, PathBuf};
use std::process::Command;

fn cmake(command: &mut Command) {
    let status = command.status().expect("could not run CMake");
    assert!(status.success(), "CMake failed: {command:?}");
}

fn build_native(host: &str, source: &str) -> PathBuf {
    let root = Path::new(env!("CARGO_MANIFEST_DIR"))
        .ancestors()
        .nth(2)
        .unwrap();
    // Cargo uses a release CRT even for debug targets. Avoid MSVC's /MTd.
    let config = match env::var("PROFILE").unwrap().as_str() {
        "release" => "Release",
        _ => "RelWithDebInfo",
    };
    let build = PathBuf::from(env::var_os("OUT_DIR").unwrap()).join("native");
    let testing = if source == "vitra_synthetic" {
        "ON"
    } else {
        "OFF"
    };
    for path in ["CMakeLists.txt", "abi", "native", "third-party/atrium"] {
        println!("cargo::rerun-if-changed={}", root.join(path).display());
    }
    if testing == "ON" {
        println!("cargo::rerun-if-changed={}", root.join("tests").display());
    }
    cmake(
        Command::new("cmake")
            .arg("-S")
            .arg(root)
            .arg("-B")
            .arg(&build)
            .args(["-G", "Visual Studio 17 2022", "-A", "x64"])
            .arg(format!("-DBUILD_TESTING={testing}")),
    );
    cmake(
        Command::new("cmake")
            .arg("--build")
            .arg(&build)
            .args(["--config", config])
            .args(["--target", host, "vitra_res", source]),
    );
    build.join(config)
}

fn main() {
    assert_eq!(env::var("TARGET").unwrap(), "x86_64-pc-windows-msvc");
    assert!(
        env::var("CARGO_CFG_TARGET_FEATURE")
            .unwrap()
            .split(',')
            .any(|feature| feature == "crt-static"),
        "Vitra requires the static MSVC runtime (+crt-static)"
    );
    let (host, source) = if cfg!(feature = "synthetic") {
        ("vitra_synthetic_host", "vitra_synthetic")
    } else {
        ("vitra_host", "vitra_capture")
    };
    println!("cargo::rerun-if-env-changed=VITRA_NATIVE_DIR");
    let dir = env::var_os("VITRA_NATIVE_DIR")
        .map(PathBuf::from)
        .unwrap_or_else(|| build_native(host, source));
    assert!(dir.is_absolute(), "VITRA_NATIVE_DIR must be absolute");
    println!("cargo::metadata=root={}", dir.display());
    println!("cargo::rustc-link-search=native={}", dir.display());
    for lib in [
        host,
        "vitra_desktop",
        source,
        "vitra_scene",
        "vitra_glass",
    ] {
        let file = dir.join(format!("{lib}.lib"));
        assert!(file.is_file(), "missing native library: {}", file.display());
        println!("cargo::rerun-if-changed={}", file.display());
        println!("cargo::rustc-link-lib=static={lib}");
    }
    for lib in [
        "wtsapi32", "uxtheme", "dwmapi", "gdi32", "user32", "ole32", "windowsapp", "d3d11", "dxgi",
        "dxguid", "dcomp", "d2d1", "dwrite", "gdiplus", "shell32", "uuid", "shlwapi",
        "comctl32", "crypt32", "advapi32", "propsys", "shcore", "oleaut32",
    ] {
        println!("cargo::rustc-link-lib={lib}");
    }
}
