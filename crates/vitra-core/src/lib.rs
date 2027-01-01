//! Capture policy and optical settings, independent of Win32 and the ABI.
#![forbid(unsafe_code)]

pub mod dock;
pub mod grouping;
pub mod launcher {
    pub mod answer;
    pub mod search;
}
pub mod positioning;
pub mod regions;
pub mod taskbar;
pub mod tray;
pub mod visibility;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Preset {
    Clear,
    Frost,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Material {
    pub transparency: f32,
    pub blur: f32,
    pub refraction: f32,
    pub highlight: f32,
    pub dispersion: f32,
    pub radius: f32,
    pub edge: f32,
    pub shadow: f32,
    pub tint_rgb: u32,
}

impl Material {
    pub fn valid(&self) -> bool {
        // Range checks also reject NaN and infinities. Lengths are in DIP.
        [
            self.transparency,
            self.blur,
            self.highlight,
            self.dispersion,
            self.shadow,
        ]
        .iter()
        .all(|v| (0.0..=1.0).contains(v))
            && (0.0..=24.0).contains(&self.refraction)
            && (0.0..=64.0).contains(&self.radius)
            && (1.0..=24.0).contains(&self.edge)
            && self.tint_rgb <= 0xff_ffff
    }
}

impl Preset {
    pub fn material(self) -> Material {
        let frost = self == Self::Frost;
        Material {
            transparency: if frost { 0.67 } else { 0.895 },
            blur: if frost { 0.8 } else { 0.045 },
            refraction: if frost { 0.0 } else { 19.0 },
            highlight: if frost { 0.4 } else { 0.84 },
            dispersion: if frost { 0.0 } else { 0.17 },
            radius: 38.0,
            edge: 21.0,
            shadow: 0.5,
            tint_rgb: 0xad_d6_ff,
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Mode {
    Solid,
    Paused,
    Live,
    Changing,
    Blocked,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Action {
    AskConsent,
    KeepSolid,
    Apply,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Command {
    pub seq: u64,
    pub epoch: u64,
    pub action: Action,
    pub preset: Preset,
}

#[derive(Clone, Copy)]
enum Choice {
    Solid,
    Glass(Preset),
}

/// Only a new user choice or the initial normal launch can request consent.
/// A recovered device, an unblocked desktop or a late receipt never does.
pub struct Controller {
    solid_start: bool,
    startup: Preset,
    state: Option<(u64, Mode)>,
    pending: Option<(u64, Choice)>,
    next_seq: u64,
    in_flight: Option<u64>,
    closed: bool,
}

impl Controller {
    pub fn new(solid_start: bool) -> Self {
        Self::with_preset(solid_start, Preset::Clear)
    }

    pub fn with_preset(solid_start: bool, startup: Preset) -> Self {
        Self {
            solid_start,
            startup,
            state: None,
            pending: None,
            next_seq: 1,
            in_flight: None,
            closed: false,
        }
    }

    pub fn state(&mut self, epoch: u64, mode: Mode) {
        if self.closed || self.state.is_some_and(|(e, _)| e > epoch) {
            return;
        }
        if self.state.is_none() && mode == Mode::Solid && self.pending.is_none() {
            let choice = if self.solid_start {
                Choice::Solid
            } else {
                Choice::Glass(self.startup)
            };
            self.pending = Some((epoch, choice));
        }
        self.state = Some((epoch, mode));
        self.pending = self
            .pending
            .filter(|(e, _)| *e > epoch || (*e == epoch && mode != Mode::Blocked));
    }

    pub fn choose(&mut self, epoch: u64, preset: Preset) {
        if self.closed
            || self.state.is_some_and(|(e, mode)| {
                epoch < e || (epoch == e && mode == Mode::Blocked)
            })
            || self.pending.is_some_and(|(e, _)| epoch < e)
        {
            return;
        }
        self.pending = Some((epoch, Choice::Glass(preset)));
    }

    /// Peek without consuming the request. Backpressure leaves it replaceable.
    pub fn command(&self) -> Option<Command> {
        if self.closed || self.in_flight.is_some() {
            return None;
        }
        let (epoch, mode) = self.state?;
        let (requested, choice) = self.pending?;
        if epoch != requested {
            return None;
        }
        let (action, preset) = match (mode, choice) {
            (_, Choice::Solid) => (Action::KeepSolid, Preset::Clear),
            (Mode::Solid | Mode::Paused, Choice::Glass(preset)) => (Action::AskConsent, preset),
            (Mode::Live, Choice::Glass(preset)) => (Action::Apply, preset),
            (Mode::Changing | Mode::Blocked, _) => return None,
        };
        Some(Command {
            seq: self.next_seq,
            epoch,
            action,
            preset,
        })
    }

    /// The editor shares the monotonic command stream, but cannot request
    /// consent, consume a preset choice or acquire a new capture session.
    pub fn material_command(&mut self, epoch: u64, preset: Preset) -> Option<Command> {
        self.settings_command(epoch, preset, false)
    }

    pub fn settings_command(&mut self, epoch: u64, preset: Preset, dock: bool) -> Option<Command> {
        let (current, mode) = self.state?;
        let editable = mode == Mode::Live || (dock && matches!(mode, Mode::Solid | Mode::Paused));
        if self.closed || self.pending.is_some() || self.in_flight.is_some()
            || current != epoch || !editable
        {
            return None;
        }
        let seq = self.next_seq;
        self.next_seq += 1;
        Some(Command { seq, epoch, action: Action::Apply, preset })
    }

    pub fn accepted(&mut self) {
        self.pending = None;
        self.in_flight = Some(self.next_seq);
        self.next_seq += 1;
    }

    pub fn expired(&mut self) {
        self.pending = None;
    }

    pub fn receipt(&mut self, seq: u64) {
        // Settle even an old epoch by sequence, without adopting its state.
        if self.in_flight == Some(seq) {
            self.in_flight = None;
        }
    }

    pub fn fault(&mut self, epoch: u64) {
        if self.pending.is_some_and(|(e, _)| e <= epoch) {
            self.expired();
        }
    }

    pub fn close(&mut self) {
        self.closed = true;
        self.pending = None;
    }
}
