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
