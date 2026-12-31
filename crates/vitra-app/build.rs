use std::env;
use std::path::{Path, PathBuf};

fn main() {
    let dir = PathBuf::from(env::var_os("DEP_VITRA_HOST_ROOT").expect("missing vitra-sys metadata"));
    let manifest = Path::new(env!("CARGO_MANIFEST_DIR"))
        .ancestors()
        .nth(2)
        .unwrap()
        .join("native/host/demo.manifest");
    println!("cargo::rerun-if-changed={}", manifest.display());
    for (bin, file) in [("VitraGlass", "vitra.res"), ("VitraDock", "dock.res")] {
        let resource = dir.join(file);
        assert!(resource.is_file(), "missing Windows resource: {}", resource.display());
        println!("cargo::rerun-if-changed={}", resource.display());
        println!("cargo::rustc-link-arg-bin={bin}={}", resource.display());
        println!("cargo::rustc-link-arg-bin={bin}=/MANIFEST:EMBED");
        println!("cargo::rustc-link-arg-bin={bin}=/MANIFESTINPUT:{}", manifest.display());
        println!("cargo::rustc-link-arg-bin={bin}=/CETCOMPAT");
    }
}
