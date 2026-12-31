#![cfg_attr(not(test), windows_subsystem = "windows")]
#![forbid(unsafe_code)]

use std::process::ExitCode;
use vitra_core::{Action, Command, Controller, Mode, Preset};
use vitra_sys as sys;

fn encode(request: Command) -> Result<sys::VgCmd, i32> {
    let material = request.preset.material();
    if !material.valid() {
        return Err(sys::VG_INVALID);
    }
    let (op, flags) = match request.action {
        Action::KeepSolid => (sys::VG_SYNC, sys::VG_PAUSE),
        Action::AskConsent => (sys::VG_SYNC, sys::VG_ALLOW | sys::VG_RESUME),
        Action::Apply => (sys::VG_APPLY, 0),
    };
    Ok(sys::VgCmd {
        op,
        flags,
        seq: request.seq,
        epoch: request.epoch,
        preset: match request.preset {
            Preset::Clear => sys::VG_CLEAR,
            Preset::Frost => sys::VG_FROST,
        },
        transparency: material.transparency,
        blur: material.blur,
        refraction: material.refraction,
        highlight: material.highlight,
        dispersion: material.dispersion,
        radius: material.radius,
        edge: material.edge,
        shadow: material.shadow,
        tint_rgb: material.tint_rgb,
        ..sys::VgCmd::default()
    })
}

fn mode(event: sys::VgEvent) -> Mode {
    match (event.state, event.blockers) {
        (sys::VG_SOLID, 0) => Mode::Solid,
        (sys::VG_SOLID, sys::VG_MANUAL) => Mode::Paused,
        (sys::VG_LIVE, 0) => Mode::Live,
        (sys::VG_STARTING | sys::VG_STOPPING, 0 | sys::VG_MANUAL) => Mode::Changing,
        _ => Mode::Blocked,
    }
}

fn drive(host: &mut sys::Host, solid: bool) -> Result<(), i32> {
    let mut controller = Controller::new(solid);
    loop {
        // Receipts can arrive before the corresponding state. Drain queued
        // notifications before deciding what the most recent user choice means.
        for i in 0..32 {
            let event = match host.poll(if i == 0 { 200 } else { 0 }) {
                Ok(Some(event)) => event,
                Ok(None) => break,
                Err(sys::VG_CLOSING) => return Ok(()),
                Err(code) => return Err(code),
            };
            match event.kind {
                sys::VG_STATE => controller.state(event.epoch, mode(event)),
                sys::VG_INTENT => match event.reason {
                    sys::VG_WANT_CLEAR => controller.choose(event.epoch, Preset::Clear),
                    sys::VG_WANT_FROST => controller.choose(event.epoch, Preset::Frost),
                    _ => {}
                },
                sys::VG_APPLIED | sys::VG_REJECTED | sys::VG_QUIESCED | sys::VG_FAULT => {
                    controller.receipt(event.seq);
                    if event.kind == sys::VG_FAULT {
                        controller.fault(event.epoch);
                    }
                }
                sys::VG_CLOSED => {
                    controller.close();
                    return if event.hr < 0 { Err(event.hr) } else { Ok(()) };
                }
                _ => return Err(sys::VG_VERSION),
            }
        }
        if let Some(request) = controller.command() {
            match host.submit(encode(request)?) {
                Ok(()) => controller.accepted(),
                Err(sys::VG_BUSY) => {} // Keep only the latest choice until capacity returns.
                Err(sys::VG_EXPIRED) => controller.expired(),
                Err(sys::VG_CLOSING) => return Ok(()),
                Err(code) => return Err(code),
            }
        }
    }
}

fn run() -> Result<(), i32> {
    let solid = std::env::args_os().skip(1).any(|arg| arg == "--solid");
    let mut host = sys::Host::create()?;
    let result = drive(&mut host, solid);
    loop {
        match host.close(2_000) {
            Ok(()) => return result,
            Err((owner, sys::VG_TIMEOUT)) => host = owner,
            Err((_, code)) => return Err(code),
        }
    }
}

fn main() -> ExitCode {
    match run() {
        Ok(()) => ExitCode::SUCCESS,
        Err(code) => {
            eprintln!("Vitra Glass host error {code}");
            ExitCode::FAILURE
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_explicit_consent_requests_encode_resume() {
        for (action, op, flags) in [
            (Action::KeepSolid, sys::VG_SYNC, sys::VG_PAUSE),
            (Action::AskConsent, sys::VG_SYNC, sys::VG_ALLOW | sys::VG_RESUME),
            (Action::Apply, sys::VG_APPLY, 0),
        ] {
            let cmd = encode(Command {
                action,
                seq: 4,
                epoch: 9,
                preset: Preset::Frost,
            })
            .unwrap();
            assert_eq!((cmd.op, cmd.flags, cmd.seq, cmd.epoch), (op, flags, 4, 9));
            assert_eq!((cmd.preset, cmd.refraction, cmd.dispersion), (sys::VG_FROST, 0.0, 0.0));
        }
    }

    #[test]
    fn manual_resume_cannot_override_native_blockers() {
        let mut event = sys::VgEvent {
            state: sys::VG_SOLID,
            blockers: sys::VG_MANUAL,
            ..sys::VgEvent::default()
        };
        assert_eq!(mode(event), Mode::Paused);
        for blocker in [sys::VG_PRESENTATION, sys::VG_LOCKED, sys::VG_SLEEP, sys::VG_FULLSCREEN] {
            event.blockers = sys::VG_MANUAL | blocker;
            assert_eq!(mode(event), Mode::Blocked);
        }
    }
}
