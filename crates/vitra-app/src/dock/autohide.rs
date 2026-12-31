//! Wake on coalesced activity changes and the MacDock policy's hide deadline.
use super::regular_path;
use std::fs::File;
use std::io::{self, Read};
use std::path::Path;
use std::time::{Duration, Instant};
use vitra_core::visibility::{Activity, Decision, Mode, Visibility};
use vitra_sys as sys;

const NAME: &str = "dock-visibility.txt";
const DELAY: Duration = Duration::from_millis(850);

// E8 import only. All new writes go through the shared settings transaction.
pub(crate) fn read_mode(directory: &Path) -> io::Result<u32> {
    regular_path(directory, true)?;
    let path = directory.join(NAME);
    regular_path(&path, false)?;
    let mut bytes = Vec::new();
    File::open(path)?.take(16).read_to_end(&mut bytes)?;
    Ok(match bytes.as_slice() {
        b"auto\n" => sys::DOCK_AUTO,
        b"maximized\n" => sys::DOCK_AVOID,
        _ => sys::DOCK_FLOAT,
    })
}

pub(crate) struct AutoHide {
    since: Instant,
    policy: Visibility,
    mode: u32,
    reply: Option<(u32, bool)>,
    deadline: Option<Duration>,
}

impl AutoHide {
    pub(crate) fn start(mode: u32) -> Self {
        Self { since: Instant::now(), policy: Visibility::default(), mode, reply: None, deadline: None }
    }

    pub(crate) fn wait_ms(&self) -> Option<u32> {
        let left = self.deadline?.saturating_sub(self.since.elapsed());
        Some(left.as_millis() as u32 + 1)
    }

    pub(crate) fn tick(&mut self, host: &mut sys::Host) -> Result<(), i32> {
        let sample = host.dock_activity();
        let mode = sample & sys::DOCK_MODE;
        if mode != self.mode {
            self.mode = mode;
            self.policy = Visibility::default();
        }
        let requested = match mode {
            sys::DOCK_AUTO => Mode::AutoHide,
            sys::DOCK_AVOID => Mode::AvoidMaximized,
            _ => Mode::Floating,
        };
        // Neither thread polls at frame rate. A brief interaction can change the
        // generation twice between ticks. Give a fresh away sample the full
        // grace period even if we missed its preceding near sample.
        let changed = self.reply.is_none_or(|(previous, _)| previous != sample);
        let mut activity = Activity {
            blocked: sample & sys::DOCK_BLOCKED != 0,
            maximized_here: sample & sys::DOCK_MAXIMIZED != 0,
            near_or_interacting: changed || sample & sys::DOCK_NEAR != 0,
            ..Activity::default()
        };
        let now = self.since.elapsed();
        let retract = self.policy.decide(requested, &activity, now, DELAY) == Decision::Retract;
        // A new generation restarts the grace period even when already away.
        // Use the actual pointer state to schedule its end, not the synthetic
        // near sample above. Unrelated messages cannot extend this deadline.
        activity.near_or_interacting = sample & sys::DOCK_NEAR != 0;
        self.deadline = if retract { None } else { self.policy.deadline(requested, &activity, DELAY) };
        if self.reply != Some((sample, retract)) {
            host.reply_visibility(sample, retract, false)?;
            self.reply = Some((sample, retract));
        }
        Ok(())
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    #[test]
    fn legacy_mode_import_keeps_the_dock_visible_on_invalid_input() {
        let dir = std::env::temp_dir().join(format!("vitra-mode-{}", std::process::id()));
        fs::create_dir(&dir).unwrap();
        for (text, mode) in [("auto\n", sys::DOCK_AUTO), ("maximized\n", sys::DOCK_AVOID),
                             ("floating\n", sys::DOCK_FLOAT)] {
            fs::write(dir.join(NAME), text).unwrap();
            assert_eq!(read_mode(&dir).unwrap(), mode);
        }
        let file = dir.join(NAME);
        fs::write(&file, b"auto\njunk").unwrap();
        assert_eq!(read_mode(&dir).unwrap(), sys::DOCK_FLOAT);
        fs::remove_file(file).unwrap();
        fs::remove_dir(dir).unwrap();
    }
}
