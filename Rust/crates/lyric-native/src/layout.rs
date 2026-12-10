pub use lyric_core::music_layout::{Rect,MusicLayout,music_geometry,mini_music_geometry,music_height,cover_corner_radius};
pub use lyric_core::island_layout::{Anchor, Layout};

/// Digital timer controls share their painted bounds with pointer hit testing.
pub fn timer_buttons(w:f64,h:f64)->[(i32,Rect);3]{
    if h <= lyric_core::island_layout::CARD_HEIGHT_ACTIVITY + 4. {
        // Tier M 活动卡（404 × 92px）：右侧 46×46 主控蓝圆 (id=30) + 46×46 中性次圆 (id=31 / close)
        let cy = (h - 46.) * 0.5;
        return [
            (31, Rect::new(w - 18. - 46., cy, 46., 46.)),
            (30, Rect::new(w - 18. - 46. - 12. - 46., cy, 46., 46.)),
            (7, Rect::default()),
        ];
    }
    // Tier L 番茄专注展开卡（404 × 168px）：右槽底部 34px 药丸行
    a1_timer_buttons(w, h)
}
pub fn todo_rows(width:f64,count:usize)->impl Iterator<Item=Rect>{(0..count.min(3)).map(move|i|Rect::new(18.,40.+i as f64*32.,width-36.,32.))}
/// 全量待办视口区域：ColorOS 17 Tier L (404 × 168px)，顶眉标 40px 下方 3 行 × 32px = 96px 视口。
pub fn todo_viewport(w:f64,h:f64)->Rect{Rect::new(18.,40.,(w-36.).max(40.),(h-72.).max(64.))}
/// 任务栏微组件右侧 3 枚媒体控制钮（上一首 3、播放暂停 4、下一首 5）：§5.2 暂停钮 32px 正圆、三钮间距 12 DIP。
pub fn taskbar_widget_buttons(capsule:Rect)->[(i32,Rect);3]{
    let pause=32.;
    let side=22.;
    let gap=12.;
    let right=capsule.x+capsule.w-10.;
    let py=capsule.y+(capsule.h-pause)/2.;
    let sy=capsule.y+(capsule.h-side)/2.;
    [
        (3,Rect::new(right-side-gap-pause-gap-side,sy,side,side)),
        (4,Rect::new(right-side-gap-pause,py,pause,pause)),
        (5,Rect::new(right-side,sy,side,side)),
    ]
}
/// 指定待办条目在当前滚动偏移 `scroll` 下的虚拟卡片坐标（每行严格 32px）。
pub fn todo_row_rect(w:f64,index:usize,scroll:f64)->Rect{Rect::new(18.,40.+index as f64*32.-scroll,(w-36.).max(40.),32.)}
/// 根据任务数量计算待办列表最大可滚动距离。
pub fn todo_max_scroll(h:f64,count:usize)->f64{if count==0{0.}else{let total=count as f64*32.;(total-todo_viewport(lyric_core::island_layout::CARD_WIDTH,h).h).max(0.)}}
/// 结合滚动偏移量判定待办项点击命中索引（视口外自动屏蔽）。
pub fn todo_hit(w:f64,h:f64,count:usize,scroll:f64,x:f64,y:f64)->Option<usize>{
    let vp=todo_viewport(w,h);
    if !vp.contains(x,y){return None;}
    (0..count).find(|&i|todo_row_rect(w,i,scroll).contains(x,y))
}
pub fn todo_footer(w:f64,h:f64)->Rect{Rect::new(w-102.,h-30.,84.,20.)}
/// Mini shares readable geometry with pointer hit testing, at half the classic area.
pub fn mini_track(w:f64,h:f64)->Rect{Rect::new(20.,h-69.,w-40.,4.)}
pub fn mini_music_buttons(w:f64,h:f64)->[(i32,Rect);5]{let y=h-43.;[(9,Rect::new(20.,y+4.,28.,28.)),(3,Rect::new(w/2.-58.,y+2.,32.,32.)),(4,Rect::new(w/2.-18.,y,36.,36.)),(5,Rect::new(w/2.+26.,y+2.,32.,32.)),(7,Rect::new(w-48.,y+4.,28.,28.))]}
pub fn mini_timer_buttons(w:f64,h:f64)->[(i32,Rect);3]{let y=h-48.;[(31,Rect::new(20.,y,72.,36.)),(30,Rect::new(100.,y,w-200.,36.)),(7,Rect::new(w-92.,y,72.,36.))]}
pub fn mini_todos(w:f64)->[Rect;1]{[Rect::new(20.,38.,w-40.,30.)]}
pub fn mini_primary(w:f64,h:f64,_kind:u8)->Rect{Rect::new(20.,h-44.,w-40.,32.)}
pub fn mini_hit(w:f64,h:f64,panel:Option<&crate::activities::Panel>,x:f64,y:f64)->i32{
    if panel.is_some_and(|p|p.kind!=3)&&activity_close(w).contains(x,y){return ACTIVITY_CLOSE}
    match panel.map(|p|p.kind){
        None=>{let t=mini_track(w,h);if Rect::new(t.x,t.y-5.,t.w,13.).contains(x,y){return 10}for(id,r)in mini_music_buttons(w,h){if r.contains(x,y){return id}}},
        Some(2)=>{for(i,r)in mini_todos(w).iter().enumerate().take(panel.map(|p|p.tasks.len()).unwrap_or(0)){if r.contains(x,y){return 40+i as i32}}if mini_primary(w,h,2).contains(x,y){return 7}},
        Some(4)=>{},
        Some(3)=>{if update_close(w).contains(x,y){return 51}if panel.is_some_and(|p|!p.tasks.is_empty())&&update_primary(w,h).contains(x,y){return 50}},
        _=>{for(id,r)in mini_timer_buttons(w,h){if r.contains(x,y){return id}}}
    }0
}
#[cfg(test)]mod mini_tests{use super::*;
    #[test]fn mini_music_targets_stay_clear_of_timeline(){for w in [400.,480.,592.]{for h in [110.,118.,122.]{for(id,r)in mini_music_buttons(w,h){assert!(r.x>=20.&&r.x+r.w<=w-20.&&r.y+r.h<=h-7.);assert!(r.y>mini_track(w,h).y+mini_track(w,h).h+6.);assert_eq!(mini_hit(w,h,None,r.x+r.w/2.,r.y+r.h/2.),id);}}}}
    #[test]fn mini_timer_hits_match_painted_buttons(){let p=crate::activities::Panel{kind:1,..Default::default()};for w in [400.,592.]{for(id,r)in mini_timer_buttons(w,132.){assert!(r.y>=80.&&r.y+r.h<=120.);assert_eq!(mini_hit(w,132.,Some(&p),r.x+r.w/2.,r.y+r.h/2.),id);}}}
    #[test]fn mini_update_close_and_primary_targets_match_the_painted_card(){let p=crate::activities::Panel{kind:3,tasks:vec![crate::activities::Task{title:"取消下载".into(),..Default::default()}],..Default::default()};for w in [400.,592.]{assert_eq!(mini_hit(w,142.,Some(&p),w-26.,22.),51);let r=update_primary(w,142.);assert_eq!(mini_hit(w,142.,Some(&p),r.x+r.w/2.,r.y+r.h/2.),50);}}
}
#[cfg(test)]mod tests{use super::*;
#[test]fn todo_content_has_safe_insets_and_nonoverlapping_targets(){for width in [404.,440.,528.]{let rows=todo_rows(width,3).collect::<Vec<_>>();let footer=todo_footer(width,A1_PANEL_HEIGHT);assert_eq!(rows.len(),3);assert_eq!(rows[0].h,32.);assert!(rows[2].y+rows[2].h<=footer.y+2.);assert!(footer.y+footer.h<=A1_PANEL_HEIGHT-6.);for r in rows{assert!(!r.contains(footer.x+1.,footer.y+1.));}}}
#[test]fn todo_scroll_viewport_reveals_all_items_and_translates_hit_targets(){
    let h=A1_PANEL_HEIGHT;let w=A1_PANEL_WIDTH;let count=7;
    let max=todo_max_scroll(h,count);
    assert!(max>100.);
    // 顶部未滚动时无法命中第 6 条，滚到底部后可精准命中第 6 条 (index 5) 与第 7 条 (index 6)
    let r5_top=todo_row_rect(w,5,0.);
    assert_eq!(todo_hit(w,h,count,0.,r5_top.x+20.,r5_top.y+10.),None);
    let r6_bot=todo_row_rect(w,6,max);
    let vp=todo_viewport(w,h);
    assert!(r6_bot.y>=vp.y && r6_bot.y+r6_bot.h<=vp.y+vp.h+2.);
    assert_eq!(todo_hit(w,h,count,max,r6_bot.x+20.,r6_bot.y+20.),Some(6));
    // 点击落入底部按钮区时不得穿透命中列表项
    let footer=todo_footer(w,h);
    assert_eq!(todo_hit(w,h,count,max,footer.x+20.,footer.y+10.),None);
}
}

#[cfg(test)] mod music_spacing_tests {use super::*;
#[test]fn compact_layouts_keep_text_controls_and_pointer_targets_disjoint(){
 for width in [404.,440.,592.]{for scale in [1.,1.25,1.5,2.]{for font in [11.,12.5,17.]{for mix in [0.,0.25,0.5,0.75,1.]{
  let g=music_geometry(width,MusicLayout::Separated,mix,scale,font);
  assert!(g.lyric.y+g.lyric.h<=g.title.y);
  assert!(g.track.y>=g.title.y+g.title.h+12.);
  assert!(g.buttons[3].1.y>=g.progress_hit.y+g.progress_hit.h);
  let center=g.buttons[3].1.y+g.buttons[3].1.h/2.;
  for(id,r)in g.buttons{
   assert!((r.y+r.h/2.-center).abs()<0.01,"btn {id} off baseline at mix={mix}");
   assert!(r.y+r.h<=g.height-12.+0.5/scale);assert!(!r.contains(g.track.x+1.,g.track.y));
  }
  assert_eq!(g.height,music_height(mix,font));
  assert!(g.lyric.x>=g.cover.x+g.cover.w+12.);
  assert!(g.title.x+g.title.w+12.<=g.status_dot.x);
 }}}}
}
#[test]fn switching_layouts_uses_the_same_live_geometry_in_both_directions(){for mix in [0.,0.2,0.5,0.8,1.]{let a=music_geometry(404.,MusicLayout::Separated,mix,1.5,12.5);let b=music_geometry(404.,MusicLayout::SideBySide,mix,1.5,12.5);assert_eq!(a.lyric,b.lyric);assert_eq!(a.cover,b.cover);assert_eq!(a.buttons,b.buttons);}}
}

#[cfg(test)]mod focus_layout_tests{use super::*;
 #[test]fn all_three_layouts_keep_lyrics_and_controls_separate(){for width in [404.,440.,592.]{for mix in [0.,0.5,1.,1.5,2.]{let g=music_geometry(width,MusicLayout::LyricFocus,mix,1.5,17.);assert!(g.lyric.y>=g.cover.y+g.cover.h||g.lyric.x>=g.cover.x+g.cover.w+12.);assert!(g.track.y>=g.title.y+g.title.h+12.);assert!(g.buttons[3].1.y>=g.progress_hit.y+g.progress_hit.h);if g.status_dot.w>0.{assert!(g.title.x+g.title.w+12.<=g.status_dot.x);}}}}
}

#[cfg(test)] mod throw_geometry_tests {
    use super::*;
    #[test] fn toss_stays_in_host_and_retraces_the_same_path() {
        for width in [140.,260.,480.] {let l=Layout::new(width);
            assert_eq!(l.morph_shape(0.,30.),(l.capsule,l.capsule.h/2.));
            let (end,r)=l.morph_shape(1.,30.);assert!((end.x-l.card.x).abs()<1e-8);assert!((end.y-l.card.y).abs()<1e-8);assert_eq!(r,30.);
            for i in 0..=1000 {let p=i as f64/1000.;let(a,_)=l.morph_shape(p,30.);let(b,_)=l.morph_shape(1.-(1.-p),30.);
                assert!(a.x>=0.&&a.y>=0.&&a.x+a.w<=l.host.w&&a.y+a.h<=l.host.h);
                assert!((a.y-b.y).abs()<1e-8);assert!((a.w-b.w).abs()<1e-8);
            }
        }
    }
}

// ---- ColorOS 17 Tier M (404×92) & Tier L (404×168) 共享展开卡片几何 ----------------
// 所有绘图与指针命中测试共用此处的唯一真实坐标源，零偏差、零重叠。
pub const A1_PANEL_WIDTH:f64=lyric_core::island_layout::CARD_WIDTH;
pub const A1_PANEL_HEIGHT:f64=lyric_core::island_layout::CARD_HEIGHT;
pub const ACTIVITY_CARD_HEIGHT:f64=lyric_core::island_layout::CARD_HEIGHT_ACTIVITY;

/// 判断计时类面板是否采用 Tier M（404 × 92px 倒计时/秒表活动卡）还是 Tier L（404 × 168px 番茄专注卡）。
pub fn is_compact_timer_card(p: &crate::activities::Panel) -> bool {
    if p.kind != 1 {
        return false;
    }
    if p.timer.as_ref().is_some_and(|t| t.indefinite) {
        return true;
    }
    let title = p.title.trim();
    title.contains("计时") || title.contains("秒表")
}

/// Tier M 计时/秒表右侧两枚 46×46 圆钮：[主控 OPPO 蓝圆钮, 次控中性磨砂圆钮]。
pub fn a1_compact_timer_circles(w: f64, h: f64) -> (Rect, Rect) {
    let cy = (h - 46.) * 0.5;
    let secondary = Rect::new(w - 18. - 46., cy, 46., 46.);
    let primary = Rect::new(secondary.x - 12. - 46., cy, 46., 46.);
    (primary, secondary)
}

pub fn a1_close(w:f64)->Rect{Rect::new(w-40.,12.,22.,22.)}
pub fn a1_stage(w:f64,h:f64)->Rect{Rect::new(18.,40.,(w-36.).max(80.),(h-82.).max(54.))}
pub fn a1_timer_segments(w:f64)->[Rect;2]{let x=w-136.;[Rect::new(x,12.,44.,22.),Rect::new(x+44.,12.,44.,22.)]}
pub const TIMER_COUNTDOWN_TAB: i32 = 32;
pub const TIMER_STOPWATCH_TAB: i32 = 33;
/// Tier L 番茄专注展开卡右槽底部 3 枚 34px 药丸钮（x=146..w-20，gap=8px）。
pub fn a1_timer_buttons(w:f64,h:f64)->[(i32,Rect);3]{
    let x0 = 146.0_f64.min(w * 0.36);
    let avail = (w - 20. - x0).max(160.);
    let gap = 8.;
    let primary_w = ((avail - gap * 2.) * 0.44).round().max(64.);
    let side_w = ((avail - primary_w - gap * 2.) * 0.5).floor().max(44.);
    let y = (h - 16. - 34.).max(96.);
    [
        (30, Rect::new(x0, y, primary_w, 34.)),
        (31, Rect::new(x0 + primary_w + gap, y, side_w, 34.)),
        (7, Rect::new(x0 + primary_w + gap + side_w + gap, y, (w - 20. - (x0 + primary_w + gap + side_w + gap)).max(44.), 34.)),
    ]
}
pub fn a1_todo_new(w:f64)->Rect{Rect::new(w-98.,12.,52.,22.)}
/// ColorOS 17 多条快捷待办清单视口（严格每行 32px，单屏最多展示 3 行 = 96px）。
pub fn a1_todo_viewport(w:f64,h:f64)->Rect{Rect::new(18.,40.,(w-36.).max(80.),(h-72.).max(64.))}
pub const A1_TODO_ROW_STEP:f64=32.;
pub fn a1_todo_row_rect(w:f64,index:usize,scroll:f64)->Rect{Rect::new(18.,40.+index as f64*A1_TODO_ROW_STEP-scroll,(w-36.).max(80.),32.)}
/// A1 paint, wheel and pointer bounds all use the same 32 DIP step and content extent.
pub fn a1_todo_max_scroll(h:f64,count:usize)->f64{let stage=a1_todo_viewport(A1_PANEL_WIDTH,h);(count as f64*A1_TODO_ROW_STEP-stage.h).max(0.)}
pub fn a1_todo_time_hit(w:f64,index:usize,scroll:f64)->Rect{let row=a1_todo_row_rect(w,index,scroll);Rect::new(row.x+row.w-86.,row.y,86.,row.h)}
pub fn a1_todo_complete_hit(w:f64,index:usize,scroll:f64,snooze:bool)->Rect{let row=a1_todo_row_rect(w,index,scroll);let end=if snooze{a1_todo_time_hit(w,index,scroll).x-4.}else{row.x+row.w};Rect::new(row.x,row.y,(end-row.x).max(0.),row.h)}
pub fn a1_todo_hit(w:f64,h:f64,count:usize,scroll:f64,x:f64,y:f64)->Option<usize>{
    let vp=a1_todo_viewport(w,h);
    if !vp.contains(x,y){return None;}
    (0..count).find(|&i|{let r=a1_todo_row_rect(w,i,scroll);r.contains(x,y)&&r.y>=vp.y-1.&&r.y+r.h<=vp.y+vp.h+1.})
}
pub fn a1_todo_footer(w:f64,h:f64)->Rect{Rect::new(w-98.,h-28.,80.,20.)}
pub fn a1_todo_undo(_w:f64,h:f64)->Rect{Rect::new(176.,h-28.,56.,20.)}
pub fn a1_todo_paste(_w:f64,h:f64)->Rect{Rect::new(18.,h-74.,104.,28.)}
pub fn a1_todo_edit(w:f64,h:f64)->Rect{Rect::new(w-122.,h-74.,104.,28.)}
pub fn a1_todo_create(w:f64,h:f64)->Rect{Rect::new(w-114.,h-38.,96.,26.)}
pub fn a1_todo_back(_w:f64,h:f64)->Rect{Rect::new(18.,h-38.,64.,26.)}
pub fn a1_todo_retry(_w:f64,h:f64)->Rect{Rect::new(238.,h-28.,56.,20.)}
pub fn a1_todo_snooze_options(w:f64,_h:f64)->[(i32,Rect);3]{
    let gap = 8.;
    let bw = ((w - 36. - gap * 2.) / 3.).floor();
    let y = 76.;
    [
        (1110, Rect::new(18., y, bw, 34.)),
        (1111, Rect::new(18. + bw + gap, y, bw, 34.)),
        (1112, Rect::new(18. + (bw + gap) * 2., y, w - 18. - (18. + (bw + gap) * 2.), 34.)),
    ]
}
pub fn a1_update_primary(w:f64,h:f64)->Rect{Rect::new(w-162.,h-44.,76.,30.)}
pub fn a1_update_secondary(w:f64,h:f64,phase:&str)->Option<(i32,Rect,&'static str)>{
    match phase {
        "available" => Some((52,Rect::new(w-80.,h-44.,62.,30.),"稍后")),
        "ready" => Some((82,Rect::new(w-80.,h-44.,62.,30.),"取消")),
        "failed" | "completed" | "cancelled" => Some((51,Rect::new(w-80.,h-44.,62.,30.),"关闭")),
        _ => None,
    }
}
pub fn a1_plugin_refresh(w:f64,h:f64)->Rect{Rect::new(w-92.,h-42.,74.,28.)}
pub fn a1_resident_buttons(w:f64)->[(i32,Rect,&'static str);3]{
    let gap = 8.;
    let width = ((w - 36. - gap * 2.) / 3.).floor();
    let y = A1_PANEL_HEIGHT - 14. - 34.;
    [
        (crate::resident::FOCUS,Rect::new(18.,y,width,34.),"开始专注"),
        (crate::resident::TODO,Rect::new(18.+width+gap,y,width,34.),"快速记待办"),
        (crate::resident::CENTER,Rect::new(18.+(width+gap)*2.,y,w-18.-(18.+(width+gap)*2.),34.),"控制中心"),
    ]
}
pub fn update_close(w:f64)->Rect{let r=dotisle_render::update_card::close(w);Rect::new(r.x0,r.y0,r.width(),r.height())}
pub fn update_skip(w:f64)->Rect{let r=dotisle_render::update_card::skip(w);Rect::new(r.x0,r.y0,r.width(),r.height())}
pub const ACTIVITY_CLOSE:i32=53;
pub fn activity_close(w:f64)->Rect{Rect::new(w-48.,14.,28.,28.)}
pub fn update_primary(w:f64,h:f64)->Rect{let r=dotisle_render::update_card::primary(w,h);Rect::new(r.x0,r.y0,r.width(),r.height())}

#[cfg(test)]mod a1_layout_tests{use super::*;
 #[test]fn a1_tool_controls_stay_inside_the_reference_card(){
  for w in [404.,440.]{let h=A1_PANEL_HEIGHT;
   let close=a1_close(w);assert!(close.x+close.w<=w-16.&&close.y>=10.);
   let new=a1_todo_new(w);assert!(new.x>=w-110.&&new.x+new.w<close.x);
   let manage=a1_todo_footer(w,h);assert!(manage.x+manage.w<=w-16.&&manage.y+manage.h<=h-6.);
   let primary=a1_update_primary(w,h);assert!(primary.x+primary.w<=w-60.&&primary.y+primary.h<=h-10.);
   if let Some((id,secondary,_))=a1_update_secondary(w,h,"ready"){assert!([82,52,51].contains(&id));assert!(primary.x+primary.w<=secondary.x);}
   let refresh=a1_plugin_refresh(w,h);assert!(refresh.x+refresh.w<=w-16.&&refresh.y+refresh.h<=h-10.);
   let buttons=a1_resident_buttons(w);for(i,(_,r,_))in buttons.iter().enumerate(){assert!(r.x>=18.&&r.x+r.w<=w-18.);for(_,b,_)in &buttons[i+1..]{assert!(r.x+r.w<=b.x);}}
  }
 }
 #[test]fn a1_timer_and_todo_targets_are_disjoint_from_footer(){
  let(w,h)=(A1_PANEL_WIDTH,A1_PANEL_HEIGHT);
  let buttons=a1_timer_buttons(w,h);
  for(i,(_,a))in buttons.iter().enumerate(){assert!(a.y>=110.&&a.y+a.h<=h-14.);for(_,b)in &buttons[i+1..]{assert!(a.x+a.w<=b.x||b.x+b.w<=a.x);}}
  // Tier M 倒计时/秒表活动卡右侧两枚 46×46 圆钮互不重叠且安全内缩 18px
  let (p_btn, s_btn) = a1_compact_timer_circles(w, ACTIVITY_CARD_HEIGHT);
  assert_eq!((p_btn.w, p_btn.h, s_btn.w, s_btn.h), (46., 46., 46., 46.));
  assert_eq!(s_btn.x - (p_btn.x + p_btn.w), 12.);
  assert_eq!(s_btn.x + s_btn.w, w - 18.);
  let vp=a1_todo_viewport(w,h);let footer=a1_todo_footer(w,h);assert!(vp.y+vp.h<=footer.y+4.);assert_eq!(a1_todo_hit(w,h,4,0.,vp.x+20.,vp.y+16.),Some(0));assert_eq!(a1_todo_hit(w,h,4,0.,footer.x+20.,footer.y+8.),None);
 }
}
#[cfg(test)]mod expressive_tests{use super::*;
 #[test]fn tool_targets_remain_disjoint_inside_the_card(){for w in [404.,440.,592.]{for mini in [false,true]{let h=if mini{132.}else{A1_PANEL_HEIGHT};let buttons=if mini{mini_timer_buttons(w,h)}else{timer_buttons(w,h)};for(i,(_,a))in buttons.iter().enumerate(){if a.w<=0.{continue;}assert!(a.x>=16.&&a.x+a.w<=w-16.&&a.y+a.h<=h-4.);for(_,b)in &buttons[i+1..]{if b.w<=0.{continue;}assert!(a.x+a.w<=b.x||b.x+b.w<=a.x||a.y+a.h<=b.y||b.y+b.h<=a.y);}}}}}
 #[test]fn update_close_is_separate_from_body_and_primary(){for w in [404.,440.,592.]{for h in [132.,A1_PANEL_HEIGHT]{let a=update_close(w);let b=update_primary(w,h);assert!(a.y+a.h+8.<=b.y);assert!(b.y+b.h<=h-12.);let p=crate::activities::Panel{kind:3,tasks:vec![Default::default()],..Default::default()};assert_eq!(mini_hit(w,h,Some(&p),b.x+b.w/2.,b.y+b.h/2.),50);}}}
 #[test]fn taskbar_widget_buttons_stay_disjoint_inside_capsule(){
     let c=Rect::new(12.,280.,256.,38.);
     let btns=taskbar_widget_buttons(c);
     for (i,(id,r)) in btns.iter().enumerate(){
         assert!([3,4,5].contains(id));
         assert!(r.x>=c.x&&r.x+r.w<=c.x+c.w&&r.y>=c.y&&r.y+r.h<=c.y+c.h);
         for (_,b) in &btns[i+1..]{assert!(r.x+r.w<=b.x);}
     }
 }
}
