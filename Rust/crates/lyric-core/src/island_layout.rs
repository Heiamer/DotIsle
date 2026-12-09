//! Geometry for the classic island and for both taskbar edges.
use crate::music_layout::Rect;
/// Tier S 收起胶囊标准尺寸（ColorOS 17 流体设计三档铁律）。
pub const PILL_WIDTH: f64 = 250.;
pub const PILL_SPLIT_WIDTH: f64 = 288.;
pub const PILL_HEIGHT: f64 = 42.;
pub const PILL_RADIUS: f64 = 21.;
/// Tier M / Tier L 展开卡片统一基准宽与圆角。
pub const CARD_WIDTH: f64 = 404.;
/// Tier M 标准活动卡高度（计时、秒表、单条待办、设备电量、天气、通知）。
pub const CARD_HEIGHT_ACTIVITY: f64 = 92.;
/// Tier L 标准展开卡高度（音乐实时歌词、番茄专注、多条待办清单、常驻与功能展开卡）。
pub const CARD_HEIGHT: f64 = 168.;
/// Tier M / Tier L 统一展开圆角半径。
pub const CARD_RADIUS: f64 = 30.;
/// 灵动岛在非任务栏模式下紧贴屏幕顶缘的呼吸间距（3 DIP）。
pub const HARDWARE_TOP_INSET: f64 = 3.;
/// 原地液体拖拽需要卡片下方留出的透明画布（卡片底部到 host 底缘 112 DIP）。
/// 横向已有 ~146 DIP 边距，无需再加宽 host。
pub const DRAG_BOTTOM_MARGIN: f64 = 112.;

fn blend(p: f64, a: f64, b: f64) -> f64 {
    let t = ((p - a) / (b - a)).clamp(0., 1.);
    t * t * (3. - 2. * t)
}
#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Anchor {
    Island,
    TaskbarTop,
    TaskbarBottom,
}

#[derive(Clone, Copy)]
pub struct Layout {
    pub capsule: Rect,
    pub card: Rect,
    pub host: Rect,
    anchor: Anchor,
    taskbar_height: f64,
}
impl Layout {
    /// Host 预留最大高度，切换组件时不需反复重建窗口大小。
    pub fn new(width: f64) -> Self {
        let host = CARD_WIDTH.max(width + 112.);
        Self {
            capsule: Rect::new(24. + (host - width) / 2., 24., width, 40.),
            card: Rect::new(24. + (host - CARD_WIDTH) / 2., 24., CARD_WIDTH, CARD_HEIGHT),
            host: Rect::new(0., 0., host + 48., 24. + CARD_HEIGHT + DRAG_BOTTOM_MARGIN),
            anchor: Anchor::Island,
            taskbar_height: 48.,
        }
    }
    pub fn configure_anchor(&mut self, anchor: Anchor, taskbar_height: f64) {
        self.anchor = anchor;
        self.taskbar_height = taskbar_height.clamp(36., 76.);
        self.sync_vertical();
    }
    pub fn is_taskbar(self) -> bool {
        self.anchor != Anchor::Island
    }
    pub fn anchors_bottom(self) -> bool {
        self.anchor == Anchor::TaskbarBottom
    }
    pub fn sync_vertical(&mut self) {
        if self.is_taskbar() {
            let tb = self.taskbar_height.clamp(36., 76.);
            // 贴合 Windows 11 原生任务栏控件尺寸（48dp 任务栏下约 38dp 高，上下保留 5dp 安全呼吸边距）
            let cap_h = (tb - 10.).clamp(32., 38.);
            let min_host_h = (tb + 12. + self.card.h + 24.).max(332.);
            if self.host.h < min_host_h {
                self.host.h = min_host_h;
            }
            self.capsule.h = cap_h;
            // A3 design: the complete card opens 12 DIP above the taskbar micro-strip
            // (TaskbarBottom) or 12 DIP below it for a top-docked taskbar.
            if self.anchors_bottom() {
                self.capsule.y = self.host.h - tb + (tb - cap_h) / 2.;
                self.card.y = (self.host.h - tb - 12. - self.card.h).max(16.);
            } else {
                self.capsule.y = (tb - cap_h) / 2.;
                self.card.y = tb + 12.;
            }
        } else {
            self.capsule.y = 24.;
            self.card.y = 24.;
        }
    }
    pub fn align_dock(&mut self, capsule_center_x: f64, card_center_x: f64) {
        let cap_x = (capsule_center_x - self.capsule.w / 2.)
            .clamp(8., (self.host.w - self.capsule.w - 8.).max(8.));
        let card_x = (card_center_x - self.card.w / 2.)
            .clamp(12., (self.host.w - self.card.w - 12.).max(12.));
        self.capsule.x = cap_x;
        self.card.x = card_x;
    }
    pub fn reserve_compact(&mut self, max: f64) {
        self.center_host((max + 48.).max(self.host.w));
        self.sync_vertical();
    }
    pub fn center_host(&mut self, width: f64) {
        self.host.w = width;
        self.capsule.x = (width - self.capsule.w) / 2.;
        self.card.x = (width - self.card.w) / 2.;
    }
    pub fn set_compact(&mut self, width: f64, height: f64) {
        let old_center = self.capsule.x + self.capsule.w / 2.;
        self.capsule.w = width;
        self.capsule.h = height;
        if self.is_taskbar() {
            self.capsule.x = (old_center - width / 2.)
                .clamp(8., (self.host.w - width - 8.).max(8.));
        } else {
            self.capsule.x = (self.host.w - width) / 2.;
        }
        self.sync_vertical();
    }
    pub fn morph_shape(self, p: f64, r: f64) -> (Rect, f64) {
        self.morph_shape_with_radii(p, self.capsule.h / 2., r)
    }
    pub fn morph_shape_with_radii(self, p: f64, closed_radius: f64, r: f64) -> (Rect, f64) {
        let over = (p - p.clamp(0., 1.)).clamp(-0.04, 0.04) * 0.4;
        let p = p.clamp(0., 1.);
        let x = blend(p, 0.10, 0.88) + over;
        let y = blend(p, 0.22, 1.) + over;
        let a = self.capsule;
        let b = self.card;
        let arc = (std::f64::consts::PI * p).sin();
        let y_arc = match self.anchor {
            // Both endpoints sit against the same top inset. Lifting above that
            // inset crops the opening contour at the monitor edge.
            Anchor::Island => 0.,
            Anchor::TaskbarTop => 6. * arc,
            Anchor::TaskbarBottom => -6. * arc,
        };
        let rect = Rect::new(
            a.x + (b.x - a.x) * x,
            a.y + (b.y - a.y) * y + y_arc,
            a.w + (b.w - a.w) * x,
            a.h + (b.h - a.h) * y,
        );
        (
            rect,
            (closed_radius.clamp(0., a.h / 2.) + (r - closed_radius.clamp(0., a.h / 2.)) * y)
                .min(rect.w.min(rect.h) / 2.)
                .max(0.),
        )
    }
    pub fn satellite(self) -> Rect {
        Rect::new(
            self.capsule.x + self.capsule.w + 8.,
            self.capsule.y,
            self.capsule.h,
            self.capsule.h,
        )
    }
    pub fn compact_cover(self, scale: f64) -> Rect {
        let round = |v: f64| (v * scale).round_ties_even() / scale;
        Rect::new(
            self.capsule.x + round(7.) + round(3.),
            self.capsule.y + round((self.capsule.h - 24.) / 2.),
            24.,
            24.,
        )
    }
    /// A1 compact optical-glass row: a 30 DIP rounded-square cover with a
    /// 10 DIP inset, replacing the legacy 24 DIP circular thumb.
    pub fn compact_cover_a1(self, scale: f64) -> Rect {
        let round = |v: f64| (v * scale).round_ties_even() / scale;
        Rect::new(
            self.capsule.x + round(10.),
            self.capsule.y + round((self.capsule.h - 30.) / 2.),
            30.,
            30.,
        )
    }
}

/// The single radius rule every collapsed shell (live island, settings-centre
/// preview, satellite host, transition start) must use.
///
/// `None` is the automatic value and means half the shell height. A stored
/// `<= 0`, NaN or infinity is legacy garbage (the retired "胶囊圆角" slider
/// displayed `null` as 0 and committed the knob on a plain click), not a
/// design intent: a zero-radius capsule paints a square, which is the defect
/// this helper exists to prevent. Explicit positive values are capped to the
/// half height so the arc can never exceed the shell.
pub fn capsule_shell_radius(configured: Option<f64>, height: f64) -> f64 {
    let auto = height.max(0.) / 2.;
    match configured {
        Some(value) if value.is_finite() && value > 0. => value.min(auto),
        _ => auto,
    }
}

#[cfg(test)]
mod independent_radius_tests {
    use super::*;
    #[test]
    fn capsule_shell_radius_never_squares_the_pill() {
        // automatic, legacy zero, negative, NaN and infinity all fall back to
        // the pill; no stored value can round the shell to a rectangle.
        assert_eq!(capsule_shell_radius(None, 40.), 20.);
        assert_eq!(capsule_shell_radius(Some(0.), 40.), 20.);
        assert_eq!(capsule_shell_radius(Some(-4.), 40.), 20.);
        assert_eq!(capsule_shell_radius(Some(f64::NAN), 40.), 20.);
        assert_eq!(capsule_shell_radius(Some(f64::INFINITY), 40.), 20.);
        // explicit overrides are honoured but capped by the shell height.
        assert_eq!(capsule_shell_radius(Some(8.), 40.), 8.);
        assert_eq!(capsule_shell_radius(Some(8.), 14.), 7.);
        assert_eq!(capsule_shell_radius(Some(48.), 40.), 20.);
        assert_eq!(capsule_shell_radius(Some(20.), 14.), 7.);
        // a degenerate zero-height shell has no arc to paint.
        assert_eq!(capsule_shell_radius(Some(8.), 0.), 0.);
    }
    #[test]
    fn radii_follow_the_same_geometry_and_remain_independent() {
        let l = Layout::new(260.);
        for closed in [0., 8., 20., 48.] {
            for opened in [8., 30., 48.] {
                let (a, ra) = l.morph_shape_with_radii(0., closed, opened);
                let (b, rb) = l.morph_shape_with_radii(1., closed, opened);
                assert_eq!(a, l.capsule);
                assert_eq!(b, l.card);
                assert_eq!(ra, closed.min(l.capsule.h / 2.));
                assert_eq!(rb, opened);
                for i in 0..100 {
                    let p = i as f64 / 100.;
                    let (shape, r) = l.morph_shape_with_radii(p, closed, opened);
                    assert!(r >= 0. && r <= shape.w.min(shape.h) / 2.);
                    assert_eq!(shape, l.morph_shape(p, opened).0);
                }
            }
        }
    }
    #[test]
    fn taskbar_top_keeps_its_dock_center_after_compact_updates() {
        let mut l = Layout::new(340.);
        l.reserve_compact(720.);
        l.configure_anchor(Anchor::TaskbarTop, 48.);
        l.align_dock(240., 312.);
        for width in [340., 380., 260., 340.] {
            l.set_compact(width, 40.);
            assert!(l.is_taskbar() && !l.anchors_bottom());
            assert_eq!(l.capsule.x + l.capsule.w / 2., 240.);
            assert_eq!(l.capsule.y + l.capsule.h / 2., 24.);
            assert_eq!(l.card.x + l.card.w / 2., 312.);
        }
        assert!(l.card.y >= 48. && l.card.y + l.card.h <= l.host.h);
        for i in 0..=100 {
            let (shape, _) = l.morph_shape(i as f64 / 100., 28.);
            assert!(shape.x >= 0. && shape.y >= 0.);
            assert!(shape.x + shape.w <= l.host.w && shape.y + shape.h <= l.host.h);
        }
    }
    #[test]
    fn taskbar_anchor_clears_top_and_bottom_edges_by_twelve_dips() {
        // Representative Windows taskbar heights (36..76 DIP, 48 DIP at 144
        // DPI). A2/A3 lane does not change the real system taskbar position;
        // these are deterministic bounds checks for both dock directions.
        for tb in [36., 40., 48., 60., 76.] {
            let mut top = Layout::new(260.);
            top.reserve_compact(1920.);
            top.configure_anchor(Anchor::TaskbarTop, tb);
            assert!((top.card.y - (tb + 12.)).abs() < 1e-8, "top bar {tb}");
            assert!(top.card.y + top.card.h <= top.host.h, "top card fits {tb}");
            assert!((top.capsule.y + top.capsule.h / 2. - tb / 2.).abs() < 1e-8);

            let mut bottom = Layout::new(260.);
            bottom.reserve_compact(1920.);
            bottom.configure_anchor(Anchor::TaskbarBottom, tb);
            assert!(
                (bottom.host.h - tb - (bottom.card.y + bottom.card.h) - 12.).abs() < 1e-8,
                "bottom bar {tb}"
            );
            assert!(bottom.card.y >= 0., "bottom card fits {tb}");
            assert!(
                (bottom.capsule.y + bottom.capsule.h / 2. - (bottom.host.h - tb / 2.)).abs() < 1e-8
            );
        }
    }
    #[test]
    fn taskbar_anchor_bottom_grows_upward_inside_host() {
        let mut l = Layout::new(240.);
        l.configure_anchor(Anchor::TaskbarBottom, 48.);
        assert!(l.card.y + l.card.h < l.capsule.y);
        // A3 design: the flyout clears the taskbar work area by exactly 12 DIP.
        assert!((l.host.h - 48. - (l.card.y + l.card.h) - 12.).abs() < 1e-8);
        assert_eq!(l.morph_shape(0., 28.).0, l.capsule);
        let (end, _) = l.morph_shape(1., 28.);
        assert!((end.x - l.card.x).abs() < 1e-8);
        assert!((end.y - l.card.y).abs() < 1e-8);
        for i in 0..=100 {
            let p = i as f64 / 100.;
            let (s, _) = l.morph_shape(p, 28.);
            assert!(s.x >= 0. && s.y >= 0. && s.x + s.w <= l.host.w && s.y + s.h <= l.host.h);
        }
    }
}
