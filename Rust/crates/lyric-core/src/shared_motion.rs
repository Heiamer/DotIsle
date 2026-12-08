//! Closed-form damped springs: retarget without losing velocity; sleep when settled.
#[derive(Clone,Copy,Debug)]pub struct Spring{pub value:f64,pub target:f64,velocity:f64,pub stiffness:f64,pub damping:f64}
impl Spring{
    pub const fn new(value:f64)->Self{Self{value,target:value,velocity:0.,stiffness:380.,damping:0.82}}
    pub fn snap(&mut self,value:f64){self.value=value;self.target=value;self.velocity=0.;}
    pub fn set_velocity(&mut self,velocity:f64){self.velocity=if velocity.is_finite(){velocity.clamp(-10000.,10000.)}else{0.};}
    pub fn settled(&self)->bool{(self.value-self.target).abs()<0.002&&self.velocity.abs()<0.02}
    pub fn tick(&mut self,dt:f64,reduced:bool)->bool{if !self.target.is_finite(){self.snap(0.);return true}if reduced||!self.value.is_finite()||!self.velocity.is_finite(){let changed=!self.settled();self.snap(self.target);return changed}if self.settled(){self.snap(self.target);return false}if !dt.is_finite()||dt<=0.{return false}let dt=dt.min(10.);let omega=if self.stiffness.is_finite(){self.stiffness.clamp(1.,10000.).sqrt()}else{380f64.sqrt()};let z=if self.damping.is_finite(){self.damping.clamp(0.05,0.999)}else{0.82};let wd=omega*(1.-z*z).sqrt();let x=self.value-self.target;let a=x;let b=(self.velocity+z*omega*x)/wd;let e=(-z*omega*dt).exp();let c=(wd*dt).cos();let s=(wd*dt).sin();self.value=self.target+e*(a*c+b*s);self.velocity=e*((-z*omega)*(a*c+b*s)+wd*(-a*s+b*c));true}
}
/// ColorOS 17 拖拽跟随弹簧：k=600，c=38（阻尼比 38 / (2·√600) ≈ 0.776）。
pub const DRAG_FOLLOW_STIFFNESS:f64=600.;
/// `Spring.damping` 是阻尼比，不是绝对阻尼系数。
pub const DRAG_FOLLOW_DAMPING:f64=0.7757;
/// 松手回弹弹簧：k=320，c=24（阻尼比 24 / (2·√320) ≈ 0.671）。
pub const DRAG_RELEASE_STIFFNESS:f64=320.;
pub const DRAG_RELEASE_DAMPING:f64=0.6708;
/// 指针按下瞬间的按压回弹缩放目标（skill 铁律：按钮按压 scale(0.985)）。
pub const DRAG_PRESS_SCALE:f64=0.985;
/// 未按压 / 松手归位后的缩放目标。
pub const DRAG_REST_SCALE:f64=1.;
/// ColorOS 17 对数阻尼拖拽拉伸（DIP 单位）。
///
/// `damp(d) = sign(d) · 26 · ln(1 + |d| / 26)`，纵向拉伸略强、横向略收缩，
/// 保证整体体积在拖拽时只发生柔和的各向异性变化。`elastic_drag(0,0)` 恒为
/// `(0,0,1,1)`，即静止时没有任何位移与缩放。
pub fn elastic_drag(dx:f64,dy:f64)->(f64,f64,f64,f64){
    let r=26.0_f64;
    let sign=|d:f64| if d>0.0{1.0}else if d<0.0{-1.0}else{0.0};
    let damp=|d:f64| sign(d)*r*(1.0+d.abs()/r).ln();
    let ox=damp(dx);
    let oy=damp(dy);
    let sx=1.0+(ox.abs()/240.0).min(0.085)-(oy.abs()/360.0).min(0.035);
    let sy=1.0+(oy.abs()/220.0).min(0.085)-(ox.abs()/380.0).min(0.035);
    (ox,oy,sx,sy)
}
#[cfg(test)]mod tests{use super::*;#[test]fn retargets_with_velocity_and_settles(){let mut s=Spring::new(0.);s.target=100.;for _ in 0..6{s.tick(1./60.,false);}let before=s.value;let v=s.velocity;s.target=20.;assert_eq!(s.value,before);assert_eq!(s.velocity,v);for _ in 0..180{s.tick(1./60.,false);}assert!(s.settled());}#[test]fn reduced_motion_is_immediate(){let mut s=Spring::new(0.);s.target=1.;s.tick(0.01,true);assert_eq!(s.value,1.);assert!(s.settled());}
#[test]fn elastic_drag_is_identity_at_rest(){let(o_x,o_y,s_x,s_y)=elastic_drag(0.,0.);assert_eq!((o_x,o_y),(0.,0.));assert_eq!((s_x,s_y),(1.,1.));}
#[test]fn elastic_drag_follows_direction_and_mirrors_sign(){let(a_x,_a_y,a_sx,a_sy)=elastic_drag(120.,0.);let(b_x,_b_y,b_sx,b_sy)=elastic_drag(-120.,0.);assert!(a_x>0.&&b_x<0.);assert!((a_x+b_x).abs()<1e-9);assert!((a_sx-b_sx).abs()<1e-9);assert!((a_sy-b_sy).abs()<1e-9);assert!(a_sx>1.&&a_sy<1.);let(_c_x,c_y,c_sx,c_sy)=elastic_drag(0.,120.);assert!(c_y>0.);assert!(c_sy>1.&&c_sx<1.);}
#[test]fn elastic_drag_clamps_scale_against_huge_offsets(){for d in [1e3,1e4,1e6]{let(_ox,_oy,sx,sy)=elastic_drag(d,d);assert!(sx<=1.085&&sx>=0.965);assert!(sy<=1.085&&sy>=0.965);let(_ox,_oy,nx,ny)=elastic_drag(-d,-d);assert!(nx<=1.085&&nx>=0.965);assert!(ny<=1.085&&ny>=0.965);}let(_,_,sx,sy)=elastic_drag(240.,0.);assert!((sx-1.085).abs()<1e-9);let(_,_,sx,sy)=elastic_drag(0.,220.);assert!((sy-1.085).abs()<1e-9);}
#[test]fn drag_spring_constants_match_coloros17_physics(){assert!((DRAG_FOLLOW_DAMPING-38.0/(2.0*600f64.sqrt())).abs()<0.001);assert!((DRAG_RELEASE_DAMPING-24.0/(2.0*320f64.sqrt())).abs()<0.001);assert_eq!(DRAG_PRESS_SCALE,0.985);assert_eq!(DRAG_REST_SCALE,1.0);}
#[test]fn release_spring_settles_within_one_second(){let mut s=Spring::new(1.085);s.target=DRAG_REST_SCALE;s.stiffness=DRAG_RELEASE_STIFFNESS;s.damping=DRAG_RELEASE_DAMPING;for _ in 0..60{s.tick(1./60.,false);}assert!(s.settled(),"value={} velocity={}",s.value,s.velocity);let mut o=Spring::new(0.4);o.target=0.;o.stiffness=DRAG_RELEASE_STIFFNESS;o.damping=DRAG_RELEASE_DAMPING;for _ in 0..60{o.tick(1./60.,false);}assert!(o.settled());}}
