//! Settings edits have no capture privileges. The UI posts value snapshots,
//! the controller owns the file transaction, and presentation is the commit fence.
use crate::materials::{DockStyle, Draft, Profiles, Store};
use crate::{encode, sys, Action, Command, Controller, Mode, Preset};

struct Pending {
    ticket: u64,
    mode: Mode,
    request: Command,
    original: Preset,
    reason: u32,
    write: Option<(Profiles, Draft)>,
}

pub(crate) struct Editor {
    store: Store,
    pub saved: Profiles,
    // Only an optical edit owns the displayed preset. Undoing a visibility
    // shortcut must not switch a live lens to a different preset.
    undo: Option<(Profiles, Option<Preset>)>,
    pending: Option<Pending>,
}

impl From<DockStyle> for sys::VgDockStyle {
    fn from(s: DockStyle) -> Self {
        Self {
            alignment: s.alignment, icon_dip: s.icon_dip, spacing: s.spacing,
            margin: s.margin, intensity: s.intensity, visibility: s.visibility, theme: s.theme,
            edge: s.edge, window_behavior: s.window_behavior,
        }
    }
}

impl From<sys::VgDockStyle> for DockStyle {
    fn from(s: sys::VgDockStyle) -> Self {
        Self {
            alignment: s.alignment, icon_dip: s.icon_dip, spacing: s.spacing,
            margin: s.margin, intensity: s.intensity, visibility: s.visibility, theme: s.theme,
            edge: s.edge, window_behavior: s.window_behavior,
        }
    }
}

fn edited(mut profiles: Profiles, preset: Preset, values: sys::VgCmd) -> Option<Profiles> {
    let mut material = profiles.get(preset);
    material.transparency = values.transparency;
    material.blur = values.blur;
    material.refraction = values.refraction;
    material.highlight = values.highlight;
    material.dispersion = values.dispersion;
    material.radius = values.radius;
    profiles.set(preset, material);
    profiles.valid().then_some(profiles)
}

fn draft(
    mut next: Profiles, mode: Mode, reason: u32, preset: Preset, values: sys::VgCmd, style: sys::VgDockStyle,
) -> Option<Profiles> {
    if reason == sys::VG_EDIT_VISIBILITY {
        // The menu owns one field. A delayed shortcut cannot replace a newer
        // theme, layout or optical selection with its older UI snapshot.
        next.dock.as_mut()?.visibility = style.visibility;
    } else {
        if let Some(dock) = &mut next.dock { *dock = style.into(); }
        if mode == Mode::Live { return edited(next, preset, values); }
    }
    // Solid Dock edits must not replace saved optics or select a preset.
    next.valid().then_some(next)
}

impl Editor {
    pub fn open(host: &mut sys::Host, dock: bool) -> Result<Self, i32> {
        let defaults = Profiles::defaults(dock);
        let cmd = |preset| encode(Command { seq: 1, epoch: 0, action: Action::Apply, preset }, &defaults);
        host.material_defaults(cmd(Preset::Clear)?, cmd(Preset::Frost)?)?;
        let (store, saved) = Store::open(dock);
        if let Some(style) = saved.dock {
            host.saved_style(style.into())?;
        }
        Ok(Self { store, saved, undo: None, pending: None })
    }

    pub fn busy(&self) -> bool {
        self.pending.is_some()
    }

    pub fn safe_start(&self) -> bool {
        self.store.safe_start
    }

    pub fn state(&mut self, epoch: u64, mode: Mode) {
        if self.pending.as_ref().is_some_and(|p| p.request.epoch != epoch || mode != p.mode) {
            self.pending = None; // Drop the draft and writer lock on session revocation.
        }
    }

    pub fn handle(
        &mut self, host: &mut sys::Host, controller: &mut Controller, event: sys::VgEvent,
    ) -> Result<(), i32> {
        let (values, style) = match host.settings_read(event.seq) {
            Ok(values) => values,
            Err(sys::VG_EXPIRED) => return Ok(()),
            Err(code) => return Err(code),
        };
        let original = match values.preset {
            sys::VG_CLEAR => Preset::Clear,
            sys::VG_FROST => Preset::Frost,
            _ => return Err(sys::VG_INVALID),
        };
        let mode = crate::mode(event);
        let dock = self.saved.dock.is_some();
        let Some(mut request) = controller.settings_command(event.epoch, original, dock) else {
            return host.material_finish(event.seq, false);
        };
        let proposal = || draft(self.saved, mode, event.reason, original, values, style);
        let next = match event.reason {
            sys::VG_EDIT_PREVIEW => {
                let Some(next) = proposal() else { return Ok(()) };
                let mut cmd = encode(request, &next)?;
                cmd.op = sys::VG_PREVIEW;
                return match host.submit_settings(cmd, next.dock.map(Into::into)) {
                    Err(sys::VG_EXPIRED | sys::VG_BUSY) => Ok(()),
                    result => result,
                };
            }
            sys::VG_EDIT_CANCEL => None,
            sys::VG_EDIT_APPLY | sys::VG_EDIT_VISIBILITY => proposal(),
            sys::VG_EDIT_UNDO => match self.undo {
                Some((previous, displayed)) => {
                    request.preset = displayed.unwrap_or(original);
                    Some(previous)
                }
                None => return host.material_finish(event.seq, false),
            },
            _ => return Err(sys::VG_VERSION),
        };
        // A failed stage takes the same render path as cancel. The UI waits
        // for restoration of the actual frame before displaying the error.
        let write = next.and_then(|n| self.store.stage(&self.saved, &n).ok().map(|d| (n, d)));
        if write.is_none() { request.preset = original; }
        self.submit(host, Pending { ticket: event.seq, mode, request, original, reason: event.reason, write })
    }

    fn submit(&mut self, host: &mut sys::Host, pending: Pending) -> Result<(), i32> {
        let target = pending.write.as_ref().map_or(&self.saved, |(n, _)| n);
        match host.submit_settings(encode(pending.request, target)?, target.dock.map(Into::into)) {
            Ok(()) => {
                self.pending = Some(pending);
                Ok(())
            }
            Err(sys::VG_EXPIRED | sys::VG_BUSY) => host.material_finish(pending.ticket, false),
            Err(code) => Err(code),
        }
    }

    pub fn receipt(
        &mut self, host: &mut sys::Host, controller: &mut Controller, event: sys::VgEvent,
    ) -> Result<(), i32> {
        if !self.pending.as_ref().is_some_and(|p| p.request.seq == event.seq) {
            return Ok(());
        }
        let mut pending = self.pending.take().unwrap();
        if event.kind != sys::VG_APPLIED || event.epoch != pending.request.epoch
            || crate::mode(event) != pending.mode
        {
            return host.material_finish(pending.ticket, false);
        }
        let Some((next, draft)) = pending.write.take() else {
            return host.material_finish(pending.ticket, pending.reason == sys::VG_EDIT_CANCEL);
        };
        if draft.commit().is_err() {
            // Disk replacement can still fail after a successful render.
            // Re-submit the last committed optics with a fresh sequence.
            let Some(request) = controller.settings_command(event.epoch, pending.original, self.saved.dock.is_some()) else {
                return host.material_finish(pending.ticket, false);
            };
            pending.request = request;
            return self.submit(host, pending);
        }
        if pending.reason == sys::VG_EDIT_UNDO {
            self.undo = None;
        } else if next != self.saved {
            let changed_optics = pending.mode == Mode::Live && pending.reason == sys::VG_EDIT_APPLY;
            self.undo = Some((self.saved, changed_optics.then_some(pending.original)));
        }
        self.saved = next;
        if let Some(style) = next.dock {
            // Only a committed change may retract the Dock or change its restore point.
            host.saved_style(style.into())?;
        }
        host.material_finish(pending.ticket, true)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn theme_roundtrips_without_shortcuts_or_solid_edits_changing_optics() {
        let mut saved = Profiles::defaults(true);
        saved.selected = Preset::Frost;
        let mut style = DockStyle { theme: 1, icon_dip: 61, edge: 2, window_behavior: 2, ..DockStyle::default() };
        let input = sys::VgCmd { blur: f32::NAN, ..sys::VgCmd::default() };
        let next = draft(saved, Mode::Paused, sys::VG_EDIT_APPLY, Preset::Clear, input, style.into()).unwrap();
        saved.dock = Some(style);
        assert_eq!(next, saved);
        let shortcut = DockStyle { visibility: sys::DOCK_AUTO, ..DockStyle::default() };
        let toggled = draft(next, Mode::Live, sys::VG_EDIT_VISIBILITY, Preset::Clear, input, shortcut.into()).unwrap();
        style.visibility = sys::DOCK_AUTO;
        saved.dock = Some(style);
        assert_eq!(toggled, saved);
        style.theme = 3;
        assert!(draft(saved, Mode::Solid, sys::VG_EDIT_APPLY, Preset::Frost, input, style.into()).is_none());
    }

    #[test]
    fn solid_settings_are_dock_only_and_never_resume_capture() {
        let mut controller = Controller::new(true);
        controller.state(1, Mode::Solid);
        controller.accepted();
        controller.receipt(1);
        for mode in [Mode::Solid, Mode::Paused, Mode::Changing, Mode::Blocked] {
            controller.state(2, mode);
            assert!(controller.material_command(2, Preset::Clear).is_none());
            let request = controller.settings_command(2, Preset::Clear, true);
            if matches!(mode, Mode::Solid | Mode::Paused) {
                let cmd = encode(request.unwrap(), &Profiles::defaults(true)).unwrap();
                assert_eq!((cmd.op, cmd.flags), (sys::VG_APPLY, 0));
            } else {
                assert!(request.is_none());
            }
        }
    }

    #[test]
    fn edits_share_sequence_but_cannot_resume_or_replace_consent() {
        let mut controller = Controller::with_preset(false, Preset::Frost);
        controller.state(7, Mode::Solid);
        assert!(controller.material_command(7, Preset::Clear).is_none());
        let consent = controller.command().unwrap();
        assert_eq!((consent.action, consent.preset), (Action::AskConsent, Preset::Frost));
        controller.accepted();
        controller.state(8, Mode::Live);
        assert!(controller.material_command(8, Preset::Clear).is_none());
        controller.receipt(consent.seq);
        assert!(controller.material_command(7, Preset::Frost).is_none());
        let preview = controller.material_command(8, Preset::Frost).unwrap();
        assert_eq!((preview.seq, preview.action), (consent.seq + 1, Action::Apply));
        controller.choose(8, Preset::Clear);
        assert!(controller.material_command(8, Preset::Frost).is_none());
        assert_eq!(controller.command().unwrap().seq, preview.seq + 1);
        controller.state(9, Mode::Blocked);
        assert!(controller.material_command(9, Preset::Frost).is_none());
    }

    #[test]
    fn edits_only_change_visible_fields_and_preserve_the_other_preset() {
        let saved = Profiles::defaults(true);
        let values = sys::VgCmd {
            radius: 16.0, transparency: 0.83, tint_rgb: 0, edge: 0.0,
            ..sys::VgCmd::default()
        };
        let next = edited(saved, Preset::Frost, values).unwrap();
        assert_eq!(next.clear, saved.clear);
        assert_eq!(next.frost.edge, saved.frost.edge);
        assert_eq!(next.frost.tint_rgb, saved.frost.tint_rgb);
        assert_eq!((next.selected, next.frost.radius), (Preset::Frost, 16.0));
        let invalid = sys::VgCmd { refraction: 2.0, ..values };
        assert!(edited(saved, Preset::Frost, invalid).is_none());
        assert!(edited(saved, Preset::Clear, sys::VgCmd { blur: f32::NAN, ..values }).is_none());
    }
}
