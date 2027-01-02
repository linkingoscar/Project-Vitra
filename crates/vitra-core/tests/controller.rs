use vitra_core::{Action, Controller, Mode, Preset};

#[test]
fn startup_waits_for_state_and_solid_never_prompts_on_retry() {
    for solid in [true, false] {
        let mut c = Controller::new(solid);
        assert_eq!(c.command(), None);
        c.state(1, Mode::Solid);
        let first = c.command().unwrap();
        let expected = if solid { Action::KeepSolid } else { Action::AskConsent };
        assert_eq!((first.action, first.seq, first.epoch), (expected, 1, 1));
        // Another state notification while the queue is full.
        c.state(1, Mode::Solid);
        assert_eq!(c.command(), Some(first));
        c.accepted();
        c.receipt(first.seq);
        c.state(2, Mode::Solid);
        assert_eq!(c.command(), None);
    }
}

#[test]
fn presentation_fullscreen_and_unlock_cannot_restart_capture() {
    let mut c = Controller::new(false);
    c.state(1, Mode::Live);
    c.choose(1, Preset::Frost);
    assert_eq!(c.command().unwrap().action, Action::Apply);
    c.state(2, Mode::Blocked); // Presentation.
    c.state(3, Mode::Blocked); // Full screen.
    c.choose(3, Preset::Clear);
    c.state(4, Mode::Paused);
    c.state(1, Mode::Live);
    c.choose(1, Preset::Frost);
    assert_eq!(c.command(), None);
    c.choose(4, Preset::Clear);
    assert_eq!(c.command().unwrap().action, Action::AskConsent);
}

#[test]
fn stale_ack_only_settles_its_sequence_and_latest_choice_wins() {
    let mut c = Controller::new(false);
    c.state(8, Mode::Solid);
    c.accepted();
    c.state(9, Mode::Changing);
    c.choose(9, Preset::Clear);
    c.choose(9, Preset::Frost);
    c.state(9, Mode::Live);
    c.receipt(42);
    c.fault(8);
    assert_eq!(c.command(), None);
    c.receipt(1);
    let cmd = c.command().unwrap();
    assert_eq!((cmd.seq, cmd.epoch), (2, 9));
    assert_eq!((cmd.action, cmd.preset), (Action::Apply, Preset::Frost));
}

#[test]
fn no_replay_after_fault_or_expiration_and_close_is_final() {
    let mut c = Controller::new(false);
    c.state(3, Mode::Paused);
    assert_eq!(c.command(), None);
    c.choose(3, Preset::Frost);
    c.expired();
    c.state(4, Mode::Paused);
    assert_eq!(c.command(), None);
    c.choose(4, Preset::Clear);
    c.fault(4);
    c.state(5, Mode::Solid);
    assert_eq!(c.command(), None);
    c.choose(6, Preset::Clear);
    assert_eq!(c.command(), None);
    c.state(6, Mode::Paused);
    assert_eq!(c.command().unwrap().action, Action::AskConsent);
    c.close();
    c.choose(7, Preset::Clear);
    c.state(7, Mode::Solid);
    assert_eq!(c.command(), None);
}

#[test]
fn preview_bounds_reject_nonfinite_values_without_modifying_the_preset() {
    let clear = Preset::Clear.material();
    let frost = Preset::Frost.material();
    assert!(clear.valid() && frost.valid());
    assert_eq!((frost.refraction, frost.dispersion), (0.0, 0.0));
    let mut preview = clear;
    for bad in [f32::NAN, f32::INFINITY, f32::NEG_INFINITY, -0.1, 1.01] {
        preview.blur = bad;
        assert!(!preview.valid());
    }
    preview.blur = 0.4;
    preview.refraction = 24.0;
    preview.radius = 64.0;
    assert!(preview.valid());
    preview.edge = 0.0;
    assert!(!preview.valid());
    preview.edge = 1.0;
    preview.tint_rgb = 0x0100_0000;
    assert!(!preview.valid());
    assert_eq!(Preset::Clear.material(), clear);
}

#[test]
fn protection_interleavings() {
    use std::{env, fs::OpenOptions, io::Write, path::PathBuf};

    // The prefix forces Busy -> admission -> F4 -> stale completion, a real
    // grant, and interruptions in flight even if the random suffix changes.
    let prefix = b"R5BS4L5U5SG5BSG5SD5ST5SRL";
    let events = b"555BBSSSGG44UUUDTLLR";
    let mut trace = Vec::new();
    for seed in 1u32..=10 {
        let mut random = seed;
        let mut c = Controller::new(true);
        let (mut epoch, mut accepted, mut retired) = (0, None, 0);
        let mut blocked = false;
        for step in 0..1000 {
            random = random.wrapping_mul(1664525).wrapping_add(1013904223);
            let event = prefix.get(step).copied().unwrap_or(events[(random >> 16) as usize % events.len()]);
            let before = c.command();
            let where_ = (seed, step, event as char);
            match event {
                b'R' => {
                    c.close();
                    c.choose(epoch, Preset::Frost);
                    assert_eq!(c.command(), None, "{where_:?}");
                    c = Controller::new(true);
                    epoch = 1;
                    blocked = false;
                    accepted = None;
                    c.state(epoch, Mode::Solid);
                    let startup = c.command().expect("solid restart");
                    assert_eq!(startup.action, Action::KeepSolid, "{where_:?}");
                    c.accepted();
                    retired = startup.seq;
                    c.receipt(retired);
                    c.state(epoch, Mode::Paused);
                }
                b'5' => c.choose(epoch, Preset::Clear),
                b'B' => {} // VG_BUSY: no accepted() and no retry loop.
                b'S' => if let Some(cmd) = before {
                    c.accepted();
                    accepted = Some(cmd.seq);
                },
                b'G' => if let Some(seq) = accepted.take() {
                    assert!(!blocked, "{where_:?}");
                    c.receipt(seq);
                    retired = seq;
                    c.state(epoch, Mode::Live);
                },
                b'4' | b'D' | b'T' => {
                    // Presentation, device loss and topology invalidation
                    // all revoke. Neither fault can release presentation.
                    blocked |= event == b'4';
                    c.fault(epoch);
                    epoch += 1;
                    c.state(epoch, if blocked { Mode::Blocked } else { Mode::Paused });
                    if let Some(seq) = accepted.take() {
                        c.receipt(seq);
                        retired = seq;
                    }
                }
                b'U' if blocked => {
                    blocked = false;
                    epoch += 1;
                    c.state(epoch, Mode::Paused);
                }
                b'U' => {}
                b'L' => {
                    c.receipt(retired);
                    c.state(epoch - 1, Mode::Live);
                    c.choose(epoch - 1, Preset::Frost);
                    c.fault(epoch - 1);
                }
                _ => unreachable!(),
            }
            let next = c.command();
            if blocked || accepted.is_some() || matches!(event, b'R' | b'4' | b'D' | b'T') {
                assert_eq!(next, None, "{where_:?}");
            }
            if matches!(event, b'B' | b'L') {
                assert_eq!(next, before, "{where_:?}");
            }
            let (action, seq) = match next {
                Some(cmd) => {
                    assert_eq!((cmd.epoch, cmd.preset), (epoch, Preset::Clear), "{where_:?}");
                    (match cmd.action {
                        Action::AskConsent => 'Q',
                        Action::Apply => 'A',
                        Action::KeepSolid => panic!("second startup {where_:?}"),
                    }, cmd.seq)
                }
                None => ('-', 0),
            };
            writeln!(trace, "{seed} {step} {} {epoch} {action} {seq}", event as char).unwrap();
        }
    }
    if env::var("VITRA_I9_TRACE").as_deref() == Ok("1") {
        let dir = PathBuf::from(env::var_os("VITRA_NATIVE_DIR").expect("missing native test directory"));
        assert!(dir.is_absolute());
        OpenOptions::new().write(true).create_new(true).open(dir.join("i9-r1.trace")).unwrap()
            .write_all(&trace).unwrap();
    }
}
