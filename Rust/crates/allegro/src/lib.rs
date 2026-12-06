//! Allegro — 点屿下一代桌搭与效率小组件引擎。
//! 集成五套材质/皮肤体系、壁纸局部亚克力磨砂、跨组件磁吸辅助线、智能叠放 (Smart Stack)、
//! `.dotlayout` 预设分享、热键浮层仪表盘、全屏游戏休眠、GPU/网速监控以及单显示器全屏合批透明画布引擎。
pub mod canvas;
pub mod efficiency;
pub mod layout_pack;
pub mod snap;
pub mod stack;
pub mod telemetry;
pub mod theme;
pub mod wallpaper;

#[cfg(test)]
mod tests {
    use super::*;
    use dotisle_domain::desktop_widgets::{Kind, Placement, Size, Style};

    fn sample_placement(id: &str, kind: Kind, x: i32, y: i32) -> Placement {
        Placement {
            id: id.into(),
            kind,
            size: Size::Medium,
            style: Style::Original,
            config: Default::default(),
            x,
            y,
            width: 0.0,
            height: 0.0,
            hidden: false,
            revision: 1,
            material: String::new(),
            opacity: 0.0,
            stack_id: String::new(),
            stack_order: 0,
            display_position: None,
        }
    }

    #[test]
    fn theme_and_material_cycle_cover_four_variants_with_legacy_fallback() {
        let mut mat = theme::WidgetMaterial::Lumen;
        let mut seen = Vec::new();
        for _ in 0..4 {
            seen.push(mat);
            mat = mat.next();
        }
        assert_eq!(mat, theme::WidgetMaterial::Lumen);
        assert_eq!(seen.len(), 4);
        assert_eq!(theme::WidgetMaterial::default(), theme::WidgetMaterial::Acrylic);
        assert_eq!(theme::WidgetMaterial::from_str_opt(""), theme::WidgetMaterial::Acrylic);
        assert_eq!(theme::WidgetMaterial::from_str_opt("acrylic"), theme::WidgetMaterial::Acrylic);
        assert_eq!(theme::WidgetMaterial::from_str_opt("liquidGlass"), theme::WidgetMaterial::Acrylic);
        assert_eq!(theme::WidgetMaterial::from_str_opt("transparent"), theme::WidgetMaterial::Acrylic);
        assert_eq!(theme::WidgetMaterial::from_str_opt("lumen"), theme::WidgetMaterial::Lumen);
        assert_eq!(theme::WidgetMaterial::from_str_opt("solidDark"), theme::WidgetMaterial::SolidDark);
        assert_eq!(theme::WidgetMaterial::from_str_opt("solidLight"), theme::WidgetMaterial::SolidLight);
        assert_eq!(theme::WidgetMaterial::from_str_opt("纯黑曜石"), theme::WidgetMaterial::SolidDark);
        assert_eq!(theme::WidgetMaterial::from_str_opt("纯白极简"), theme::WidgetMaterial::SolidLight);
        assert_eq!(theme::WidgetMaterial::SolidLight.forced_dark(), Some(false));
        assert_eq!(theme::WidgetMaterial::SolidDark.forced_dark(), Some(true));
        assert_eq!(theme::WidgetMaterial::Acrylic.forced_dark(), None);
        assert_eq!(theme::parse_hex_rgb("#389bff"), Some(0x389BFF));
        assert_eq!(theme::parse_hex_rgb("bad"), None);

        let mut stack_scene = vello::Scene::new();
        stack::paint_stack_depth_layers(&mut stack_scene, snap::Rect2D::new(0.0, 0.0, 368.0, 176.0), 3, false);
        theme::paint_micro_dot_grid(&mut stack_scene, vello::kurbo::Rect::new(0.0, 0.0, 368.0, 176.0), 24.0, true);

        for style in Style::ALL {
            let t_light = theme::resolve_theme(style, false, None);
            let t_dark = theme::resolve_theme(style, true, Some(0x123456));
            assert!(t_light.radius > 0.0);
            assert_eq!(t_dark.primary, 0x123456);
        }
    }

    #[test]
    fn paint_shell_and_acrylic_wallpaper_work() {
        let mut wall = wallpaper::WallpaperCache::new();
        let mut buf = vec![0u8; 64 * 64 * 4];
        for y in 0..64u32 {
            for x in 0..64u32 {
                let i = ((y * 64 + x) * 4) as usize;
                buf[i] = (x * 4) as u8;
                buf[i + 1] = (y * 4) as u8;
                buf[i + 2] = 200;
                buf[i + 3] = 255;
            }
        }
        wall.set_synthetic_wallpaper(64, 64, buf);
        let acrylic = wall
            .crop_acrylic("m1", (1920.0, 1080.0), snap::Rect2D::new(40.0, 40.0, 368.0, 176.0))
            .expect("synthetic acrylic crop");
        assert!(acrylic.image.width >= 24 && acrylic.image.height >= 24);
        assert!(acrylic.avg_luma > 0.0 && acrylic.avg_luma <= 1.0);

        for mat in theme::WidgetMaterial::ALL {
            let mut scene = vello::Scene::new();
            let tokens = theme::resolve_theme(Style::Original, true, None);
            let app = theme::WidgetAppearance {
                material: mat,
                style: Style::Original,
                opacity: 0.92,
                radius: 24.0,
                accent: Some(0x389BFF),
                blur_wallpaper: true,
            };
            theme::paint_shell(
                &mut scene,
                vello::kurbo::Rect::new(0., 0., 368., 176.),
                app,
                tokens,
                tokens.primary,
                true,
                Some(&acrylic.image),
            );
            assert!(!scene.is_empty());
        }
    }

    #[test]
    fn snap_drag_aligns_to_peer_edge_gap_and_detects_stack_target() {
        let screen = snap::Rect2D::new(0., 0., 1920., 1080.);
        let peers = vec![snap::SnapPeer {
            id: "a".into(),
            rect: snap::Rect2D::new(100., 100., 352., 176.),
            hidden: false,
        }];
        let cfg = snap::SnapConfig::default();

        // X 贴近左对齐，Y 贴近 16dp 黄金间距（100 + 176 + 16 = 292）
        let res = snap::snap_drag(
            "b",
            snap::Rect2D::new(104., 288., 352., 176.),
            screen,
            &peers,
            cfg,
        );
        assert!((res.rect.x - 100.0).abs() < 1e-6);
        assert!((res.rect.y - 292.0).abs() < 1e-6);
        assert_eq!(res.guides.len(), 2);
        assert_eq!(res.stack_target, None);

        // 重叠度 > 55% 时触发智能叠放预览目标，不产生冲突参考线
        let overlap = snap::snap_drag(
            "b",
            snap::Rect2D::new(112., 112., 352., 176.),
            screen,
            &peers,
            cfg,
        );
        assert_eq!(overlap.stack_target.as_deref(), Some("a"));
        assert!(overlap.guides.is_empty());
    }

    #[test]
    fn snap_resize_snaps_right_and_bottom_to_peer() {
        let peers = vec![snap::SnapPeer {
            id: "a".into(),
            rect: snap::Rect2D::new(100., 100., 400., 220.),
            hidden: false,
        }];
        let (r, guides) = snap::snap_resize(
            "b",
            false,
            true,
            false,
            true,
            snap::Rect2D::new(100., 340., 395., 216.),
            &peers,
            snap::SnapConfig::default(),
        );
        assert!((r.right() - 500.0).abs() < 1e-6);
        assert!((r.bottom() - 560.0).abs() < 1e-6);
        assert_eq!(guides.len(), 2);
    }

    #[test]
    fn stack_manager_merge_step_unpack_and_context_cooldown_work() {
        let mut mgr = stack::StackManager::new();
        let (sid, updates) = mgr.merge_pair("w-music", "w-focus", "");
        assert!(!sid.is_empty());
        assert_eq!(updates.len(), 2);

        let mut p1 = sample_placement("w-music", Kind::Music, 100, 100);
        let mut p2 = sample_placement("w-focus", Kind::Focus, 100, 100);
        p1.stack_id = sid.clone();
        p1.stack_order = 0;
        p2.stack_id = sid.clone();
        p2.stack_order = 1;
        let items = vec![p1.clone(), p2.clone()];

        // 合并后当前在专注(idx=1)，手动翻页回到音乐(idx=0)
        assert!(mgr.step_by_member("w-focus", -1, 10.0));
        assert_eq!(mgr.status_of("w-music"), Some((0, 2, true)));
        assert_eq!(mgr.status_of("w-focus"), Some((0, 2, false)));

        // 手动后 5s（<15s冷却）内，专注运行时不应抢翻页面
        let sig = stack::ContextSignals {
            focus_running: true,
            ..Default::default()
        };
        assert!(!mgr.auto_rotate(15.0, sig, &items));
        assert_eq!(mgr.status_of("w-music"), Some((0, 2, true)));

        // 超过 15s 后自动切至专注
        assert!(mgr.auto_rotate(30.0, sig, &items));
        assert_eq!(mgr.status_of("w-focus"), Some((1, 2, true)));

        // 拆出成员后不足 2 项，自动解散
        let unpacked = mgr.unpack_member("w-focus");
        assert_eq!(unpacked.len(), 2);
        assert!(mgr.stacks.is_empty());
    }

    #[test]
    fn stack_ids_avoid_persisted_groups_after_restart() {
        let mut mgr = stack::StackManager::new();
        let mut p1 = sample_placement("old-a", Kind::Clock, 0, 0);
        let mut p2 = sample_placement("old-b", Kind::Weather, 0, 0);
        p1.stack_id = "stack-1".into();
        p2.stack_id = "stack-1".into();
        p2.stack_order = 1;
        mgr.sync_from_placements(&[p1, p2]);
        assert_eq!(mgr.stacks.len(), 1);

        let (new_id, updates) = mgr.merge_pair("new-a", "new-b", "");
        assert_ne!(new_id, "stack-1", "a restarted manager must not reuse a persisted stack id");
        assert_eq!(updates.len(), 2);
        assert_eq!(mgr.stacks.len(), 2);
    }

    #[test]
    fn stack_persisted_records_survive_restart_while_page_index_resets() {
        // Persisted records (stack id + stack order) rebuild the group after a
        // fresh manager starts; the active page is transient and returns to page 0.
        let mut p1 = sample_placement("restart-a", Kind::Weather, 0, 0);
        let mut p2 = sample_placement("restart-b", Kind::Clock, 0, 0);
        p1.stack_id = "stack-7".into();
        p1.stack_order = 1;
        p2.stack_id = "stack-7".into();
        p2.stack_order = 0;
        let records = vec![p1, p2];

        let mut first = stack::StackManager::new();
        first.sync_from_placements(&records);
        assert_eq!(first.status_of("restart-b"), Some((0, 2, true)));
        assert_eq!(first.status_of("restart-a"), Some((0, 2, false)));
        assert!(first.step_by_member("restart-b", 1, 0.0));
        assert_eq!(first.status_of("restart-a"), Some((1, 2, true)));

        let mut restarted = stack::StackManager::new();
        restarted.sync_from_placements(&records);
        assert_eq!(restarted.status_of("restart-b"), Some((0, 2, true)));
        assert_eq!(restarted.status_of("restart-a"), Some((0, 2, false)));
    }

    #[test]
    fn dotlayout_roundtrip_scales_across_resolutions_and_rejects_bad_input() {
        let mut p = sample_placement("clock-1", Kind::Clock, 960, 540);
        p.material = "acrylic".into();
        p.opacity = 0.85;
        let src_screen = snap::Rect2D::new(0., 0., 1920., 1080.);
        let pack = layout_pack::from_placements("办公桌搭", "DotIsle", src_screen, &[p], &[]);
        let token = layout_pack::export_dotlayout(&pack).unwrap();
        assert!(token.starts_with("DOTLAYOUT1:"));

        // 导入到 2560x1440 新屏幕，相对位置应等比拉伸至 1280x720
        let dst_screen = snap::Rect2D::new(0., 0., 2560., 1440.);
        let (restored_pack, placements, _) =
            layout_pack::import_dotlayout(&token, dst_screen).unwrap();
        assert_eq!(restored_pack.name, "办公桌搭");
        assert_eq!(placements.len(), 1);
        assert!((placements[0].x - 1280).abs() <= 1);
        assert!((placements[0].y - 720).abs() <= 1);
        assert_eq!(placements[0].material, "acrylic");

        // 拒绝篡改和越界 JSON
        assert!(layout_pack::import_dotlayout("DOTLAYOUT1:not_valid", dst_screen).is_err());
    }

    #[test]
    fn efficiency_note_checkbox_dropzone_and_dashboard_work() {
        let mut dash = efficiency::DashboardState::default();
        assert!(dash.toggle());
        assert!(dash.tick(0.05));
        assert!(dash.opacity > 0.0);

        let src = "- [ ] 写完 Allegro\n- [x] 跑通测试";
        let toggled = efficiency::toggle_note_checkbox(src, 0).unwrap();
        assert_eq!(toggled, "- [x] 写完 Allegro\n- [x] 跑通测试");
        assert_eq!(efficiency::toggle_note_checkbox(src, 9), None);

        let mut dz = efficiency::DropzoneStore::default();
        assert!(dz.push_path("w1", std::path::Path::new("C:\\demo\\report.pdf")).is_some());
        assert!(dz.push_path("w1", std::path::Path::new("C:\\demo\\report.pdf")).is_none());
        assert_eq!(dz.items("w1")[0].tag, "DOC");
        dz.clear("w1");
        assert!(dz.items("w1").is_empty());
    }

    #[test]
    fn single_canvas_grouping_hit_test_and_input_region_work() {
        let mon = canvas::MonitorDesc {
            key: "M0".into(),
            primary: true,
            screen: (0, 0, 1920, 1080),
            phys_x: 0,
            phys_y: 0,
            phys_w: 1920,
            phys_h: 1080,
            scale: 1.0,
        };
        let p1 = sample_placement("c1", Kind::Clock, 100, 100);
        let p2 = sample_placement("c2", Kind::Todos, 120, 120);
        let stacks = stack::StackManager::new();
        let slots = canvas::plan_monitor_slots(&mon, &[mon.clone()], &[p1, p2], &stacks);
        assert_eq!(slots.len(), 2);
        // 重叠区优先命中 Z-order 更靠上的第二个卡片
        assert_eq!(canvas::hit_test(&slots, (140., 140.)), Some(1));
        assert_eq!(canvas::hit_test(&slots, (10., 10.)), None);

        // 非仪表盘状态只包含卡片区域；仪表盘开启时覆盖全屏（Medium = 368×176，1.5x => 552×264）
        let regions = canvas::union_input_rects(&slots, false, 1920, 1080, 1.5);
        assert_eq!(regions.len(), 2);
        assert_eq!(regions[0], (150, 150, 702, 414, 36));
        let full = canvas::union_input_rects(&slots, true, 1920, 1080, 1.5);
        assert_eq!(full, vec![(0, 0, 1920, 1080, 0)]);
    }

    #[test]
    fn cross_screen_drag_keeps_the_grip_and_uses_the_destination_work_area() {
        let primary = canvas::MonitorDesc {
            key: "primary".into(), primary: true, screen: (0, 0, 1920, 1080),
            phys_x: 0, phys_y: 0, phys_w: 1920, phys_h: 1040, scale: 1.,
        };
        let secondary = canvas::MonitorDesc {
            key: "secondary".into(), primary: false, screen: (-2160, -180, 0, 1260),
            phys_x: -2160, phys_y: -120, phys_w: 2160, phys_h: 1380, scale: 1.5,
        };
        let screens = vec![secondary.clone(), primary.clone()];
        let point = (-1800., 180.);
        let target = canvas::drag_monitor(&screens, point, "primary").unwrap();
        assert_eq!(target, &secondary);
        assert_eq!(canvas::drag_monitor(&screens, (0., 180.), "secondary"), Some(&primary));
        assert_eq!(canvas::drag_monitor(&screens, (20., -90.), "secondary"), Some(&secondary));
        let grabbed = snap::Rect2D::new(100., 100., 368., 176.);
        let preview = canvas::dragged_rect(target, point, (40., 60.), grabbed);
        assert_eq!(preview, snap::Rect2D::new(200., 140., 368., 176.));
        assert_eq!(target.physical((preview.x + 40., preview.y + 60.)), point);
        let p1 = sample_placement("legacy", Kind::Clock, 100, 100);
        let mut p2 = sample_placement("on-secondary", Kind::Clock, -1860, 90);
        p2.display_position = Some(dotisle_domain::desktop_widgets::DisplayPosition {
            display: secondary.key.clone(), x: 200, y: 140,
        });
        let placements = [p1, p2];
        let stacks = stack::StackManager::new();
        let secondary_slots = canvas::plan_monitor_slots(&secondary, &screens, &placements, &stacks);
        assert_eq!(secondary_slots.len(), 1);
        assert_eq!(secondary_slots[0].rect, preview);
        assert_eq!(canvas::hit_test(&secondary_slots, target.local(point)), Some(0));
        let region = canvas::union_input_rects(&secondary_slots, false, 2160, 1380, 1.5);
        assert_eq!(&region[..], &[(300, 210, 852, 474, 36)]);
        let missing = canvas::plan_monitor_slots(&primary, std::slice::from_ref(&primary), &placements, &stacks);
        assert_eq!(missing.len(), 2);
        assert_eq!(missing[1].rect, preview);
        let shifted = canvas::MonitorDesc { phys_x: 1920, phys_y: 0, scale: 2., ..secondary };
        let restored = canvas::plan_monitor_slots(&shifted, &[primary, shifted.clone()], &placements, &stacks);
        assert_eq!(restored.len(), 1);
        assert_eq!(restored[0].rect, preview);
        assert_eq!(shifted.physical((preview.x, preview.y)), (2320., 280.));
    }

    #[test]
    fn edit_grid_snap_and_auto_pack_produce_non_overlapping_slots() {
        let grid = snap::compute_grid(1920.0, 1080.0);
        assert!(grid.cols >= 4 && grid.rows >= 3);
        let raw = snap::Rect2D::new(grid.origin_x + 15.0, grid.origin_y + 12.0, 176.0, 176.0);
        let snapped = snap::snap_rect_to_grid(raw, &grid);
        assert!((snapped.x - grid.origin_x).abs() < 0.01);
        assert!((snapped.y - grid.origin_y).abs() < 0.01);

        // 两张重叠的卡片应能自动排到互不重叠的网格中
        let items = vec![
            ("a".into(), snap::Rect2D::new(grid.origin_x, grid.origin_y, 176.0, 176.0)),
            ("b".into(), snap::Rect2D::new(grid.origin_x + 10.0, grid.origin_y + 10.0, 352.0, 176.0)),
            ("c".into(), snap::Rect2D::new(grid.origin_x + 10.0, grid.origin_y + 10.0, 176.0, 176.0)),
        ];
        let packed = snap::auto_pack_grid(&items, &grid);
        assert_eq!(packed.len(), 3);
        for i in 0..packed.len() {
            for j in (i + 1)..packed.len() {
                assert_eq!(packed[i].1.intersection_area(packed[j].1), 0.0);
            }
        }
    }


}
