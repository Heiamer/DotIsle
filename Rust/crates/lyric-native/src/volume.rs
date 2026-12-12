//! Default playback endpoint only. Resolve per interaction so device switches
//! never leave the music controls attached to an unplugged device.
use std::time::{Duration,Instant};
use windows::{core::Result,Win32::{Devices::FunctionDiscovery::PKEY_Device_FriendlyName,Media::Audio::{eRender,eMultimedia,IMMDevice,IMMDeviceEnumerator,MMDeviceEnumerator,Endpoints::IAudioEndpointVolume},System::{Com::{CoCreateInstance,CLSCTX_ALL,STGM_READ,StructuredStorage::{PROPVARIANT,PropVariantClear}},Variant::VT_LPWSTR}}};

pub const BUTTON:i32=16;
/// Read-only endpoint probe used by isolated interaction fixtures to prove a
/// demo rail drag never moved the real default device.
pub fn probe_level()->Option<u8>{unsafe{endpoint().ok().and_then(|e|e.GetMasterVolumeLevelScalar().ok())}.map(|v|(v.clamp(0.,1.)*100.).round() as u8)}
/// The shared A1 volume rail. Distinct from the speaker glyph so the glyph keeps
/// its hover tooltip while a press anywhere on the rail starts bounded dragging.
pub const RAIL:i32=17;
pub fn popup_visible(hover: i32, pressed: i32) -> bool {
    pressed == RAIL || (matches!(hover, BUTTON | RAIL) && matches!(pressed, 0 | BUTTON))
}
pub struct Volume{pub level:Option<u8>,pub muted:bool,pub device_name:Option<String>,remainder:i32,last_read:Instant}
impl Default for Volume{fn default()->Self{Self{level:None,muted:false,device_name:None,remainder:0,last_read:Instant::now()-Duration::from_secs(1)}}}
unsafe fn default_device()->Result<IMMDevice>{
 let enumerator:IMMDeviceEnumerator=CoCreateInstance(&MMDeviceEnumerator,None,CLSCTX_ALL)?;
 enumerator.GetDefaultAudioEndpoint(eRender,eMultimedia)
}
unsafe fn endpoint()->Result<IAudioEndpointVolume>{
 default_device()?.Activate(CLSCTX_ALL,None)
}
fn read_string(mut value:PROPVARIANT)->Option<String>{let v=unsafe{&value.Anonymous.Anonymous};let result=if v.vt.0==VT_LPWSTR.0{let text=unsafe{v.Anonymous.pwszVal};if text.is_null(){None}else{unsafe{text.to_string()}.ok()}}else{None};unsafe{let _=PropVariantClear(&mut value);}result}
unsafe fn friendly_name()->Option<String>{
 let device=default_device().ok()?;
 let store=device.OpenPropertyStore(STGM_READ).ok()?;
 read_string(store.GetValue(&PKEY_Device_FriendlyName).ok()?).filter(|name|!name.trim().is_empty())
}
fn wheel_steps(remainder:&mut i32,delta:i16)->i32{*remainder+=delta as i32;let steps=*remainder/120;*remainder%=120;steps}
fn adjusted(level:f32,steps:i32)->f32{(level+steps as f32*0.02).clamp(0.,1.)}
impl Volume{
 pub fn refresh(&mut self,force:bool){
  if !force&&self.last_read.elapsed()<Duration::from_millis(500){return} self.last_read=Instant::now();
  let value=unsafe{endpoint().and_then(|e|Ok((e.GetMasterVolumeLevelScalar()?,e.GetMute()?.as_bool())))};
  let device=unsafe{friendly_name()};
  match value{Ok((level,muted))=>{self.level=Some((level.clamp(0.,1.)*100.).round() as u8);self.muted=muted;self.device_name=device},Err(_)=>{self.level=None;self.muted=false;self.device_name=None}}
 }
 /// Write one bounded rail position to the real default endpoint. The app calls
 /// this only outside demo fixtures, where the fixture updates its in-memory level.
 pub fn set_fraction(&mut self,fraction:f64)->Result<()>{
  let value=fraction.clamp(0.,1.);
  let endpoint=unsafe{endpoint()}?;
  unsafe{endpoint.SetMasterVolumeLevelScalar(value as f32,std::ptr::null())?;
   if value>0.&&endpoint.GetMute()?.as_bool(){endpoint.SetMute(false,std::ptr::null())?;}}
  self.level=Some((value*100.).round() as u8);self.muted=false;
  Ok(())
 }
 pub fn wheel(&mut self,delta:i16,demo:bool){
  let steps=wheel_steps(&mut self.remainder,delta);if steps==0{return}
  if demo {
   self.level=self.level.map(|level|(level as i32+2*steps).clamp(0,100) as u8);
   if steps>0 {self.muted=false;}
   return
  }
  let result=unsafe{endpoint().and_then(|e|{let old=e.GetMasterVolumeLevelScalar()?;let next=adjusted(old,steps);e.SetMasterVolumeLevelScalar(next,std::ptr::null())?;if steps>0&&e.GetMute()?.as_bool(){e.SetMute(false,std::ptr::null())?;}Ok(())})};
  if result.is_err(){self.level=None}else{self.refresh(true)}
 }
 pub fn leave(&mut self){self.remainder=0;}
}
#[cfg(test)]mod tests{use super::*;
 #[test]fn precision_wheel_accumulates_and_reverses(){let mut r=0;assert_eq!(wheel_steps(&mut r,40),0);assert_eq!(wheel_steps(&mut r,40),0);assert_eq!(wheel_steps(&mut r,40),1);assert_eq!(r,0);assert_eq!(wheel_steps(&mut r,-60),0);assert_eq!(wheel_steps(&mut r,60),0);assert_eq!(wheel_steps(&mut r,-240),-2);}
 #[test]fn endpoints_are_bounded(){assert_eq!(adjusted(0.99,1),1.);assert_eq!(adjusted(0.01,-1),0.);assert!((adjusted(0.5,2)-0.54).abs()<0.0001);}
}
