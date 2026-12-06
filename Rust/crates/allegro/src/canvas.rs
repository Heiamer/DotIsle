//! 单显示器全屏合批透明画布规划器：按显示器分组、命中测试与精准点击穿透区域合并。
use crate::{snap::Rect2D, stack::StackManager};
use dotisle_domain::desktop_widgets::Placement;

/// 单台显示器的物理与逻辑几何描述。
#[derive(Clone, Debug, PartialEq)]
pub struct MonitorDesc {
    pub key: String,
    pub primary: bool,
    pub screen: (i32, i32, i32, i32),
    // Work area in virtual desktop physical pixels.
    pub phys_x: i32,
    pub phys_y: i32,
    pub phys_w: u32,
    pub phys_h: u32,
    pub scale: f64,
}

impl MonitorDesc {
    pub fn work_rect(&self) -> Rect2D {
        Rect2D::new(
            0.,
            0.,
            self.phys_w as f64 / self.scale,
            self.phys_h as f64 / self.scale,
        )
    }

    pub fn local(&self, px: (f64, f64)) -> (f64, f64) {
        (
            (px.0 - self.phys_x as f64) / self.scale,
            (px.1 - self.phys_y as f64) / self.scale,
        )
    }

    pub fn physical(&self, dip: (f64, f64)) -> (f64, f64) {
        (
            self.phys_x as f64 + dip.0 * self.scale,
            self.phys_y as f64 + dip.1 * self.scale,
        )
    }

    pub fn clamp_to_work(&self, rect: Rect2D) -> Rect2D {
        let work = self.work_rect();
        Rect2D::new(
            rect.x.clamp(0., (work.w - rect.w).max(0.)),
            rect.y.clamp(0., (work.h - rect.h).max(0.)),
            rect.w,
            rect.h,
        )
    }
}

pub fn drag_monitor<'a>(
    monitors: &'a [MonitorDesc],
    px: (f64, f64),
    previous: &str,
) -> Option<&'a MonitorDesc> {
    monitors
        .iter()
        .find(|m| {
            let (l, t, r, b) = m.screen;
            px.0 >= l as f64 && px.0 < r as f64 && px.1 >= t as f64 && px.1 < b as f64
        })
        .or_else(|| monitors.iter().find(|m| m.key == previous))
}

pub fn dragged_rect(
    monitor: &MonitorDesc,
    px: (f64, f64),
    grip: (f64, f64),
    original: Rect2D,
) -> Rect2D {
    let (x, y) = monitor.local(px);
    Rect2D::new(x - grip.0, y - grip.1, original.w, original.h)
}

/// 合批画布上的单个小组件渲染与点击槽位（坐标为画布内逻辑坐标）。
#[derive(Clone, Debug, PartialEq)]
pub struct CanvasSlot {
    pub placement_index: usize,
    pub id: String,
    pub rect: Rect2D,
    pub radius: f64,
    pub hidden: bool,
    pub stack_info: Option<(usize, usize)>,
}

/// Resolve a stored display and clamp its local rectangle to the current work area.
pub fn plan_monitor_slots(
    monitor: &MonitorDesc,
    all_monitors: &[MonitorDesc],
    placements: &[Placement],
    stacks: &StackManager,
) -> Vec<CanvasSlot> {
    let primary = all_monitors
        .iter()
        .find(|m| m.primary)
        .or_else(|| all_monitors.first());
    let mon_w = monitor.work_rect().w;
    let mut slots = Vec::new();
    for (idx, stack_info) in stacks.visible_indices(placements) {
        let p = &placements[idx];
        let position = p.display_position.as_ref();
        let owner = position
            .and_then(|p| {
                all_monitors
                    .iter()
                    .find(|m| m.key.eq_ignore_ascii_case(&p.display))
            })
            .or(primary);
        if owner.map(|m| m.key.as_str()) != Some(monitor.key.as_str()) {
            continue;
        }
        let (x, y) = match position {
            Some(p) => (p.x as f64, p.y as f64),
            None => monitor.local((p.x as f64, p.y as f64)),
        };
        let (w, h) = p.dimensions();
        let rect = if p.hidden {
            let bar_w = w.clamp(160.0, 240.0);
            let local_x = x + (w - bar_w) / 2.0;
            Rect2D::new(
                local_x.clamp(8.0, (mon_w - bar_w - 8.0).max(8.0)),
                0.,
                bar_w,
                12.,
            )
        } else {
            monitor.clamp_to_work(Rect2D::new(x, y, w, h))
        };

        let radius = if p.hidden {
            6.0
        } else {
            dotisle_domain::desktop_widgets::WIDGET_RADIUS
        };
        slots.push(CanvasSlot {
            placement_index: idx,
            id: p.id.clone(),
            rect,
            radius,
            hidden: p.hidden,
            stack_info,
        });
    }

    slots
}

/// 按 Z-order（后来者居上）逆序做精准画布命中测试。
pub fn hit_test(slots: &[CanvasSlot], canvas_pt: (f64, f64)) -> Option<usize> {
    slots
        .iter()
        .rposition(|s| s.rect.contains(canvas_pt.0, canvas_pt.1))
}

/// 计算 Win32 `SetWindowRgn` 所需的物理像素圆角矩形列表 `(x0, y0, x1, y1, radius_px)`。
/// 当热键浮层仪表盘打开时直接覆盖全屏以支持空白处点击关闭与防穿透；
/// 普通置底桌面态下仅囊括小组件本体（以及活跃拖放/编辑边界），其余空白桌面 100% 穿透。
pub fn union_input_rects(
    slots: &[CanvasSlot],
    dashboard_open: bool,
    screen_phys_w: u32,
    screen_phys_h: u32,
    scale: f64,
) -> Vec<(i32, i32, i32, i32, i32)> {
    if dashboard_open {
        return vec![(0, 0, screen_phys_w as i32, screen_phys_h as i32, 0)];
    }
    let s = scale.max(0.5);
    slots
        .iter()
        .map(|slot| {
            let x0 = (slot.rect.x * s).floor() as i32;
            let y0 = (slot.rect.y * s).floor() as i32;
            let x1 = (slot.rect.right() * s).ceil() as i32;
            let y1 = (slot.rect.bottom() * s).ceil() as i32;
            let r = (slot.radius * s).round() as i32;
            (x0, y0, x1.max(x0 + 1), y1.max(y0 + 1), r)
        })
        .collect()
}
