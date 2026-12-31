//! Optional grouping hints for validated local executable paths.
// Adapted 2026-12-31 from MacDock e625164, src/dock/groups.rs and
// src/launcher/history.rs. Copyright (c) 2026 Jayson Christopher Lim (MIT).
// The native catalog alone verifies process ancestry. This path policy cannot
// authorize launching an app or override an AUMID / explicit pin.

fn eq_ic(a: &str, b: &str) -> bool {
    a.eq_ignore_ascii_case(b)
}

fn maintenance_executable(path: &str) -> bool {
    let mut inside_updater = false;
    for part in path.split('\\') {
        if inside_updater && matches!(part, "pending" | "staging" | "staged" | "packages") {
            return true;
        }
        inside_updater = part == "update" || part == "updates" || part.ends_with("updater");
    }
    let leaf = path.rsplit('\\').next().unwrap_or_default();
    let stem = leaf.strip_suffix(".exe").unwrap_or(leaf);
    stem.split(|ch: char| !ch.is_ascii_alphanumeric()).any(|word| {
        let base = word.trim_end_matches(|ch: char| ch.is_ascii_digit());
        matches!(base, "install" | "uninst" | "updatehelper" | "installhelper")
            || base.ends_with("uninstall")
            || base.ends_with("bootstrapper")
    }) || ["安装器", "更新器", "升级程序", "升级助手"].iter().any(|word| stem.contains(word))
}

fn non_transient_path(path: &str) -> bool {
    if path.is_empty()
        || [
            r"\appdata\local\temp\",
            r"\windows\temp\",
            r"\$recycle.bin\",
            r"\package cache\",
            r"\dependencies\native\powershell\",
            r"\squirreltemp\",
        ]
        .iter()
        .any(|s| path.contains(s))
    {
        return false;
    }
    let leaf = path.rsplit('\\').next().unwrap_or("");
    let transient = |s: &str| {
        let s = s.trim().trim_end_matches(".lnk").trim_end_matches(".exe");
        if s.starts_with("~$")
            || s.starts_with(".~")
            || s.ends_with(".bak")
            || s.ends_with(".dmp")
            || [
                "vc_redist.",
                "vcredist_",
                "dotnet-runtime-",
                "windowsdesktop-runtime-",
                "ndp48-",
                "dxwebsetup",
                "unins00",
            ]
            .iter()
            .any(|p| s.starts_with(p))
        {
            return true;
        }
        let word = |k| s.split(|c: char| !c.is_ascii_alphanumeric()).any(|w| w == k);
        if s.split(|c: char| !c.is_ascii_alphanumeric()).any(|w| {
            ["setup", "installer", "updater"]
                .iter()
                .any(|k| w.trim_end_matches(|c: char| c.is_ascii_digit()).ends_with(k))
        }) {
            return true;
        }
        ["setup", "installer", "uninstaller", "uninstall", "updater", "bootstrapper", "crashpad", "crashreporter"]
            .iter()
            .any(|&k| word(k))
            || ["安装程序", "安装包", "安装向导", "卸载", "更新程序", "崩溃报告"].iter().any(|k| s.contains(k))
            || s.ends_with("webhelper")
            || s.starts_with("unins0")
            || s.starts_with("setup64")
            || s.starts_with("setup32")
            || matches!(
                s,
                "msiexec"
                    | "update"
                    | "squirrel"
                    | "conhost"
                    | "crashpad_handler"
                    | "squirrelsetup"
                    | "setuphost"
                    | "updatenotificationmgr"
                    | "werfault"
                    | "rundll32"
                    | "dllhost"
                    | "msedgewebview2"
            )
    };
    !transient(leaf)
}

fn candidate(path: &str) -> bool {
    let bytes = path.as_bytes();
    if path.len() < 8 || !bytes[0].is_ascii_alphabetic() || &bytes[1..3] != b":\\"
        || path.contains(['\0', '"', '/', '\r', '\n']) || path[3..].contains(':')
        || path[3..].split('\\').any(|c| c.is_empty() || c.ends_with([' ', '.']))
    {
        return false;
    }
    let path = path.to_ascii_lowercase();
    path.ends_with(".exe") && !path.ends_with("\\.exe")
        && !shared_host(path.rsplit('\\').next().unwrap_or_default())
        && !maintenance_executable(&path) && non_transient_path(&path)
}

// A launcher can exit before its first window is observed. Only accept one
// unambiguous launcher under the same private install root.
fn launcher(s: &str) -> bool {
    let file = s.rsplit('\\').next().unwrap_or("").to_ascii_lowercase();
    file.ends_with(".exe") && ["launcher", "启动器", "登录器", "启动程序"].iter().any(|w| file.contains(w))
}

fn installed(parent: &str, child: &str) -> bool {
    let Some((dir, _)) = parent.rsplit_once('\\') else { return false };
    if !launcher(parent) || !candidate(parent) {
        return false;
    }
    let root = match dir.rsplit_once('\\') {
        Some((base, folder)) if eq_ic(folder, "launcher") || eq_ic(folder, "启动器") => base,
        _ => dir,
    };
    if !private(root)
        || !child.get(..root.len()).is_some_and(|s| eq_ic(s, root))
        || child.as_bytes().get(root.len()) != Some(&b'\\')
        || eq_ic(parent, child)
    {
        return false;
    }
    let relative = &child[root.len() + 1..];
    // Don't absorb unrelated sibling programs in a shared directory.
    relative.contains('\\') && candidate(child)
}

/// Only return an index for an unambiguous launcher in a private installation.
/// Callers must pass canonical program paths. A direct match wins elsewhere.
pub fn launcher_index(child: &str, programs: &[&str]) -> Option<usize> {
    if !candidate(child) {
        return None;
    }
    let mut result = None;
    for (index, &program) in programs.iter().enumerate() {
        if eq_ic(program, child) {
            return None;
        }
        if installed(program, child) {
            if result.is_some() {
                return None;
            }
            result = Some(index);
        }
    }
    result
}

// Only inherit a parent from a private application directory. Shells,
// shared install roots, browser profiles and separate pinned apps stay distinct.
fn private(dir: &str) -> bool {
    let tail = dir.rsplit('\\').next().unwrap_or("").to_ascii_lowercase();
    if !dir.contains('\\')
        || tail.is_empty()
        || matches!(
            tail.as_str(),
            "windows"
                | "system32"
                | "syswow64"
                | "program files"
                | "program files (x86)"
                | "windowsapps"
                | "programdata"
                | "users"
                | "desktop"
                | "downloads"
                | "documents"
                | "temp"
                | "local"
                | "roaming"
                | "steam"
                | "steamapps"
                | "epic games"
                | "library"
                | "game"
                | "download"
                | "applications"
                | "shared"
                | "apps"
                | "games"
                | "tools"
                | "bin"
                | "common"
                | "programs"
                | "软件"
                | "下载"
                | "桌面"
        )
    {
        return false;
    }
    true
}

fn shared_host(file: &str) -> bool {
    matches!(
        file,
        "explorer.exe"
            | "cmd.exe"
            | "powershell.exe"
            | "pwsh.exe"
            | "wt.exe"
            | "windowsterminal.exe"
            | "chrome.exe"
            | "msedge.exe"
            | "firefox.exe"
            | "brave.exe"
            | "code.exe"
            | "steam.exe"
            | "python.exe"
            | "node.exe"
            | "java.exe"
            | "javaw.exe"
            | "applicationframehost.exe"
            | "svchost.exe"
            | "cscript.exe"
            | "wscript.exe"
            | "mshta.exe"
            | "mmc.exe"
    )
}

/// Additional filter only after parentage and process lifetimes are verified.
pub fn related(parent: &str, child: &str) -> bool {
    let Some((dir, _)) = parent.rsplit_once('\\') else { return false };
    if !private(dir) {
        return false;
    }
    child.get(..dir.len()).is_some_and(|s| eq_ic(dir, s))
        && child.as_bytes().get(dir.len()) == Some(&b'\\')
        && !eq_ic(parent, child)
        && candidate(parent)
        && candidate(child)
}

/// A known parent can own a sibling helper even when it is not a launcher.
/// A competing launcher, a direct pin or two profiles always veto this hint.
pub fn group_index(child: &str, programs: &[&str], verified_parent: Option<usize>) -> Option<usize> {
    if launcher(child) {
        return None;
    }
    if let Some(index) = verified_parent {
        let parent = *programs.get(index)?;
        if related(parent, child) {
            let conflict = programs.iter().enumerate().any(|(i, &other)| {
                i != index && (eq_ic(other, child) || eq_ic(other, parent) || installed(other, child))
            });
            return (!conflict).then_some(index);
        }
    }
    launcher_index(child, programs)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn verified_parent_requires_a_private_uncontested_installation() {
        let child = r"C:\Acme\bin\Worker.exe";
        let parent = r"C:\Acme\Editor.exe";
        let launcher = r"C:\Acme\Launcher.exe";
        assert_eq!(group_index(child, &[parent], None), None);
        assert_eq!(group_index(child, &[parent], Some(0)), Some(0));
        for conflict in [parent, child, launcher] {
            assert_eq!(group_index(child, &[parent, conflict], Some(0)), None);
        }
        for host in [r"C:\Acme\bin\Chrome.exe", r"C:\Acme\bin\OtherLauncher.exe"] {
            assert_eq!(group_index(host, &[launcher], None), None);
            assert_eq!(group_index(host, &[parent], Some(0)), None);
        }
    }

    #[test]
    fn install_boundaries() {
        assert!(related(r"C:\Apps\Music\Player.exe", r"c:\apps\music\ui\Lyrics.exe"));
        for (a, b) in [
            (r"C:\Apps\Music\Player.exe", r"C:\Apps\MusicPro\Editor.exe"),
            (r"C:\Windows\explorer.exe", r"C:\Windows\notepad.exe"),
            (r"D:\Downloads\Foo.exe", r"D:\Downloads\Bar.exe"),
            (r"D:\Steam\steam.exe", r"D:\Steam\steamapps\common\Game.exe"),
            (r"D:\Music\Player.exe", r"D:\Music\setup.exe"),
        ] {
            assert!(!related(a, b));
        }
    }

    #[test]
    fn launcher_must_be_unique_and_below_a_private_root() {
        let child = r"D:\游戏\Example\client\main.exe";
        let launcher = r"D:\游戏\Example\Launcher\启动器.exe";
        let other = r"D:\游戏\Example\alt-launcher.exe";
        assert_eq!(launcher_index(child, &[launcher]), Some(0));
        for programs in [&[launcher, other][..], &[launcher, child], &[r"D:\Games\Launcher.exe"]] {
            assert_eq!(launcher_index(child, programs), None);
        }
        assert_eq!(launcher_index(r"D:\Games\Title\play.exe", &[r"D:\Games\Launcher.exe"]), None);
        assert_eq!(launcher_index(r"D:\游戏\Example2\client\main.exe", &[launcher]), None);
    }

    #[test]
    fn reject_updaters_ambiguous_paths_and_shared_hosts() {
        let launcher = r"C:\Acme\Launcher.exe";
        for child in [
            r"C:\Acme\bin\..\other.exe", r"C:\Acme\bin\update\staged\game.exe",
            r"C:\Acme\bin\setup.exe", r"C:\Acme\bin\test.exe:app.exe",
            r"C:\Acme\bin\main.lnk", r"\\server\Acme\bin\main.exe",
            r"C:\Acme\bin\安装器.exe",
        ] {
            assert_eq!(launcher_index(child, &[launcher]), None, "{child}");
        }
        assert!(!related(r"C:\Acme\chrome.exe", r"C:\Acme\bin\worker.exe"));
    }
}
