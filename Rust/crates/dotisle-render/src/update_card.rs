//! Shared update foreground for the island and the out-of-process Vello takeover window.
//!
//! ColorOS 17 流体设计 / 凝光视效：深色烟熏水晶卡片、纯白光学彗星进度条、
//! 中性玻璃图标座与安静的两级文本。几何函数（`primary` / `close` / `skip` /
//! `ring_center`）保持不变，命中测试仍由 `lyric-native::layout` 复用。
use vello::{Scene,kurbo::{Affine,BezPath,Circle,Line,Rect as KRect,Stroke},peniko::Fill};
use crate::draw::{self,Text,Icon,rect};
#[derive(Clone,Copy)]pub struct Style{pub primary:u32,pub on_primary:u32,pub on_surface:u32,pub muted:u32,pub outline:u32}
pub struct Presentation<'a>{pub title:&'a str,pub value:&'a str,pub subtitle:&'a str,pub progress:f64,pub time_ms:f64,pub animate:bool,pub close:bool,pub action:Option<&'a str>,pub feedback:f32,pub skip:bool,pub skip_feedback:f32}
pub fn primary(w:f64,h:f64)->vello::kurbo::Rect{let mini=h<180.;rect(20.,h-if mini{48.}else{56.},w-40.,if mini{36.}else{40.})}
pub fn close(w:f64)->vello::kurbo::Rect{rect(w-60.,8.,44.,44.)}
pub fn skip(w:f64)->vello::kurbo::Rect{rect(w-142.,54.,120.,26.)}
/// Centre and radius of the progress ring for a card of height `h`.
pub fn ring_center(h:f64)->((f64,f64),f64){if h<180.{((42.,38.),18.)}else{((58.,100.),28.)}}
pub fn ring(scene:&mut Scene,c:(f64,f64),r:f64,p:f64,time:f64,animate:bool,track:u32,green:u32,width:f64){
 draw::ring(scene,c,r,1.,track,width);let fraction=if p<0.{0.22}else{p.clamp(0.,1.)};if fraction<=0.{return}let start=if p<0.&&animate{time/1200.*std::f64::consts::TAU}else{-std::f64::consts::FRAC_PI_2};let mut path=BezPath::new();let n=(fraction*120.).ceil().max(2.)as usize;for i in 0..=n{let a=start+fraction*std::f64::consts::TAU*i as f64/n as f64;let pt=(c.0+r*a.cos(),c.1+r*a.sin());if i==0{path.move_to(pt)}else{path.line_to(pt)}}scene.stroke(&Stroke::new(width).with_caps(vello::kurbo::Cap::Round),Affine::IDENTITY,draw::color(green),None,&path);
}
fn line(text:&mut Text,scene:&mut Scene,value:&str,x:f64,y:f64,size:f32,color:u32,bold:bool,width:f64){text.draw(scene,value,x,y,size,color,bold,width);}
fn right_line(text:&mut Text,scene:&mut Scene,value:&str,right:f64,y:f64,size:f32,color:u32,bold:bool,max:f64){let width=text.measure(value,size,bold).min(max);line(text,scene,value,right-width,y,size,color,bold,max);}
/// 半透明玻璃填充。`fill`/`fill_rounded` 会强制不透明，控件层需要单独一条路径。
fn glass_fill(scene:&mut Scene,r:KRect,radius:f64,alpha:f32){scene.fill(Fill::NonZero,Affine::IDENTITY,draw::alpha(0xffffff,alpha.clamp(0.,1.)),None,&draw::rounded_rect(r,radius));}
fn glass_stroke(scene:&mut Scene,r:KRect,radius:f64,alpha:f32,width:f64){scene.stroke(&Stroke::new(width),Affine::IDENTITY,draw::alpha(0xffffff,alpha.clamp(0.,1.)),None,&draw::rounded_rect(r,radius));}
/// 卡片顶部的 1px 中性细玻璃丝光；沿用灵动岛卡片的顶边高光。
fn top_filament(scene:&mut Scene,w:f64,h:f64,mini:bool){
 let inset=if mini{h/2.}else{28.};
 if w<=inset*2.+16.{return}
 scene.stroke(&Stroke::new(1.),Affine::IDENTITY,draw::alpha(0xffffff,0.22),None,&Line::new((inset,1.2),(w-inset,1.2)));
}
/// 光学彗星的往复曲线：两端减速、中段匀速，避免机械三角波。
fn comet_travel(phase:f64)->f64{
 let u=phase.rem_euclid(2.);let tri=if u<=1.{u}else{2.-u};
 0.5-0.5*(std::f64::consts::PI*tri).cos()
}
/// 纯白光学彗星进度条。确定进度填充白色光轨并保留发光头；不确定进度让
/// 一段白色胶囊缓慢往复，首端带光晕，落在中性磨砂轨道上。
fn comet_progress(scene:&mut Scene,r:KRect,progress:f64,time_ms:f64,animate:bool){
 let radius=r.height()/2.;glass_fill(scene,r,radius,0.16);
 if progress>=0.{
  let fraction=progress.clamp(0.,1.);if fraction<=0.{return}
  let filled=KRect::new(r.x0,r.y0,r.x0+r.width()*fraction,r.y1);
  scene.draw_blurred_rounded_rect(Affine::IDENTITY,filled,draw::alpha(0xffffff,0.22),radius,4.);
  scene.fill(Fill::NonZero,Affine::IDENTITY,draw::alpha(0xffffff,0.96),None,&draw::rounded_rect(filled,radius));
  let head=filled.x1;let cy=r.center().y;let flare=KRect::new(head-radius*1.4,cy-radius*1.6,head+radius*0.4,cy+radius*1.6);
  scene.draw_blurred_rounded_rect(Affine::IDENTITY,flare,draw::alpha(0xffffff,0.34),radius*1.2,radius*0.8);
  draw::circle(scene,head-radius*0.45,cy,radius*0.72,0xffffff);
  return;
 }
 let head_w=(r.width()*0.26).max(r.height()*11.).min(r.width());
 let phase=if animate{time_ms/1400.}else{0.35};
 let ease=comet_travel(phase);
 let x=r.x0+(r.width()-head_w)*ease;
 let cy=r.center().y;
 let bloom=KRect::new(x-r.height()*1.5,cy-r.height()*2.,x+head_w+r.height()*2.,cy+r.height()*2.);
 scene.draw_blurred_rounded_rect(Affine::IDENTITY,bloom,draw::alpha(0xffffff,0.24),r.height()*2.,r.height()*1.6);
 let head=KRect::new(x,r.y0,x+head_w,r.y1);
 scene.fill(Fill::NonZero,Affine::IDENTITY,draw::alpha(0xffffff,0.96),None,&draw::rounded_rect(head,radius));
 draw::circle(scene,x+head_w-radius*0.35,cy,radius*0.78,0xffffff);
}
/// 逐字测量折行，最多两行；显式换行优先，末行由绘制端负责省略号。
fn wrapped(text:&mut Text,value:&str,size:f32,bold:bool,width:f64)->Vec<String>{
 let mut lines=Vec::new();let mut current=String::new();
 for ch in value.chars(){
  if ch=='\n'{if !current.is_empty(){lines.push(std::mem::take(&mut current));}continue}
  let mut next=current.clone();next.push(ch);
  if !current.is_empty()&&text.measure(&next,size,bold)>width{lines.push(std::mem::take(&mut current));}
  current.push(ch);
 }
 if !current.is_empty(){lines.push(current)}
 lines
}
pub fn paint(scene:&mut Scene,text:&mut Text,w:f64,h:f64,style:Style,p:&Presentation<'_>){
 let mini=h<180.;let ink=style.on_surface;
 top_filament(scene,w,h,mini);
 if mini{
  let tile=32.;let tx=16.;let ty=14.;let title_x=tx+tile+12.;
  glass_fill(scene,rect(tx,ty,tile,tile),10.,0.10);
  glass_stroke(scene,rect(tx+0.5,ty+0.5,tile-1.,tile-1.),9.5,0.08,1.);
  draw::icon(scene,Icon::Island,tx+7.,ty+7.,18.,ink);
  if p.close{let r=close(w);glass_fill(scene,rect(r.center().x-14.,r.center().y-14.,28.,28.),14.,0.08);draw::icon(scene,Icon::Close,r.center().x-9.,r.center().y-9.,18.,style.muted);}
  let reserved=if p.close{52.}else{16.};
  let title_max=(w-title_x-reserved).max(0.);
  line(text,scene,p.title,title_x,ty+1.,13.,ink,true,title_max);
  let lines=wrapped(text,p.subtitle,12.,false,title_max);
  if let Some(first)=lines.first(){line(text,scene,first,title_x,ty+18.,12.,style.muted,false,title_max);}
  if !p.value.trim().is_empty()&&!p.close{right_line(text,scene,p.value,w-16.,ty+3.,12.,ink,true,56.);}
  if p.progress>=1.&&!p.close{let cx=w-30.;let cy=ty+tile/2.;scene.fill(Fill::NonZero,Affine::IDENTITY,draw::alpha(0xffffff,0.14),None,&Circle::new((cx,cy),12.));draw::icon(scene,Icon::Check,cx-8.,cy-8.,16.,ink);}
  if p.action.is_none(){comet_progress(scene,rect(tx,h-22.,w-tx*2.,3.),p.progress,p.time_ms,p.animate);}
  if let Some(action)=p.action{let r=primary(w,h);draw::fill_rounded(scene,r,r.height()/2.,style.primary);if p.feedback>0.{scene.fill(Fill::NonZero,Affine::IDENTITY,draw::alpha(style.on_primary,p.feedback),None,&draw::rounded_rect(r,r.height()/2.));}text.centered(scene,action,r,12.,style.on_primary,true);}
  return;
 }
 let pad=24.;let tile=44.;let tx=pad;let ty=20.;let text_x=tx+tile+14.;
 glass_fill(scene,rect(tx,ty,tile,tile),14.,0.10);
 glass_stroke(scene,rect(tx+0.5,ty+0.5,tile-1.,tile-1.),13.5,0.08,1.);
 draw::icon(scene,Icon::Island,tx+11.,ty+11.,22.,ink);
 line(text,scene,"软件更新",text_x,ty+1.,12.,style.muted,true,w-text_x-pad);
 line(text,scene,p.title,text_x,ty+18.,15.,ink,true,w-text_x-pad-46.);
 let subtitle_max=(w-text_x-pad).max(0.);
 let lines=wrapped(text,p.subtitle,12.,false,subtitle_max);
 for(i,value)in lines.iter().take(2).enumerate(){line(text,scene,value,text_x,ty+42.+i as f64*16.,12.,style.muted,false,subtitle_max);}
 if !p.value.trim().is_empty(){right_line(text,scene,p.value,w-pad,ty+2.,12.,ink,true,72.);}
 if p.progress>=1.{let cx=w-pad-14.;let cy=ty+tile/2.;scene.fill(Fill::NonZero,Affine::IDENTITY,draw::alpha(0xffffff,0.14),None,&Circle::new((cx,cy),14.));draw::icon(scene,Icon::Check,cx-9.,cy-9.,18.,ink);}
 if p.skip{let r=skip(w);glass_fill(scene,r,r.height()/2.,0.10);if p.skip_feedback>0.{glass_fill(scene,r,r.height()/2.,p.skip_feedback);}text.centered(scene,"不再提醒",r,12.,style.muted,true);}
 let bar_y=if p.action.is_some(){primary(w,h).y0-22.}else{h-64.};
 comet_progress(scene,rect(pad,bar_y,w-pad*2.,4.),p.progress,p.time_ms,p.animate);
 if p.action.is_none(){
  line(text,scene,"点屿更新服务",pad,h-30.,12.,style.muted,false,w-pad*2.);
  let hint=if p.progress>=1.{"已完成，可继续使用"}else{"请保持点屿运行"};
  right_line(text,scene,hint,w-pad,h-30.,12.,style.muted,false,(w-pad*2.).min(180.));
 }
 if p.close{let r=close(w);draw::icon(scene,Icon::Close,r.center().x-10.,r.center().y-10.,20.,style.muted);}
 if let Some(action)=p.action{let r=primary(w,h);draw::fill_rounded(scene,r,r.height()/2.,style.primary);if p.feedback>0.{scene.fill(Fill::NonZero,Affine::IDENTITY,draw::alpha(style.on_primary,p.feedback),None,&draw::rounded_rect(r,r.height()/2.));}text.centered(scene,action,r,13.,style.on_primary,true);}
}
#[cfg(test)]
mod comet_tests{
 use super::*;
 #[test]fn travel_starts_and_ends_at_rest_and_mirrors(){let zero=comet_travel(0.);let mid=comet_travel(0.5);let one=comet_travel(1.);assert!(zero.abs()<1e-9);assert!((mid-0.5).abs()<1e-9);assert!((one-1.).abs()<1e-9);assert!((comet_travel(1.5)-mid).abs()<1e-9);assert!((comet_travel(2.)-zero).abs()<1e-9);}
 #[test]fn travel_stays_inside_the_track_for_long_phases(){for step in 0..2000{let value=comet_travel(step as f64*0.013);assert!(value>=-1e-9&&value<=1.+1e-9,"phase {step} -> {value}");}}
 #[test]fn wrap_keeps_explicit_breaks_and_never_exceeds_two_lines(){let mut text=Text::empty();let lines=wrapped(&mut text,"正在保存数据\n并安装，请勿关闭…",12.,false,400.);assert_eq!(lines.len(),2);assert_eq!(lines[0],"正在保存数据");assert!(lines[1].starts_with("并安装"));}
}