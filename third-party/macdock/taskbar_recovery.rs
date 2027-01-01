//! Explorer 的原始任务栏状态以一个字节保存。只在确认可恢复后再隐藏。
use std::{
    fs::{self, OpenOptions},
    io::{self, ErrorKind, Read, Write},
    path::Path,
    sync::atomic::{AtomicU64, Ordering},
};

/// 不接受截断、额外字节或未知位。限制读取，损坏的大文件也不会被整体分配。
pub(super) fn read(path: &Path) -> io::Result<Option<isize>> {
    let file = match fs::File::open(path) {
        Ok(file) => file,
        Err(error) if error.kind() == ErrorKind::NotFound => return Ok(None),
        Err(error) => return Err(error),
    };
    let mut bytes = [0u8; 2];
    let mut reader = file.take(2);
    reader.read_exact(&mut bytes[..1])?;
    if bytes[0] > 3 || reader.read(&mut bytes[1..])? != 0 {
        return Err(ErrorKind::InvalidData.into());
    }
    Ok(Some(bytes[0] as isize))
}

pub(super) fn prepare(path: &Path, current: isize) -> io::Result<isize> {
    if let Some(original) = read(path)? {
        // 上次异常退出或 Explorer 重启后仍以最早的状态为准。
        return Ok(original);
    }
    if !(0..=3).contains(&current) {
        return Err(ErrorKind::InvalidData.into());
    }
    if let Some(dir) = path.parent() {
        fs::create_dir_all(dir)?;
    }
    static SEQ: AtomicU64 = AtomicU64::new(0);
    let temp = path.with_extension(format!("state.{}.{}.tmp", std::process::id(), SEQ.fetch_add(1, Ordering::Relaxed)));
    let mut file = OpenOptions::new().write(true).create_new(true).open(&temp)?;
    let result = (|| {
        file.write_all(&[current as u8])?;
        file.sync_all()?;
        drop(file);
        fs::rename(&temp, path)
    })();
    if result.is_err() {
        let _ = fs::remove_file(temp);
    }
    result.map(|_| current)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn restart_does_not_replace_the_first_known_state() {
        let file = std::path::PathBuf::from(crate::config::dir()).join("lease-test/taskbar.state");
        for original in 0..=3 {
            assert_eq!(prepare(&file, original).unwrap(), original);
            assert_eq!(prepare(&file, original ^ 1).unwrap(), original);
            assert_eq!(fs::read(&file).unwrap(), [original as u8]);
            fs::remove_file(&file).unwrap();
        }
        assert!(prepare(&file, 4).is_err());
        assert!(!file.exists());
    }

    #[test]
    fn damaged_or_inaccessible_state_blocks_hiding_without_overwrite() {
        let root = std::path::PathBuf::from(crate::config::dir()).join("lease-invalid");
        fs::create_dir_all(&root).unwrap();
        let file = root.join("taskbar.state");
        for bytes in [vec![], vec![4], vec![2, 3], vec![0; 1024 * 1024]] {
            fs::write(&file, &bytes).unwrap();
            assert!(prepare(&file, 1).is_err());
            assert_eq!(fs::read(&file).unwrap(), bytes);
        }
        assert!(prepare(&file.join("blocked"), 0).is_err());
        assert_eq!(fs::read_dir(root).unwrap().count(), 1);
    }
}
