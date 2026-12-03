//! Geometry for the A1 magnetic dock that sits 14 DIP below the expanded music card.
//!
//! The dock is a real interactive module strip, not a painted decoration: every slot
//! below resolves to the same production action the compact island uses. Coordinates
//! stay in DIP; the native window multiplies them by its DPI scale exactly once.
use crate::music_layout::Rect;

pub const DOCK_WIDTH: f64 = 236.;
pub const DOCK_HEIGHT: f64 = 38.;
pub const DOCK_RADIUS: f64 = 19.;
pub const DOCK_GAP: f64 = 14.;
/// The active music pill: icon plus animated level bars.
pub const MUSIC_PILL_WIDTH: f64 = 68.;
/// Reference inset of the active pill inside the dock shell.
pub const MUSIC_PILL_INSET: f64 = 6.;
/// The selected music capsule is 28 DIP tall; the glyph slots stay 26 DIP.
pub const MUSIC_PILL_HEIGHT: f64 = 28.;
pub const SLOT_WIDTH: f64 = 36.;

fn inside_rounded(rect: Rect, radius: f64, x: f64, y: f64) -> bool {
    if !rect.contains(x, y) || radius <= 0. {
        return rect.contains(x, y);
    }
    let r = radius.min(rect.w * 0.5).min(rect.h * 0.5);
    let (cx, cy) = if x < rect.x + r {
        (rect.x + r, if y < rect.y + r { rect.y + r } else { rect.y + rect.h - r })
    } else if x > rect.x + rect.w - r {
        (rect.x + rect.w - r, if y < rect.y + r { rect.y + r } else { rect.y + rect.h - r })
    } else {
        return true;
    };
    (x - cx).powi(2) + (y - cy).powi(2) <= r * r
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum DockAction {
    Music,
    Focus,
    Todo,
    Resident,
    ControlCenter,
    /// Inside the dock shell but between actionable slots: consumes the click and
    /// keeps the card from interpreting it as an outside/collapse click.
    Gap,
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct DockGeometry {
    pub rect: Rect,
    pub music: Rect,
    pub focus: Rect,
    pub todo: Rect,
    pub resident: Rect,
    pub divider: Rect,
    pub control: Rect,
}

impl DockGeometry {
    /// Centre the dock under the card while keeping the measured 14 DIP magnetic gap.
    /// Custom drag positions move the card and the dock follows its live centre.
    pub fn new(card: Rect) -> Self {
        let x = card.x + (card.w - DOCK_WIDTH) * 0.5;
        let y = card.y + card.h + DOCK_GAP;
        let top = y + (DOCK_HEIGHT - 26.) * 0.5;
        let slot = |i: usize| Rect::new(x + MUSIC_PILL_INSET + MUSIC_PILL_WIDTH + 4. + i as f64 * SLOT_WIDTH, top, SLOT_WIDTH, 26.);
        Self {
            rect: Rect::new(x, y, DOCK_WIDTH, DOCK_HEIGHT),
            music: Rect::new(
                x + MUSIC_PILL_INSET,
                y + (DOCK_HEIGHT - MUSIC_PILL_HEIGHT) * 0.5,
                MUSIC_PILL_WIDTH,
                MUSIC_PILL_HEIGHT,
            ),
            focus: slot(0),
            todo: slot(1),
            resident: slot(2),
            divider: Rect::new(x + 190., y + (DOCK_HEIGHT - 14.) * 0.5, 1., 14.),
            control: Rect::new(x + 194., top, 38., 26.),
        }
    }

    /// The bridge is only the visual/logical corridor over the 14 DIP magnetic gap.
    /// It is deliberately not part of the Win32 input region: crossing relies on the
    /// island's existing 1200 ms leave grace, so the transparent gap stays click-through.
    pub fn bridge(card: Rect) -> Rect {
        Rect::new(
            card.x + (card.w - DOCK_WIDTH) * 0.5,
            card.y + card.h,
            DOCK_WIDTH,
            DOCK_GAP,
        )
    }

    /// Resolve a DIP point. `None` means pass-through to the desktop; `Gap` is an
    /// inside-the-shell non-action so clicks never fall through to the card beneath.
    pub fn hit(&self, x: f64, y: f64) -> Option<DockAction> {
        // The Win32 input region is the same rounded pill. Hit testing must agree,
        // otherwise the square corner outside the visible pill would eat a click.
        if !inside_rounded(self.rect, self.rect.h * 0.5, x, y) {
            return None;
        }
        if self.music.contains(x, y) {
            Some(DockAction::Music)
        } else if self.focus.contains(x, y) {
            Some(DockAction::Focus)
        } else if self.todo.contains(x, y) {
            Some(DockAction::Todo)
        } else if self.resident.contains(x, y) {
            Some(DockAction::Resident)
        } else if self.control.contains(x, y) {
            Some(DockAction::ControlCenter)
        } else {
            Some(DockAction::Gap)
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn card() -> Rect {
        Rect::new(24., 24., 476., 192.)
    }

    #[test]
    fn dock_is_centred_fourteen_dip_below_the_card() {
        for (x, y, w, h) in [(24., 24., 476., 192.), (-130., 58., 476., 240.), (900., 100., 592., 264.)] {
            let g = DockGeometry::new(Rect::new(x, y, w, h));
            assert_eq!((g.rect.w, g.rect.h), (236., 38.));
            assert!((g.rect.x + g.rect.w / 2. - (x + w / 2.)).abs() < 1e-9);
            assert_eq!(g.rect.y, y + h + 14.);
            assert_eq!(g.rect.x, x + (w - 236.) / 2.);
        }
    }

    #[test]
    fn every_slot_resolves_to_its_real_action_and_gap_stays_inside() {
        let g = DockGeometry::new(card());
        let centre = |r: Rect| (r.x + r.w / 2., r.y + r.h / 2.);
        for (rect, action) in [
            (g.music, DockAction::Music),
            (g.focus, DockAction::Focus),
            (g.todo, DockAction::Todo),
            (g.resident, DockAction::Resident),
            (g.control, DockAction::ControlCenter),
        ] {
            let (x, y) = centre(rect);
            assert_eq!(g.hit(x, y), Some(action));
        }
        assert_eq!(g.hit(g.divider.x, g.divider.y + 2.), Some(DockAction::Gap));
        assert_eq!(g.hit(g.rect.x + 2., g.rect.y + g.rect.h * 0.5), Some(DockAction::Gap));
        // Rounded-out corners are transparent to the desktop, exactly like the region.
        assert_eq!(g.hit(g.rect.x + 1., g.rect.y + 1.), None);
        assert_eq!(g.hit(g.rect.x + 1., g.rect.y + g.rect.h - 1.), None);
        assert_eq!(g.hit(g.rect.x - 1., g.rect.y + 1.), None);
        assert_eq!(g.hit(g.rect.x + g.rect.w, g.rect.y + 1.), None);
        assert_eq!(g.hit(g.rect.x + 1., g.rect.y + g.rect.h), None);
    }

    #[test]
    fn actionable_slots_are_disjoint_inside_the_shell_and_clear_the_divider() {
        let g = DockGeometry::new(card());
        let rects = [g.music, g.focus, g.todo, g.resident, g.divider, g.control];
        for (i, a) in rects.iter().enumerate() {
            assert!(a.x >= g.rect.x && a.x + a.w <= g.rect.x + g.rect.w);
            assert!(a.y >= g.rect.y && a.y + a.h <= g.rect.y + g.rect.h);
            for b in &rects[i + 1..] {
                let overlap = a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
                assert!(!overlap, "{a:?} overlaps {b:?}");
            }
        }
        assert!(g.control.x > g.divider.x + g.divider.w);
        assert_eq!(g.divider.w, 1.);
        assert_eq!(g.divider.h, 14.);
    }

    #[test]
    fn the_active_music_pill_matches_the_reference_inset_and_height() {
        let g = DockGeometry::new(card());
        assert_eq!((g.music.w, g.music.h), (68., 28.));
        assert_eq!(g.music.x - g.rect.x, 6.);
        assert_eq!((g.music.y - g.rect.y) * 2. + g.music.h, DOCK_HEIGHT);
        assert_eq!(g.focus.x + g.focus.w * 0.5 - g.rect.x, 96.);
    }

    #[test]
    fn bridge_touches_card_and_dock_without_leaving_the_host() {
        for card in [Rect::new(24., 24., 476., 192.), Rect::new(24., 24., 476., 240.)] {
            let bridge = DockGeometry::bridge(card);
            let dock = DockGeometry::new(card);
            assert_eq!(bridge.y, card.y + card.h);
            assert_eq!(bridge.y + bridge.h, dock.rect.y);
            assert_eq!(bridge.x, dock.rect.x);
            assert_eq!(bridge.w, dock.rect.w);
        }
    }

    #[test]
    fn a_one_dip_pointer_path_crosses_the_gap_and_returns_real_actions() {
        let g = DockGeometry::new(card());
        let bridge = DockGeometry::bridge(card());
        let x = g.music.x + g.music.w / 2.;
        let mut y = bridge.y;
        assert!(bridge.contains(x, y));
        y += 6.9;
        assert!(bridge.contains(x, y));
        y = g.music.y + 1.;
        assert_eq!(g.hit(x, y), Some(DockAction::Music));
    }
}
