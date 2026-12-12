// Read-only, one-second telemetry; no hooks or input capture.
use std::time::{Instant,Duration};
use crate::desktop_widgets::{Metrics,cpu_usage};
use windows::Win32::{Foundation::FILETIME,System::{Threading::GetSystemTimes,SystemInformation::{GlobalMemoryStatusEx,MEMORYSTATUSEX},Power::{GetSystemPowerStatus,SYSTEM_POWER_STATUS}}};
pub struct Hub{pub value:Metrics,last:Instant,previous:Option<(u64,u64,u64)>,wireless:crate::wireless_battery::Reader,battery_hour:Option<u64>}
impl Default for Hub{fn default()->Self{Self{value:Metrics::default(),last:Instant::now()-Duration::from_secs(2),previous:None,wireless:Default::default(),battery_hour:None}}}

fn sample_battery(metrics: &mut Metrics, previous: &mut Option<u64>, hour: u64) {
    let history = &mut metrics.battery_history;
    let elapsed = previous.replace(hour).and_then(|last| hour.checked_sub(last)).unwrap_or(24);
    if elapsed >= 24 || history.len() != 24 {
        *history = vec![None; 24];
    } else if elapsed > 0 {
        history.rotate_left(elapsed as usize);
        history[24 - elapsed as usize..].fill(None);
    }
    if let Some(level) = metrics.battery_percent {
        history[23] = Some(level);
    }
}

#[test]
fn battery_history_preserves_gaps_and_replaces_current_hour() {
    let mut metrics = Metrics::default();
    let mut previous = None;
    for (hour, level) in [(10, 87), (10, 81), (13, 63)] {
        metrics.battery_percent = Some(level);
        sample_battery(&mut metrics, &mut previous, hour);
    }
    assert_eq!(&metrics.battery_history[20..], &[Some(81), None, None, Some(63)]);
    sample_battery(&mut metrics, &mut previous, 45);
    assert_eq!(metrics.battery_history.iter().flatten().count(), 1);
}
impl Hub{
 pub fn refresh_wireless(&mut self){self.wireless.refresh();}
 pub fn poll(&mut self){
 if let Some(result)=self.wireless.poll(){
  self.value.wireless_updated_at=std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap_or_default().as_secs();
  match result{Ok(devices)=>{self.value.wireless_devices=devices;self.value.wireless_status="ready".into()},Err(message)=>{self.value.wireless_devices.clear();self.value.wireless_status=message;}}
 }
 let now=std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap_or_default().as_secs();
 if now.saturating_sub(self.value.wireless_updated_at)>90{self.value.wireless_devices.clear();}
if self.last.elapsed()<Duration::from_secs(1){return}self.last=Instant::now();unsafe{
  let mut idle=FILETIME::default();let mut kernel=FILETIME::default();let mut user=FILETIME::default();
  if GetSystemTimes(Some(&mut idle),Some(&mut kernel),Some(&mut user)).is_ok(){let n=|v:FILETIME|(v.dwHighDateTime as u64)<<32|v.dwLowDateTime as u64;let sample=(n(idle),n(kernel),n(user));self.value.cpu_percent=self.previous.and_then(|p|cpu_usage(p,sample));self.previous=Some(sample);}else{self.value.cpu_percent=None;}
  let mut memory=MEMORYSTATUSEX{dwLength:std::mem::size_of::<MEMORYSTATUSEX>()as u32,..Default::default()};
  if GlobalMemoryStatusEx(&mut memory).is_ok(){self.value.memory_percent=Some(memory.dwMemoryLoad.min(100)as f64);self.value.memory_total_gib=Some(memory.ullTotalPhys as f64/1073741824.);self.value.memory_used_gib=Some(memory.ullTotalPhys.saturating_sub(memory.ullAvailPhys)as f64/1073741824.);}else{self.value.memory_percent=None;self.value.memory_total_gib=None;self.value.memory_used_gib=None;}
  let mut power=SYSTEM_POWER_STATUS::default();if GetSystemPowerStatus(&mut power).is_ok(){self.value.battery_percent=(power.BatteryFlag&128==0&&power.BatteryLifePercent<=100).then_some(power.BatteryLifePercent);self.value.external_power=match power.ACLineStatus{0=>Some(false),1=>Some(true),_=>None};}else{self.value.battery_percent=None;self.value.external_power=None;}
 }
 sample_battery(&mut self.value, &mut self.battery_hour, now / 3600);
 }
}

pub fn host_running(data:&std::path::Path)->bool{use windows::{core::PCWSTR,Win32::{System::Threading::{OpenMutexW,SYNCHRONIZATION_ACCESS_RIGHTS},Foundation::CloseHandle}};let name=crate::desktop_widgets::host_key(data).encode_utf16().chain(Some(0)).collect::<Vec<_>>();unsafe{if let Ok(handle)=OpenMutexW(SYNCHRONIZATION_ACCESS_RIGHTS(0x00100000),false,PCWSTR(name.as_ptr())){let _=CloseHandle(handle);true}else{false}}}
