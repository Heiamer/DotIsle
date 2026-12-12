//! Shared live geometry for the native island, settings preview and layout thumbnails.
use serde::Serialize;
#[derive(Clone,Copy,Default,Debug,Serialize,PartialEq)]
pub struct Rect {pub x:f64,pub y:f64,pub w:f64,pub h:f64}
impl Rect {pub fn new(x:f64,y:f64,w:f64,h:f64)->Self{Self{x,y,w,h}} pub fn contains(self,x:f64,y:f64)->bool{x>=self.x&&y>=self.y&&x<self.x+self.w&&y<self.y+self.h}}
/// Expanded artwork uses ColorOS 17 12 DIP radius for 50×50 cover, or half the card radius bounded by its short edge.
pub fn cover_corner_radius(card_radius:f64,width:f64,height:f64)->f64{
    let radius=if card_radius.is_finite(){card_radius.max(0.)}else{30.};
    if (width - 50.).abs() < 1.5 && (height - 50.).abs() < 1.5 {
        return 12.;
    }
    (radius*0.5).min(width.max(0.).min(height.max(0.))/2.)
}
/// ColorOS 17 底部 5 键控制带（高 52px，padding: 0 8px 位于 18px 卡片内边距内即 x=26..w-26）：
/// 严格锁定 [喜欢 38×38] — [上一首 38×38] — [暂停/播放 52×52] — [下一首 38×38] — [音频输出 38×38]，
/// 并保留 3 个不重叠的兼容槽位（2 模式、6 翻译、7 设置）供旧布局与自定义布局访问。
fn buttons_at(width:f64,scale:f64,center_y:f64)->[(i32,Rect);8]{
    let snap=|v:f64|(v*scale).round_ties_even()/scale;
    let y=snap(center_y);
    let pad=26.; // 18px 卡片水平内边距 + 8px 控制栏内缩
    let cx_like=snap(pad+19.);
    let cx_play=snap(width*0.5);
    let cx_audio=snap(width-pad-19.);
    let cx_prev=snap((cx_like+cx_play)*0.5);
    let cx_next=snap((cx_play+cx_audio)*0.5);
    let cx_trans=snap((cx_like+cx_prev)*0.5);
    let cx_mode=snap((cx_prev+cx_play)*0.5);
    let cx_set=snap((cx_next+cx_audio)*0.5);
    [
        (2, Rect::new(cx_mode-12., y-12., 24., 24.)),
        (9, Rect::new(cx_like-19., y-19., 38., 38.)),
        (3, Rect::new(cx_prev-19., y-19., 38., 38.)),
        (4, Rect::new(cx_play-26., y-26., 52., 52.)),
        (5, Rect::new(cx_next-19., y-19., 38., 38.)),
        (6, Rect::new(cx_trans-12., y-12., 24., 24.)),
        (7, Rect::new(cx_set-12., y-12., 24., 24.)),
        (16, Rect::new(cx_audio-19., y-19., 38., 38.)),
    ]
}
pub const OBSIDIAN_HEIGHT: f64 = crate::island_layout::CARD_HEIGHT;

pub fn music_height(_mix: f64, _font: f64) -> f64 {
    // 严格遵守 ColorOS 17 Tier L 展开卡高度铁律（168 DIP）
    crate::island_layout::CARD_HEIGHT
}
/// The v2.1.6 native layout transition: 230 ms, with zero speed at both ends.
/// Both the island and the settings preview use this exact timing.
pub fn music_layout_mix(from:f64,target:f64,elapsed_seconds:f64)->f64{
    let t=(elapsed_seconds/0.23).clamp(0.,1.);
    if t>=1.{return target}
    let e=t*t*(3.-2.*t);
    from+(target-from)*e
}
/// The expanded music layouts. This is a layout type, not a set of switches.
#[derive(Clone,Copy,Debug,PartialEq,Eq)]
pub enum MusicLayout { Console, Separated, SideBySide, LyricFocus, LyricRight, Immersive, FluidCloud }
impl MusicLayout {
    pub fn position(self)->f64{match self{Self::Console=>-1.,Self::SideBySide|Self::FluidCloud=>0.,Self::Separated=>1.,Self::LyricFocus=>2.,Self::LyricRight=>3.,Self::Immersive=>4.}}
    /// 5.5.5 起只保留「光屿画廊」一种展开布局。任何设置值、旧配置值或自定义布局
    /// 的 BaseLayout 都统一归一到 `SideBySide`（position 0），使灵动岛、设置预览与
    /// 桌面组件渲染同一张卡片；其它变体仍保留用于历史几何测试，但无法再被选中。
    pub fn from_setting(_value:&str)->Self{Self::SideBySide}
}

pub const MUSIC_CONSOLE_TAB: i32 = 18;
pub const MUSIC_LYRICS_TAB: i32 = 19;

pub fn shows_music_console(mix: f64) -> bool {
    mix < -0.5
}

pub fn music_console_tabs(width: f64) -> [Rect; 2] {
    [Rect::new(width - 106., 16., 44., 24.), Rect::new(width - 62., 16., 44., 24.)]
}

pub fn music_console_lyrics(mut geometry: MusicGeometry, width: f64) -> MusicGeometry {
    geometry.cover = Rect::default();
    geometry.title = Rect::new(18., 16., (width - 134.).max(80.), 20.);
    geometry.artist = Rect::default();
    geometry.lyric = Rect::new(18., 38., width - 36., 20.);
    geometry.secondary = Rect::new(18., 58., width - 36., 11.);
    geometry.text_hit = geometry.title;
    geometry.align = 0.5;
    geometry
}

/// ColorOS 17 Tier L（404 × 168 DIP）统一三带音乐展开卡几何：
/// - Band 1 顶部信息带 (y=16, h=50)：50×50 封面 (r=12) + 实时歌词 (17.5px) / 歌名歌手 (13.5px) + 右上 30×30 音源角标
/// - Band 2 中部追光进度带 (y=70, h=28)：左 36px 当前时间 + 纯白光学追光条 (h=4 居中，28px 交互与光雾安全带) + 右 36px 总时长
/// - Band 3 底部媒体控制带 (y=102, h=52)：5 键均分，居中 52×52 中性磨砂播放/暂停圆钮
pub fn expanded_music_geometry(
    width: f64, layout: MusicLayout, mix: f64, scale: f64, font: f64, console_lyrics: bool,
) -> MusicGeometry {
    let mut g = music_geometry(width, layout, mix, scale, font);
    if console_lyrics && shows_music_console(mix) {
        g = music_console_lyrics(g, width);
    }
    // Band 2: 居中于 y=84 的追光进度带（总高 28px: y=70..98，留足上下 12px 凝光光雾空间）
    let track_y = 82.;
    let time_w = 36.;
    let gap = 9.;
    let track_x = 18. + time_w + gap; // 63
    let track_w = (width - 2. * track_x).max(60.); // 404 下为 278px
    g.track = Rect::new(track_x, track_y, track_w, 4.);
    g.progress_hit = Rect::new(track_x - 4., 70., track_w + 8., 28.);
    g.elapsed = Rect::new(18., 77., time_w, 14.);
    g.total = Rect::new(width - 18. - time_w, 77., time_w, 14.);
    g.seek_chip = Rect::new((width - 130.) * 0.5, 73., 130., 22.);

    // Band 3: 底部媒体控制带（y=102..154, cy=128，底距 14px）
    let transport_y = (128. * scale).round_ties_even() / scale;
    g.buttons = buttons_at(width, scale, transport_y);
    g.place_volume_popup(width);
    g.height = crate::island_layout::CARD_HEIGHT;
    g
}
/// 判断当前是否处于全新「光屿画廊 (Prism Stage)」首套主布局（SideBySide / FluidCloud 兼容别名）。
pub fn is_fluid_cloud(layout:MusicLayout,mix:f64)->bool{
    matches!(layout,MusicLayout::SideBySide|MusicLayout::FluidCloud)&&mix<0.35
}
/// 计算 Immersive 歌词沉浸布局激活权重。
pub fn immersion_amount(layout:MusicLayout,mix:f64,custom:bool)->f64{
    if custom||(layout!=MusicLayout::Immersive&&mix<3.01){0.}else{(mix-3.).clamp(0.,1.)}
}
/// Everything drawing, hit testing and seek share for one expanded music card.
///
/// `align` is the one horizontal anchor every consumer reads: 0 hugs the left edge,
/// 0.5 centres in the free space, 1 hugs the right edge. Drawing, the settings
/// preview and the clip rects all use this single number, so the preview can never
/// disagree with the island about where a line sits.
#[derive(Clone,Copy)]
pub struct MusicGeometry {
    pub cover:Rect,pub title:Rect,pub artist:Rect,pub lyric:Rect,pub secondary:Rect,
    pub status_dot:Rect,pub status_text:Rect,pub track:Rect,pub elapsed:Rect,pub total:Rect,
    pub buttons:[(i32,Rect);8],pub height:f64,pub progress_hit:Rect,pub text_hit:Rect,pub split:f64,pub align:f64,
    /// Small centred action shown when the player cannot seek; offers the enable flow.
    pub seek_chip:Rect,
    /// The A1 volume rail is a real input target, not paint-only decoration. The
    /// glyph remains button 16; this rail belongs to `volume::RAIL`.
    pub volume_rail:Rect,pub volume_hit:Rect,
}
fn lerp_rect(a:Rect,b:Rect,t:f64)->Rect{Rect::new(a.x+(b.x-a.x)*t,a.y+(b.y-a.y)*t,a.w+(b.w-a.w)*t,a.h+(b.h-a.h)*t)}
impl MusicGeometry {
    pub(crate) fn place_volume_popup(&mut self, width: f64) {
        self.volume_hit = Rect::default();
        self.volume_rail = Rect::default();
        let Some((_, button)) = self.buttons.iter().find(|(id, rect)| *id == 16 && rect.w > 0.) else { return };
        let center = button.y + button.h * 0.5;
        let left = (button.x + button.w * 0.5 - 95.).clamp(12., (width - 170.).max(12.));
        let top = if center >= 64. { center - 54. } else { center + 20. };
        self.volume_hit = Rect::new(left, top, 158., 34.);
        self.volume_rail = Rect::new(left + 48., top + 15., 96., 4.);
    }
    /// Blend two layouts. Geometry is the only thing that interpolates, so drawing and
    /// hit testing stay in lockstep on every frame of the transition.
    pub fn between(a:&Self,b:&Self,t:f64)->Self{
        let mut buttons=a.buttons;
        for (slot,other) in buttons.iter_mut().zip(b.buttons){slot.1=lerp_rect(slot.1,other.1,t);}
        Self{seek_chip:lerp_rect(a.seek_chip,b.seek_chip,t),cover:lerp_rect(a.cover,b.cover,t),title:lerp_rect(a.title,b.title,t),artist:lerp_rect(a.artist,b.artist,t),lyric:lerp_rect(a.lyric,b.lyric,t),secondary:lerp_rect(a.secondary,b.secondary,t),status_dot:lerp_rect(a.status_dot,b.status_dot,t),status_text:lerp_rect(a.status_text,b.status_text,t),track:lerp_rect(a.track,b.track,t),elapsed:lerp_rect(a.elapsed,b.elapsed,t),total:lerp_rect(a.total,b.total,t),buttons,height:a.height+(b.height-a.height)*t,progress_hit:lerp_rect(a.progress_hit,b.progress_hit,t),text_hit:lerp_rect(a.text_hit,b.text_hit,t),split:a.split+(b.split-a.split)*t,align:a.align+(b.align-a.align)*t,volume_rail:lerp_rect(a.volume_rail,b.volume_rail,t),volume_hit:lerp_rect(a.volume_hit,b.volume_hit,t)}
    }
}
/// `mix` is the live position: -1 console, 0 ColorOS 17 fluid cloud (side), 1 separated, 2 lyric focus, 3 lyric right, 4 immersive.
pub fn music_geometry(width:f64,_layout:MusicLayout,mix:f64,scale:f64,font:f64)->MusicGeometry{
    let _ = font;
    let snap = |v: f64| (v * scale).round_ties_even() / scale;
    let cy = snap(128.);
    let time_w = 36.;
    let track_x = 18. + time_w + 9.; // 63
    let track_w = (width - 2. * track_x).max(60.);
    let track = Rect::new(track_x, 82., track_w, 4.);
    let elapsed = Rect::new(18., 77., time_w, 14.);
    let total = Rect::new(width - 18. - time_w, 77., time_w, 14.);
    let progress_hit = Rect::new(track_x - 4., 70., track_w + 8., 28.);
    let seek_chip = Rect::new((width - 130.) * 0.5, 73., 130., 22.);
    let buttons = buttons_at(width, scale, cy);
    // ColorOS 17 标准音乐流体云主卡（404 × 168px, r = 30px, padding: 16 18 14 18）：
    // 左 50×50 封面 (x=18, y=16, r=12) + 13px 间距 + 中文字槽 (w = width - 141) + 12px 隔离 + 右 30×30 音源角标 (x=w-48, y=18)
    let mid_x = 18. + 50. + 13.; // 81
    let badge_x = width - 18. - 30.; // 356
    let mid_w = (badge_x - 12. - mid_x).max(80.); // 263
    let mut cos17_card = MusicGeometry {
        cover: Rect::new(18., 16., 50., 50.),
        // 第 1 行：实时歌词（17.5px / 600 / #FFF）；第 2 行：歌名 - 歌手（13.5px / 400 / 56% 白）
        lyric: Rect::new(mid_x, 18., mid_w, 24.),
        title: Rect::new(mid_x, 45., mid_w, 19.),
        artist: Rect::default(),
        secondary: Rect::default(),
        status_dot: Rect::new(badge_x, 18., 30., 30.),
        status_text: Rect::default(),
        track,
        elapsed,
        total,
        buttons,
        height: crate::island_layout::CARD_HEIGHT,
        progress_hit,
        text_hit: Rect::new(mid_x, 18., mid_w, 46.),
        split: 0.,
        align: 0.,
        seek_chip,
        volume_rail: Rect::default(),
        volume_hit: Rect::default(),
    };
    cos17_card.place_volume_popup(width);
    if mix < 0. {
        // Console 模式同样对齐 ColorOS 17 三带布局，右上角给 控台/歌词 切换留白
        let console_w = (width - 106. - 10. - mid_x).max(80.);
        let console = MusicGeometry {
            cover: Rect::new(18., 16., 50., 50.),
            lyric: Rect::new(mid_x, 18., console_w, 24.),
            title: Rect::new(mid_x, 45., (width - 18. - mid_x).max(80.), 19.),
            artist: Rect::default(),
            secondary: Rect::default(),
            status_dot: Rect::default(),
            status_text: Rect::default(),
            text_hit: Rect::new(mid_x, 18., console_w, 46.),
            ..cos17_card
        };
        return MusicGeometry::between(&cos17_card, &console, (-mix).min(1.));
    }
    // 布局 2：宽幅歌词（与 ColorOS 17 同源，顶部信息带左对齐，最大化中槽实时歌词宽度）
    let separated = MusicGeometry {
        cover: Rect::new(18., 16., 50., 50.),
        lyric: Rect::new(mid_x, 18., mid_w, 24.),
        title: Rect::new(mid_x, 45., mid_w, 19.),
        artist: Rect::default(),
        secondary: Rect::default(),
        status_dot: Rect::new(badge_x, 18., 30., 30.),
        text_hit: Rect::new(mid_x, 18., mid_w, 46.),
        split: 1.,
        align: 0.,
        ..cos17_card
    };
    // 布局 3：居中沉浸（顶部居中大歌词 + 副行歌名）
    let focus = MusicGeometry {
        cover: Rect::new(18., 16., 50., 50.),
        lyric: Rect::new(mid_x, 18., mid_w, 24.),
        title: Rect::new(mid_x, 45., mid_w, 19.),
        artist: Rect::default(),
        secondary: Rect::default(),
        status_dot: Rect::new(badge_x, 18., 30., 30.),
        text_hit: Rect::new(mid_x, 18., mid_w, 46.),
        split: 2.,
        align: 0.5,
        ..cos17_card
    };
    // 布局 4：右置封面镜像
    let right_text_w = (width - 18. - 50. - 13. - 18.).max(80.);
    let right = MusicGeometry {
        cover: Rect::new(width - 18. - 50., 16., 50., 50.),
        lyric: Rect::new(18., 18., right_text_w, 24.),
        title: Rect::new(18., 45., right_text_w, 19.),
        artist: Rect::default(),
        secondary: Rect::default(),
        status_dot: Rect::default(),
        text_hit: Rect::new(18., 18., right_text_w, 46.),
        split: 3.,
        align: 0.5,
        ..cos17_card
    };
    // 布局 5：无封面沉浸歌词
    let immersive = MusicGeometry {
        cover: Rect::new(18., 16., 0., 0.),
        lyric: Rect::new(18., 18., width - 36., 24.),
        title: Rect::new(18., 45., width - 36., 19.),
        artist: Rect::default(),
        secondary: Rect::default(),
        status_dot: Rect::default(),
        text_hit: Rect::new(18., 18., width - 36., 46.),
        split: 4.,
        align: 0.,
        ..cos17_card
    };
    if mix <= 1. {
        MusicGeometry::between(&cos17_card, &separated, mix.clamp(0., 1.))
    } else if mix <= 2. {
        MusicGeometry::between(&separated, &focus, (mix - 1.).clamp(0., 1.))
    } else if mix <= 3. {
        let t = (mix - 2.).clamp(0., 1.);
        let mut g = MusicGeometry::between(&focus, &right, t);
        let (anchor, sc) = if t < 0.5 { (focus.cover, 1. - t * 2.) } else { (right.cover, (t - 0.5) * 2.) };
        let cx = anchor.x + anchor.w * 0.5;
        let cy = anchor.y + anchor.h * 0.5;
        g.cover = Rect::new(cx - anchor.w * sc * 0.5, cy - anchor.h * sc * 0.5, anchor.w * sc, anchor.h * sc);
        g
    } else {
        MusicGeometry::between(&right, &immersive, (mix - 3.).clamp(0., 1.))
    }
}
/// Two decision chips replace the single offer while the user confirms a player restart.
pub fn seek_confirm_pair(chip:Rect)->(Rect,Rect){let w=96.;let gap=8.;let total=w*2.+gap;let x=chip.x+chip.w*0.5-total*0.5;let y=chip.y-1.;(Rect::new(x,y,w,26.),Rect::new(x+w+gap,y,w,26.))}
/// Compatibility entry point: both capsule modes share one expanded composition.
pub fn mini_music_geometry(width:f64,layout:MusicLayout,mix:f64,scale:f64,font:f64)->MusicGeometry{music_geometry(width,layout,mix,scale,font)}
#[derive(Debug,PartialEq)]
pub struct MusicCopy<'a>{pub header_title:&'a str,pub header_artist:&'a str,pub primary:&'a str,pub secondary:&'a str}
pub fn music_copy<'a>(title:&'a str,artist:&'a str,lyric:&'a str,next:&'a str)->MusicCopy<'a>{
    MusicCopy{header_title:title,header_artist:artist,primary:lyric,secondary:next}
}

/// A compact content stack; absent context has no reserved row.
#[derive(Clone,Copy,Debug)]pub struct ImmersiveTextGeometry{pub previous_y:f64,pub current_y:f64,pub secondary_y:f64,pub next_y:f64}
pub const IMMERSIVE_LINE_HEIGHT: f64 = 22.;
pub fn immersive_text_geometry(rows: u8, previous: bool, secondary: bool, next: bool, reveal: f64) -> ImmersiveTextGeometry {
    let main = if rows > 1 { 2. * IMMERSIVE_LINE_HEIGHT + 2. } else { IMMERSIVE_LINE_HEIGHT };
    let before = if previous { 14. } else { 0. };
    let after = if secondary { 15. } else { 0. };
    let tail = if next { 15. } else { 0. };
    let top = 54. + (90. - before - main - after - tail).max(0.) * 0.5;
    let current = top + before;
    let visible_current = if rows > 1 { 72. } else { 85. };
    let current_y = current + (visible_current - current) * reveal.clamp(0., 1.);
    ImmersiveTextGeometry {
        previous_y: top,
        current_y,
        secondary_y: current_y + main + 1.,
        next_y: current_y + main + after,
    }
}
#[cfg(test)]mod immersive_text_tests{use super::*;
 #[test]fn context_has_compact_gaps_for_one_or_two_lines(){for rows in [1,2]{let g=immersive_text_geometry(rows,true,true,true,0.);let h=if rows==1{22.}else{46.};assert_eq!(g.previous_y+14.,g.current_y);assert_eq!(g.secondary_y-(g.current_y+h),1.);assert_eq!(g.next_y,g.secondary_y+14.);assert!(g.next_y+15.<=144.);}}
 #[test]fn control_reveal_can_reverse_without_crossing_the_timeline(){for rows in [1,2]{let a=immersive_text_geometry(rows,true,true,true,0.);let b=immersive_text_geometry(rows,true,true,true,1.);let mid=immersive_text_geometry(rows,true,true,true,0.5);assert!((mid.current_y-(a.current_y+b.current_y)/2.).abs()<0.001);assert!(b.secondary_y+14.<=144.);}}
}
#[cfg(test)]mod immersive_geometry_tests{use super::*;
 #[test]fn immersive_has_the_shared_height_without_a_header_artwork_target(){for width in [404.,440.,592.]{for font in [11.,14.,17.,20.]{for scale in [1.,1.25,1.5,2.]{let g=music_geometry(width,MusicLayout::Immersive,4.,scale,font);assert_eq!(g.height,crate::island_layout::CARD_HEIGHT);assert_eq!(g.cover.w,0.);assert_eq!(g.cover.h,0.);assert!(!g.cover.contains(g.cover.x,g.cover.y));assert_eq!(g.lyric.x,18.);assert!(g.lyric.y+g.lyric.h<=g.title.y);assert!(g.title.y+g.title.h<g.progress_hit.y);for(id,r)in g.buttons{assert!(r.x>=18.&&r.x+r.w<=width-18.);assert!(r.y+r.h<=g.height-12.);assert!(r.y>=g.progress_hit.y+g.progress_hit.h);assert!(!r.contains(g.track.x+1.,g.track.y),"{id}");}}}}}
 #[test]fn immersive_transition_does_not_grow_the_card_or_snap_in_reverse(){for font in [11.,14.,20.]{for i in 0..=100{let mix=3.+i as f64/100.;let a=music_geometry(404.,MusicLayout::Immersive,mix,1.5,font);let b=music_geometry(404.,MusicLayout::LyricRight,mix,1.5,font);assert_eq!(a.height,crate::island_layout::CARD_HEIGHT);assert_eq!(a.cover,b.cover);assert_eq!(a.title,b.title);assert_eq!(a.buttons,b.buttons);assert!(a.cover.w>=0.&&a.cover.w<=50.);}}}
}
#[cfg(test)]mod copy_tests{use super::*;
    #[test]fn the_header_and_lyric_lines_keep_their_classic_sources(){
        let lines=music_copy("歌名","作者","当前歌词","下一行歌词");
        assert_eq!(lines,MusicCopy{header_title:"歌名",header_artist:"作者",primary:"当前歌词",secondary:"下一行歌词"});
    }
}
#[cfg(test)]
mod tests{
    use super::*;
    #[test]
    fn cos17_music_card_locks_tier_l_404x168_anchors() {
        let g = music_geometry(404., MusicLayout::SideBySide, 0., 1., 14.);
        assert_eq!(g.height, 168.);
        assert_eq!(g.cover, Rect::new(18., 16., 50., 50.));
        assert_eq!(g.lyric, Rect::new(81., 18., 263., 24.));
        assert_eq!(g.title, Rect::new(81., 45., 263., 19.));
        assert_eq!(g.status_dot, Rect::new(356., 18., 30., 30.));
        assert_eq!(g.track, Rect::new(63., 82., 278., 4.));
        assert_eq!(g.buttons[3], (4, Rect::new(176., 102., 52., 52.)));
    }
    #[test]fn every_layout_and_transition_keeps_uniform_artwork_and_text_clear(){
        let overlaps=|a:Rect,b:Rect|a.w>0.&&a.h>0.&&b.w>0.&&b.h>0.&&a.x<b.x+b.w&&b.x<a.x+a.w&&a.y<b.y+b.h&&b.y<a.y+a.h;
        for width in [404.,440.,592.]{for font in [11.,12.5,17.,20.]{
            for (layout,mix) in [(MusicLayout::SideBySide,0.),(MusicLayout::Separated,1.),(MusicLayout::LyricFocus,2.),(MusicLayout::LyricRight,3.)]{
                let g=music_geometry(width,layout,mix,1.5,font);
                assert_eq!(g.track.h,4.);
                assert_eq!(g.cover.w,g.cover.h);
                assert_eq!(g.cover.w,50.);
                for text in [g.title,g.artist,g.lyric,g.secondary]{assert!(!overlaps(g.cover,text),"cover overlaps text in {layout:?}");}
                assert!(g.lyric.y+g.lyric.h<=g.title.y);
                assert!(!overlaps(g.title,g.lyric),"title overlaps lyric in {layout:?}");
                assert!(g.track.y>=g.title.y+g.title.h+12.);
                assert!(g.lyric.x>=18.&&g.lyric.x+g.lyric.w<=width-18.);
                assert!(g.buttons[3].1.y+g.buttons[3].1.h<=g.height-12.);
            }
            for step in 0..=24{
                let mix=step as f64/8.;
                let g=music_geometry(width,MusicLayout::SideBySide,mix,1.5,font);
                assert_eq!(g.track.h,4.);
                assert_eq!(g.cover.w,g.cover.h);
                assert!(g.buttons[3].1.y+g.buttons[3].1.h<=g.height-12.);
            }
        }}
        for (layout,align) in [(MusicLayout::SideBySide,0.),(MusicLayout::Separated,0.),(MusicLayout::LyricFocus,0.5),(MusicLayout::LyricRight,0.5)]{
            assert_eq!(music_geometry(404.,layout,layout.position(),1.5,12.5).align,align);
        }
    }
    #[test]fn the_right_layout_mirrors_the_side_artwork(){
        let b=music_geometry(404.,MusicLayout::LyricRight,3.,1.5,12.5);
        assert_eq!((b.cover.x,b.cover.y,b.cover.w,b.cover.h),(336.,16.,50.,50.));
        assert_eq!((b.lyric.x,b.title.x),(18.,18.));
        assert_eq!(b.align,0.5);
        assert!(b.cover.x>=b.title.x+b.title.w+12.);
        assert!(b.cover.x>=b.lyric.x+b.lyric.w+12.);
        assert_eq!(b.height,crate::island_layout::CARD_HEIGHT);
    }
}

#[cfg(test)]mod cover_corner_tests{use super::*;
 #[test]fn artwork_uses_cos17_12px_radius_for_50px_cover_and_half_radius_otherwise(){
  assert_eq!(cover_corner_radius(30.,50.,50.),12.);
  for edge in [40.,56.,68.]{for radius in [8.,16.,30.,48.]{assert_eq!(cover_corner_radius(radius,edge,edge),(radius*0.5).min(edge/2.));}}
  assert_eq!(cover_corner_radius(30.,68.,68.),15.);assert_eq!(cover_corner_radius(30.,40.,40.),15.);
 }
}

#[cfg(test)]mod volume_geometry_tests{use super::*;
 #[test]fn volume_targets_share_the_baseline_and_clear_every_other_button(){
  let overlaps=|a:Rect,b:Rect|a.x<b.x+b.w&&b.x<a.x+a.w&&a.y<b.y+b.h&&b.y<a.y+a.h;
  for width in [404.,440.,592.]{for scale in [1.,1.25,1.5,2.]{for i in 0..=32{
   let mix=i as f64/8.;
   let g=music_geometry(width,MusicLayout::SideBySide,mix,scale,20.);
   let volume=g.buttons.iter().find(|(id,_)|*id==16).unwrap().1;
   let heart=g.buttons.iter().find(|(id,_)|*id==9).unwrap().1;
   assert!((heart.x - 26.).abs() <= 1.0);
   assert!((volume.x + volume.w - (width - 26.)).abs() <= 1.0);
   assert!((heart.y+heart.h/2.-(volume.y+volume.h/2.)).abs()<0.001);
   for(id,r)in g.buttons{if id!=16{assert!(!overlaps(r,volume),"btn {id} overlaps volume at mix={mix}");}}
  }}}
 }
}

#[cfg(test)]mod fluid_cloud_layout_tests{use super::*;
 #[test]fn fluid_cloud_keeps_disjoint_artwork_wide_lyric_stage_and_safe_controls(){
  let overlaps=|a:Rect,b:Rect|a.w>0.&&a.h>0.&&b.w>0.&&b.h>0.&&a.x<b.x+b.w&&b.x<a.x+a.w&&a.y<b.y+b.h&&b.y<a.y+a.h;
  assert_eq!(MusicLayout::from_setting("FluidCloud"),MusicLayout::SideBySide);
  for value in ["Console","SideBySide","Separated","LyricFocus","LyricRight","Immersive","FluidCloud","","unknown","custom"] {
   assert_eq!(MusicLayout::from_setting(value),MusicLayout::SideBySide,"{value}");
   assert_eq!(MusicLayout::from_setting(value).position(),0.);
  }
  assert_eq!(MusicLayout::SideBySide.position(),0.);
  assert!(is_fluid_cloud(MusicLayout::SideBySide,0.));
  assert_eq!(immersion_amount(MusicLayout::SideBySide,0.,false),0.);
  for width in [404.,440.,592.]{for scale in [1.,1.25,1.5,2.]{for font in [11.,14.,17.,20.]{
   let g=music_geometry(width,MusicLayout::SideBySide,0.,scale,font);
   assert_eq!(g.height,168.);
   assert_eq!((g.cover.x,g.cover.y,g.cover.w,g.cover.h),(18.,16.,50.,50.));
   assert_eq!((g.status_dot.y,g.status_dot.w,g.status_dot.h),(18.,30.,30.));
   assert_eq!(g.lyric.x,81.);
   assert_eq!(g.title.x,81.);
   for text in [g.title,g.lyric]{assert!(!overlaps(g.cover,text));}
   assert!(g.status_dot.x+g.status_dot.w<=width-18.);
   assert_eq!(g.track.y,82.);
   let find_btn=|target:i32|g.buttons.iter().find(|(id,_)|*id==target).unwrap().1;
   let (b3,b4,b5,b9,b16)=(find_btn(3),find_btn(4),find_btn(5),find_btn(9),find_btn(16));
   assert_eq!((b4.w,b4.h),(52.,52.));
   assert_eq!((b9.w,b3.w,b5.w,b16.w),(38.,38.,38.,38.));
   assert!((b3.y+b3.h/2.-(b4.y+b4.h/2.)).abs()<0.01&&(b5.y+b5.h/2.-(b4.y+b4.h/2.)).abs()<0.01);
   for i in 0..g.buttons.len(){for j in i+1..g.buttons.len(){assert!(!overlaps(g.buttons[i].1,g.buttons[j].1));}}
   for(_,r)in g.buttons{assert!(r.x>=18.&&r.x+r.w<=width-18.);assert!(r.y+r.h<=g.height-12.+0.5/scale);}
  }}}
 }
}

#[cfg(test)]
mod obsidian_geometry_tests {
    use super::*;

    #[test]
    fn default_expansion_keeps_art_lyrics_timeline_and_transport_separate() {
        let dimensions = crate::island_layout::Layout::new(250.).card;
        assert_eq!(dimensions.w, 404.);
        assert_eq!(dimensions.h, 168.);
        assert_eq!(music_height(0., 14.), 168.);
        for scale in [1., 1.25, 1.5, 2.] {
            for font in [12.5, 14., 20.] {
                let g = music_geometry(dimensions.w, MusicLayout::SideBySide, 0., scale, font);
                assert!(g.cover.x + g.cover.w + 12. <= g.lyric.x);
                assert!(g.title.y + g.title.h < g.progress_hit.y);
                assert!(g.progress_hit.y + g.progress_hit.h < g.buttons[3].1.y);
                let c = |r: Rect| r.x + r.w * 0.5;
                assert!((c(g.buttons[3].1) - dimensions.w * 0.5).abs() <= 0.5 / scale + 1e-9);
                assert!(((c(g.buttons[2].1) + c(g.buttons[4].1)) / 2. - c(g.buttons[3].1)).abs() <= 0.5 / scale + 1e-9);
                for (i, (_, left)) in g.buttons.iter().enumerate() {
                    for (_, right) in &g.buttons[i + 1..] {
                        assert!(left.x + left.w <= right.x || right.x + right.w <= left.x);
                    }
                }
            }
        }
    }
}

#[cfg(test)]
mod compact_shell_tests {
    use super::*;
    use crate::island_layout::{CARD_HEIGHT, CARD_WIDTH};

    #[test]
    fn compact_presets_keep_the_same_footer_within_the_small_shell() {
        for scale in [1., 1.25, 1.5, 2.] {
            for font in [11., 12.5, 17., 20.] {
                let base = expanded_music_geometry(CARD_WIDTH, MusicLayout::Console, -1., scale, font, false);
                for (layout, tab) in [(MusicLayout::Console, false), (MusicLayout::Console, true),
                    (MusicLayout::SideBySide, false), (MusicLayout::Separated, false),
                    (MusicLayout::LyricFocus, false), (MusicLayout::Immersive, false)] {
                    let g = expanded_music_geometry(CARD_WIDTH, layout, layout.position(), scale, font, tab);
                    assert_eq!(g.height, CARD_HEIGHT);
                    assert_eq!(g.track, base.track);
                    assert_eq!(g.progress_hit, base.progress_hit);
                    if g.secondary.h > 0. {
                        assert!(g.lyric.y + g.lyric.h <= g.secondary.y);
                        assert!(g.secondary.y + g.secondary.h < g.progress_hit.y);
                    }
                    assert!(g.cover.y + g.cover.h < g.progress_hit.y);
                    for (_, button) in g.buttons {
                        assert!(button.y >= g.progress_hit.y + g.progress_hit.h);
                        assert!(button.y + button.h <= CARD_HEIGHT - 12.);
                    }
                }
            }
        }
    }
}
