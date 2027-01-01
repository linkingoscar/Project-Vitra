#![forbid(unsafe_code)]

mod desktop_store;
mod dock;
mod editing;
mod materials;
mod startup;

use materials::Profiles;
use std::process::ExitCode;
use vitra_core::{Action, Command, Controller, Mode, Preset};
use vitra_sys as sys;

fn encode(request: Command, profiles: &Profiles) -> Result<sys::VgCmd, i32> {
    let material = profiles.get(request.preset);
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

fn drive(
    host: &mut sys::Host, solid: bool, mut dock: Option<dock::Dock>, mut startup: startup::Startup,
) -> Result<(), i32> {
    let mut editor = editing::Editor::open(host, dock.is_some())?;
    let mut controller = Controller::with_preset(solid || editor.safe_start(), editor.saved.selected);
    let mut visibility = editor.saved.dock.map(|s| dock::autohide::AutoHide::start(s.visibility));
    let mut retry = false;
    loop {
        // The native host wakes this wait for state, input, responses and
        // shutdown. Keep a slow watchdog and bound retries under backpressure.
        let wait = visibility.as_ref().and_then(|v| v.wait_ms()).unwrap_or(5_000);
        let wait = if retry { wait.min(200) } else { wait };
        retry = false;
        // Receipts can arrive before the corresponding state. Drain queued
        // notifications before deciding what the most recent user choice means.
        for i in 0..32 {
            let event = match host.poll(if i == 0 { wait } else { 0 }) {
                Ok(Some(event)) => event,
                Ok(None) => break,
                Err(sys::VG_CLOSING) => return Ok(()),
                Err(code) => return Err(code),
            };
            match event.kind {
                sys::VG_DOCK_ACTIVITY if visibility.is_some() => {} // Read the latest sample after draining.
                sys::VG_DOCK_CHANGED | sys::VG_DOCK_EDIT => {
                    let model = dock.as_mut().ok_or(sys::VG_VERSION)?;
                    let edit = (event.kind == sys::VG_DOCK_EDIT).then_some(event.reason);
                    match model.update(host, edit) {
                        Ok(()) | Err(sys::VG_EXPIRED) => {}
                        Err(sys::VG_CLOSING) => return Ok(()),
                        Err(code) => return Err(code),
                    }
                }
                sys::VG_STATE => {
                    startup.ready();
                    controller.state(event.epoch, mode(event));
                    editor.state(event.epoch, mode(event));
                }
                sys::VG_MATERIAL => editor.handle(host, &mut controller, event)?,
                sys::VG_INTENT => match event.reason {
                    sys::VG_WANT_CLEAR => controller.choose(event.epoch, Preset::Clear),
                    sys::VG_WANT_FROST => controller.choose(event.epoch, Preset::Frost),
                    _ => {}
                },
                sys::VG_APPLIED | sys::VG_REJECTED | sys::VG_QUIESCED | sys::VG_FAULT => {
                    controller.receipt(event.seq);
                    editor.receipt(host, &mut controller, event)?;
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
        if let Some(policy) = &mut visibility {
            policy.tick(host)?;
        }
        if editor.busy() {
            continue;
        }
        if let Some(request) = controller.command() {
            match host.submit(encode(request, &editor.saved)?) {
                Ok(()) => controller.accepted(),
                Err(sys::VG_BUSY) => retry = true,
                Err(sys::VG_EXPIRED) => controller.expired(),
                Err(sys::VG_CLOSING) => return Ok(()),
                Err(code) => return Err(code),
            }
        }
    }
}

fn run(with_dock: bool) -> Result<(), i32> {
    // Scope the startup journal itself. An ambiguous main can still run
    // solid with in-memory defaults. An unidentified satellite must exit.
    if with_dock {
        if !sys::prepare_displays() { return Err(sys::VG_FAILED); }
        // A second invocation cannot clear a pending startup or apply
        // command-line options to a running instance.
        if sys::display_key() == 0 && !sys::claim_dock_instance()? { return Ok(()); }
    }
    // Inspect before Startup creates its lock and pending marker.
    let desktop = with_dock.then(desktop_store::discover).flatten();
    let flag = |name: &str| std::env::args_os().skip(1).any(|arg| arg == name);
    let Some(startup) = startup::Startup::begin(with_dock, flag("--safe-mode")) else {
        return Ok(());
    };
    let dock = with_dock.then(dock::Dock::load);
    if let (Some(desktop), Some(model)) = (desktop, &dock) {
        desktop.install(startup.solid || model.safe_start);
    }
    let solid = startup.solid || flag("--solid") || sys::display_key() != 0
        || dock.as_ref().is_some_and(|d| d.safe_start);
    let mut host = match &dock {
        Some(model) => model.start()?,
        None => sys::Host::create()?,
    };
    let result = drive(&mut host, solid, dock, startup);
    loop {
        match host.close(2_000) {
            Ok(()) => return result,
            Err((owner, sys::VG_TIMEOUT)) => host = owner,
            Err((_, code)) => return Err(code),
        }
    }
}

pub fn run_app(with_dock: bool) -> ExitCode {
    match run(with_dock) {
        Ok(()) => ExitCode::SUCCESS,
        Err(code) => {
            eprintln!("Vitra host error {code}");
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
            }, &Profiles::defaults(false))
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
