use std::env;
use std::path::{Path, PathBuf};

fn main() {
    let dir = PathBuf::from(env::var_os("DEP_VITRA_HOST_ROOT").expect("missing vitra-sys metadata"));
    let resource = dir.join("vitra.res");
    let manifest = Path::new(env!("CARGO_MANIFEST_DIR"))
        .ancestors()
        .nth(2)
        .unwrap()
        .join("native/host/demo.manifest");
    for path in [&resource, &manifest] {
        assert!(path.is_file(), "missing Windows resource: {}", path.display());
        println!("cargo::rerun-if-changed={}", path.display());
    }
    println!("cargo::rustc-link-arg-bin=VitraGlass={}", resource.display());
    println!("cargo::rustc-link-arg-bin=VitraGlass=/MANIFEST:EMBED");
    println!(
        "cargo::rustc-link-arg-bin=VitraGlass=/MANIFESTINPUT:{}",
        manifest.display()
    );
    println!("cargo::rustc-link-arg-bin=VitraGlass=/CETCOMPAT");
}
