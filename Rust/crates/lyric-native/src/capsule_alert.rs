//! Dedicated island-body activities; these never enter the notification banner.
use crate::{banner::Banner,layout::Rect,notifications::Notice};
use std::{collections::{HashMap,VecDeque},time::{Duration,Instant}};
use dotisle_domain::desktop_widgets::WirelessDevice;
use serde_json::Value;

#[derive(Clone, Copy, Debug)]
pub struct QuotaAlert {
    pub remaining: [Option<f64>; 2],
    pub low: [bool; 2],
}

#[derive(Clone,Debug)]
pub struct Alert{
    pub key:String,pub icon:String,pub title:String,pub detail:String,pub trailing:String,
    pub source_id: Option<String>,
    pub image:Option<vello::peniko::ImageData>,pub code:Option<String>,pub quota:Option<QuotaAlert>,pub balance:Option<crate::ai_quota::RelayBalance>,pub hydration:Option<crate::reminder_plugins::Hydration>,pub low:bool,pub expires:Instant,pub hold:f64,pub width:f64,pub height:f64,
}
impl Alert{
    pub fn new(key:String,icon:&str,title:String,detail:String)->Self{
        Self{key,icon:icon.into(),title,detail,trailing:String::new(),source_id:None,image:None,code:None,quota:None,balance:None,hydration:None,low:false,
            expires:Instant::now()+Duration::from_secs(90),hold:5.,width:400.,height:48.}
    }
    pub fn island_only(&self) -> bool {
        self.key.starts_with("reminder:") || self.key.starts_with("quota:")
    }
    pub fn quota(id: &str, name: &str, remaining: [Option<f64>; 2], thresholds: [u8; 2]) -> Self {
        let mut alert = Self::new(format!("quota:{id}"), "QuotaReminder", format!("{name} 额度偏低"), String::new());
        alert.quota = Some(QuotaAlert {
            remaining,
            low: std::array::from_fn(|i| remaining[i].is_some_and(|n| n < f64::from(thresholds[i]))),
        });
        alert.width = dotisle_render::tokens::A2_WIDTH;
        alert.height = dotisle_render::tokens::A2_HEIGHT_EXPANDED;
        alert.hold = 9.;
        alert.expires = Instant::now() + Duration::from_secs(15);
        alert
    }
    pub fn relay_balance(id: &str, name: &str, balance: crate::ai_quota::RelayBalance) -> Self {
        let mut alert = Self::new(format!("quota:balance:{id}:{}", balance.currency.code()), "QuotaReminder", format!("{name} 余额偏低"), String::new());
        alert.balance = Some(balance);
        alert.width = dotisle_render::tokens::A2_WIDTH;
        alert.height = dotisle_render::tokens::A2_HEIGHT_EXPANDED;
        alert.hold = 9.;
        alert.expires = Instant::now() + Duration::from_secs(15);
        alert
    }
    pub fn wellness(kind: crate::reminder_plugins::Kind) -> Self {
        use crate::reminder_plugins::Kind;
        let (icon, title, detail) = match kind {
            Kind::Stand => ("StandReminder", "起来活动一下", "已连续坐了 60 分钟"),
            Kind::Water => ("WaterReminder", "喝口水", "补充水分，保持状态"),
        };
        // A2 统一标准档位 440 × 80 DIP。
        let mut alert = Self::new(kind.alert_key().into(), icon, title.into(), detail.into());
        alert.width = dotisle_render::tokens::A2_WIDTH;
        alert.height = dotisle_render::tokens::A2_HEIGHT_STANDARD;
        alert.hold = 9.;
        alert.expires = Instant::now() + Duration::from_secs(15);
        alert
    }
    pub fn with_hydration(mut self, progress: crate::reminder_plugins::Hydration) -> Self {
        self.height = dotisle_render::tokens::A2_HEIGHT_STANDARD;
        self.hold = 15.;
        self.expires = Instant::now() + Duration::from_secs(20);
        self.hydration = Some(progress);
        self
    }
    pub fn verification(id:&str,name:&str,code:String)->Self{
        // Keep the deduplication identifier free of readable verification codes.
        use std::{collections::hash_map::RandomState, hash::BuildHasher, sync::OnceLock};
        static KEY: OnceLock<RandomState> = OnceLock::new();
        let tag = KEY.get_or_init(RandomState::new).hash_one((id, &code));
        let prefix = if id == "imap" { "otp:imap:" } else { "otp:" };
        let mut a=Self::new(format!("{prefix}{tag:016x}"),"Code",name.into(),"点击复制验证码".into());
        a.code=Some(code);a.hold=12.;a.width=crate::verification_code::WIDTH;a.height=crate::verification_code::HEIGHT;a
    }
    pub fn message(id:&str,name:&str,icon:Option<&[u8]>)->Self{
        let epoch=std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap_or_default().as_millis();
        let mut a=Self::new(format!("message:{id}:{epoch}"),&format!("Message:{id}"),format!("{name}有新消息"),"隐私模式已隐藏发件人与正文".into());
        a.image=icon.and_then(|raw|crate::renderer::Renderer::decode_notification_icon(raw).ok());
        // ColorOS 17 Tier M：404 × 92 DIP 隐私聊天提醒卡。
        a.width=dotisle_render::tokens::A2_WIDTH;a.height=dotisle_render::tokens::A2_HEIGHT_STANDARD;a.hold=5.;a.expires=Instant::now()+Duration::from_secs(15);a
    }
    pub fn refresh_source_icon(&mut self, icons: &mut crate::app_icon::Cache, dpi: u32) -> bool {
        let Some(source) = &self.source_id else { return false };
        let pixels = crate::app_icon::pixels(40. * f64::from(dpi) / 96.);
        let Some(image) = icons.get(source, pixels).image() else { return false };
        if self.image.as_ref().is_some_and(|old| old.data.id() == image.data.id()) {
            return false;
        }
        self.image = Some(image);
        true
    }
    pub fn device(id:&str,icon:&str,name:&str,connected:bool,level:Option<u8>,low:bool)->Self{
        // A2 紧凑档 440 × 64 DIP 外设连接/低电量卡片；低电量状态使用语义红。
        let mut a=Self::new(format!("device:{id}:{connected}:{low}"),icon,
            format!("{}{}",name,if low{" 电量偏低"}else if connected{" 已连接"}else{" 已断开"}),String::new());
        a.trailing=if connected{level.map(|v|format!("{v}%")).unwrap_or_default()}else{String::new()};
        a.low=low&&connected;
        a.width=dotisle_render::tokens::A2_WIDTH;a.height=dotisle_render::tokens::A2_HEIGHT_COMPACT;
        a
    }
}
/// 绘制与点击共享的 A2 喝水弹窗单主按钮几何（440 × 80 DIP 标准档：右侧 32 DIP 主按钮，无全宽进度条与“稍后”）。
pub struct WaterLayout {
    pub track: Rect,
    pub later: Rect,
    pub record: Rect,
}
impl WaterLayout {
    pub fn in_card(r: Rect) -> Option<Self> {
        if r.w < 300. || r.h < 72. { return None; }
        let btn_w = 88.;
        Some(Self {
            track: Rect::new(0., 0., 0., 0.),
            later: Rect::new(0., 0., 0., 0.),
            record: Rect::new(r.x + r.w - 18. - btn_w, r.y + (r.h - 34.) / 2., btn_w, 34.),
        })
    }
}
/// 久坐提醒右对齐次按钮的共享绘制/点击矩形（404 × 92 DIP，右边距 18 DIP，药丸高 34 DIP）。
pub struct WellnessLayout {
    pub dismiss: Rect,
}
impl WellnessLayout {
    pub fn in_card(r: Rect) -> Option<Self> {
        if r.w < 280. || r.h < 72. { return None; }
        let btn_w = 64.;
        Some(Self { dismiss: Rect::new(r.x + r.w - 18. - btn_w, r.y + (r.h - 34.) / 2., btn_w, 34.) })
    }
}

#[derive(Default)]
pub struct Hub{pub banner:Banner,pub active:Option<Alert>,queue:VecDeque<Alert>,seen:HashMap<String,Instant>}
impl Hub{
    pub fn visible(&self)->bool{self.banner.visible()}
    pub fn pending(&self)->bool{!self.queue.is_empty()}
    pub fn has_wellness(&self) -> bool {
        self.active.iter().chain(self.queue.iter()).any(|a| a.key.starts_with("reminder:"))
    }
    pub fn cancel_wellness(&mut self) -> bool {
        self.cancel_prefix("reminder:")
    }
    pub fn cancel_prefix(&mut self, prefix: &str) -> bool {
        self.remove_pending_prefix(prefix);
        if self.active.as_ref().is_some_and(|a| a.key.starts_with(prefix)) {
            self.banner = Default::default();
            self.active = None;
            return true;
        }
        false
    }
    pub fn next_wellness(&self) -> bool {
        self.queue.iter().find(|a| a.expires > Instant::now()).is_some_and(|a| a.key.starts_with("reminder:"))
    }
    pub fn enqueue(&mut self,a:Alert){
        let window=if a.key.starts_with("otp:"){30}else{120};
        self.seen.retain(|key,at|at.elapsed()<Duration::from_secs(if key.starts_with("device:")||key.starts_with("reminder:"){3}else if key.starts_with("otp:"){30}else{120}));
        if a.expires<=Instant::now()||self.seen.get(&a.key).is_some_and(|at|at.elapsed()<Duration::from_secs(window)){return}
        self.seen.insert(a.key.clone(),Instant::now());
        if self.queue.len()>=8{self.queue.pop_front();}
        if a.code.is_some(){self.queue.push_front(a)}else{self.queue.push_back(a)}
    }
    /// 验证码高优直达：若当前胶囊已展示旧提醒或旧验证码，就地无缝接管并重设计时；否则入队头。
    pub fn preempt_or_enqueue(&mut self,a:Alert,base:Rect,radius:f64,host_width:f64,y:f64,now:f64,animate:bool)->bool{
        self.seen.retain(|key,at|at.elapsed()<Duration::from_secs(if key.starts_with("device:")||key.starts_with("reminder:"){3}else if key.starts_with("otp:"){30}else{120}));
        if a.expires<=Instant::now()||self.seen.get(&a.key).is_some_and(|at|at.elapsed()<Duration::from_secs(30)){return false}
        self.seen.insert(a.key.clone(),Instant::now());
        if self.visible()&&self.active.is_some(){
            self.banner.show_capsule(Notice::default(),base,radius,host_width,y,a.width,a.height,now,animate);
            self.banner.hold_until(now+a.hold);
            self.active=Some(a);
            return true;
        }
        if self.queue.len()>=8{self.queue.pop_front();}
        self.queue.push_front(a);
        false
    }
    // Telemetry may arrive after the connection event. Update the existing
    // surface in place and canonicalize its identity before deduplicating it.
    pub fn refresh_devices(&mut self,watch:&DeviceWatch)->bool{
        let mut changed=false;
        for alert in self.active.iter_mut().chain(self.queue.iter_mut()){
            let Some(rest)=alert.key.strip_prefix("device:")else{continue};
            let mut parts=rest.rsplitn(3,':');
            let low=parts.next()==Some("true");let connected=parts.next()==Some("true");
            let Some(device)=parts.next().and_then(|id|watch.lookup(id))else{continue};
            if !connected{continue}
            let updated=Alert::device(&device.id,device_icon(&device.kind),&device.name,true,device.battery_percent,low);
            if alert.trailing!=updated.trailing||alert.title!=updated.title||alert.icon!=updated.icon{changed=true;}
            alert.trailing=updated.trailing;alert.title=updated.title;alert.icon=updated.icon;
            if alert.key!=updated.key{self.seen.insert(updated.key.clone(),Instant::now());alert.key=updated.key;}
        }
        changed
    }
    pub fn begin(&mut self,base:Rect,radius:f64,host:Rect,y:f64,now:f64,animate:bool)->bool{
        self.begin_at(base, radius, host, y, now, animate, false)
    }
    pub fn begin_at(&mut self,base:Rect,radius:f64,host:Rect,y:f64,now:f64,animate:bool,bottom:bool)->bool{
        if self.visible(){return false}
        while let Some(a)=self.queue.pop_front(){
            if a.expires<=Instant::now(){continue}
            let island = a.island_only();
            let h = (if island { a.height } else { a.height.clamp(40.,112.) }).min(host.h);
            let margin = 12_f64.min(host.w / 2.);
            let w = a.width.min(host.w - 48.).max(140.).min(host.w - 2.*margin);
            let center = if island { base.x + base.w/2. } else { host.x + host.w/2. };
            let x = (center - w/2.).clamp(host.x + margin, (host.x + host.w - w - margin).max(host.x + margin));
            let top = if bottom { base.y + base.h - h } else { y };
            let top = top.clamp(host.y, host.y + host.h - h);
            self.banner.show_fitted_capsule(Notice::default(),base,radius,Rect::new(x,top,w,h),now,animate);
            self.banner.hold_until(now+a.hold);self.active=Some(a);return true
        }
        false
    }
    /// 取出下一条尚未过期的提醒（供任务栏模式路由到屏幕顶部独立弹窗使用）。
    pub fn pop_next(&mut self)->Option<Alert>{
        self.queue.retain(|a| a.expires > Instant::now());
        if self.next_island_only() { return None; }
        self.queue.pop_front()
    }
    pub fn next_island_only(&self) -> bool {
        self.queue.iter().find(|a| a.expires > Instant::now()).is_some_and(Alert::island_only)
    }
    /// Taskbar mode hosts wellness reminders in the independent top card (the
    /// hydration card owns its record/later buttons there); quota cards stay
    /// attached to the island.
    pub fn pop_next_taskbar(&mut self)->Option<Alert>{
        self.queue.retain(|a| a.expires > Instant::now());
        if self.next_taskbar_island_only() { return None; }
        self.queue.pop_front()
    }
    pub fn next_taskbar_island_only(&self) -> bool {
        self.queue.iter().find(|a| a.expires > Instant::now()).is_some_and(|a| a.key.starts_with("quota:"))
    }
    pub fn tick(&mut self,base:Rect,radius:f64,now:f64,animate:bool){
        // Always return to the current base, including Mini. Visibility is retired by the host.
        self.banner.tick(base,radius,now,false,animate,true);
        if !self.visible(){self.active=None;}
    }
    pub fn dismiss(&mut self,base:Rect,radius:f64,now:f64,animate:bool){self.banner.dismiss(base,radius,now,animate,true);}
    pub fn clear(&mut self,base:Rect,radius:f64,now:f64,animate:bool){self.queue.clear();self.dismiss(base,radius,now,animate);}
    pub fn remove_pending(&mut self,key:&str){self.queue.retain(|a|a.key!=key);self.seen.remove(key);}
    pub fn remove_pending_prefix(&mut self,prefix:&str){self.queue.retain(|a|!a.key.starts_with(prefix));self.seen.retain(|key,_|!key.starts_with(prefix));}
}

#[derive(Default)]
pub struct DeviceWatch{levels:HashMap<String,(WirelessDevice,bool)>,baseline:bool,last_stamp:u64}
impl DeviceWatch{
    pub fn update(&mut self,devices:&[WirelessDevice],stamp:u64,ready:bool)->Vec<Alert>{
        if !ready||stamp==0||stamp==self.last_stamp{return vec![]}
        self.last_stamp=stamp;
        let mut out=Vec::new();let mut next=HashMap::new();
        for d in devices.iter().filter(|d|d.connected){
            let old=self.levels.get(&d.id);
            let mut warned=old.is_some_and(|(_,v)|*v);
            if d.battery_percent.is_some_and(|v|v>=25){warned=false;}
            if self.baseline&&old.is_none(){out.push(Alert::device(&d.id,device_icon(&d.kind),&d.name,true,d.battery_percent,false));}
            if self.baseline&&d.battery_percent.is_some_and(|v|v<20)&&!warned{
                warned=true;out.push(Alert::device(&d.id,device_icon(&d.kind),&d.name,true,d.battery_percent,true));
            }
            if !self.baseline&&d.battery_percent.is_some_and(|v|v<20){warned=true;}
            next.insert(d.id.clone(),(d.clone(),warned));
        }
        // A successful empty snapshot is a disconnect; telemetry errors never are.
        self.levels=next;self.baseline=true;out
    }
    pub fn lookup(&self,key:&str)->Option<&WirelessDevice>{
        let norm=|s:&str|s.trim_matches(['{','}']).to_ascii_lowercase();let k=norm(key);
        self.levels.values().map(|(d,_)|d).find(|d|norm(&d.id)==k||d.container_id.as_ref().is_some_and(|c|norm(c)==k))
    }
}
pub fn device_icon(kind:&str)->&'static str{match kind{"headphones"=>"Headphones","speaker"=>"Speaker","mouse"=>"Mouse","keyboard"=>"Keyboard","gamepad"=>"Gamepad",_=>"Usb"}}

#[derive(Default)]
pub struct WeatherWatch{announced:HashMap<String,Instant>}
impl WeatherWatch{
    pub fn poll(&mut self,weather:&Value,now:i64)->Vec<Alert>{
        self.announced.retain(|_,at|at.elapsed()<Duration::from_secs(24*3600));
        if weather["stale"]==true||weather["error"].is_string()
            ||!weather["time"].as_i64().is_some_and(|t|t<=now+900&&now-t<5400){return vec![]}
        let city=weather["city"].as_str().unwrap_or("");let mut alerts=Vec::new();
        for w in weather["precipitation"].as_array().into_iter().flatten(){
            let Some(start)=w["startsAt"].as_i64()else{continue};let end=w["endsAt"].as_i64();
            if start>now+7200||end.is_some_and(|t|t<=now)||start<now-86400{continue}
            let kind=w["kind"].as_str().unwrap_or("rain");let ongoing=start<=now;
            // Time revisions within the same hour should not re-announce the same forecast.
            let key=format!("weather:{city}:{kind}:{}:{ongoing}",start/3600);
            if self.announced.contains_key(&key){continue}
            self.announced.insert(key.clone(),Instant::now());
            let name=match kind{"snow"=>"降雪","mixed"=>"雨夹雪",_=>"降雨"};
            let title=if ongoing{format!("{city} · {name}时段")}else{format!("{city} · 即将{name}")};
            // 紧凑时间范围：日期前缀相同只保留一次，把「预计 … 开始 · … 结束」合并成
            // 「15:40–16:20」，整段天气词随后完整保留，不再让单行末尾把词切成「小…」。
            let split_day=|label:&str|->(Option<&'static str>,String){
                for day in ["今天","明天","后天"]{
                    if let Some(rest)=label.strip_prefix(day){return(Some(day),rest.to_owned())}
                }
                (None,label.to_owned())
            };
            let (start_day,start_time)=split_day(w["startLabel"].as_str().unwrap_or("稍后"));
            let range=match w["endLabel"].as_str().map(split_day){
                Some((Some(end_day),end_time)) if start_day.is_some_and(|d|d==end_day)=>format!("{start_time}–{end_time}"),
                Some((Some(end_day),end_time))=>format!("{start_time}–{end_day}{end_time}"),
                Some((None,end_time))=>format!("{start_time}–{end_time}"),
                None=>format!("{start_time} 起"),
            };
            let resolution=w["resolutionMinutes"].as_u64().or_else(||weather["forecastResolutionMinutes"].as_u64()).unwrap_or(60);
            let precision=if resolution>=180{"约三小时预报"}else{"小时预报"};
            let mut a=Alert::new(key,if kind=="snow"{"Snow"}else{"Rain"},title,format!("{range} · {precision}"));
            // ColorOS 17 Tier M：404 × 92 DIP 天气降水预报卡。
            a.trailing=weather["temperature"].as_f64().filter(|t|(-100. ..=100.).contains(t)).map_or_else(String::new,|t|format!("{t:.0}°C"));
            a.width=dotisle_render::tokens::A2_WIDTH;a.height=dotisle_render::tokens::A2_HEIGHT_STANDARD;a.hold=8.;alerts.push(a);break
        }
        alerts
    }
}

#[cfg(test)]mod tests{
    use super::*;
    #[test]
    fn dedicated_card_geometry_fits_host_and_bottom_anchor() {
        use crate::reminder_plugins::{Hydration, Kind};
        let mut layout = crate::layout::Layout::new(260.);
        for bottom in [false, true] {
            layout.configure_anchor(if bottom { crate::layout::Anchor::TaskbarBottom } else { crate::layout::Anchor::Island }, 48.);
            let base = layout.capsule;
            let mut ordinary = Alert::new("test".into(), "Sun", "测试".into(), String::new());
            ordinary.height = 180.;
            for (alert, height) in [
                (Alert::wellness(Kind::Water).with_hydration(Hydration {goal_ml:2000, serving_ml:250, drank_ml:750}), dotisle_render::tokens::A2_HEIGHT_STANDARD),
                (Alert::quota("codex", "Codex", [Some(18.), Some(8.)], [20,10]), dotisle_render::tokens::A2_HEIGHT_EXPANDED),
                (ordinary, 112.),
            ] {
                let water = alert.hydration.is_some();
                let mut hub = Hub::default();
                hub.enqueue(alert);
                assert!(hub.begin_at(base, base.h/2., layout.host, base.y, 0., true, bottom));
                for i in 0..100 {
                    let (r, _, _) = hub.banner.presentation(i as f64 / 100.);
                    assert!(r.y >= 0. && r.y + r.h <= layout.host.h + 0.001);
                    if bottom { assert!((r.y + r.h - base.y - base.h).abs() < 0.001); }
                    if water {
                        if let Some(g) = WaterLayout::in_card(r) {
                            assert!(g.record.x + g.record.w <= r.x + r.w - 16.);
                            assert!(g.record.y >= r.y + 16. && g.record.y + g.record.h + 16. <= r.y + r.h);
                        }
                    }
                }
                let r = hub.banner.presentation(1.).0;
                assert!((r.h - height).abs() < 0.001);
                if water { assert!(WaterLayout::in_card(r).is_some()); }
            }
        }
    }
    #[test]fn message_capsule_restores_classic_and_mini_without_content(){
        for base in [Rect::new(170.,24.,260.,40.),Rect::new(250.,24.,100.,18.)] {
            let mut h=Hub::default();let a=Alert::message("WXWork","企业微信",None);
            let wechat=Alert::message("WeChat","微信",None);
            assert_eq!(wechat.title,"微信有新消息");
            assert_eq!(wechat.detail,"隐私模式已隐藏发件人与正文");
            assert!(wechat.trailing.is_empty()&&wechat.code.is_none());
            assert_eq!(a.title,"企业微信有新消息");assert_eq!(a.detail,"隐私模式已隐藏发件人与正文");assert!(a.trailing.is_empty()&&a.code.is_none());
            h.enqueue(a);assert!(h.begin(base,base.h/2.,Rect::new(0.,0.,600.,332.),24.,0.,true));
            assert_eq!(h.banner.presentation(0.).0,base);
            h.tick(base,base.h/2.,0.5,true);let expanded=h.banner.presentation(0.5).0;
            assert!(expanded.w>319.&&expanded.h>47.);
            let before=h.banner.presentation(0.6);h.dismiss(base,base.h/2.,0.6,true);
            assert_eq!(h.banner.presentation(0.6),before);
            h.tick(base,base.h/2.,2.,true);assert!(!h.visible());
            assert!((h.banner.presentation(2.).0.w-base.w).abs()<0.01);
        }
    }
    fn d(level:Option<u8>)->WirelessDevice{WirelessDevice{id:"a".into(),name:"耳机".into(),kind:"headphones".into(),connected:true,battery_percent:level,container_id:None}}
    #[test]fn silent_connections_baseline_and_low_battery_hysteresis(){
        let mut w=DeviceWatch::default();assert!(w.update(&[d(Some(70))],1,true).is_empty());
        assert_eq!(w.update(&[d(Some(19))],2,true).len(),1);
        assert!(w.update(&[d(Some(18))],3,true).is_empty());
        assert!(w.update(&[d(Some(20))],4,true).is_empty());
        assert!(w.update(&[d(None)],5,false).is_empty());
        assert!(w.update(&[d(Some(26))],6,true).is_empty());
        assert_eq!(w.update(&[d(Some(19))],7,true).len(),1);
    }
    #[test]fn unknown_and_exact_twenty_do_not_trigger(){
        let mut w=DeviceWatch::default();assert!(w.update(&[d(None)],1,true).is_empty());
        assert!(w.update(&[d(Some(20))],2,true).is_empty());
    }
    #[test]fn delayed_battery_refreshes_existing_connection_without_second_popup(){
        let mut watch=DeviceWatch::default();watch.update(&[],1,true);
        let mut hub=Hub::default();hub.enqueue(Alert::device("{physical-a}","Headphones","耳机",true,None,false));
        let mut device=d(Some(60));device.container_id=Some("physical-a".into());
        let arrivals=watch.update(&[device],2,true);assert!(hub.refresh_devices(&watch));
        for alert in arrivals{hub.enqueue(alert);}
        assert_eq!(hub.queue.len(),1);assert_eq!(hub.queue[0].trailing,"60%");
        let base=Rect::new(200.,24.,100.,18.);hub.begin(base,9.,Rect::new(0.,0.,600.,332.),24.,0.,false);
        let expires=hub.active.as_ref().unwrap().expires;
        let mut device=d(Some(59));device.container_id=Some("physical-a".into());watch.update(&[device],3,true);
        assert!(hub.refresh_devices(&watch));assert_eq!(hub.active.as_ref().unwrap().trailing,"59%");
        assert_eq!(hub.active.as_ref().unwrap().expires,expires);
    }
    #[test]fn reconnect_is_not_suppressed_for_two_minutes(){
        let mut hub=Hub::default();let alert=Alert::device("a","Mouse","鼠标",true,Some(50),false);
        hub.enqueue(alert.clone());hub.queue.clear();
        hub.seen.insert(alert.key.clone(),Instant::now()-Duration::from_secs(4));hub.enqueue(alert);
        assert_eq!(hub.queue.len(),1);
        let mut watch=DeviceWatch::default();assert!(watch.update(&[d(Some(10))],1,true).is_empty());
    }
    #[test]fn queue_is_bounded_and_one_message_uses_one_surface(){
        let mut h=Hub::default();for i in 0..20{h.enqueue(Alert::new(i.to_string(),"Sun","测试".into(),String::new()));}
        assert_eq!(h.queue.len(),8);let r=Rect::new(200.,24.,100.,18.);
        let host=Rect::new(0.,0.,600.,332.);
        assert!(h.begin(r,9.,host,24.,0.,true));assert!(!h.begin(r,9.,host,24.,0.,true));
        assert_eq!(h.banner.presentation(0.).0,r);
        h.dismiss(r,9.,0.12,true);h.tick(r,9.,2.,true);assert!(!h.visible());
        assert!((h.banner.presentation(2.).0.h-18.).abs()<0.01);
    }
    #[test]fn precipitation_reminders_are_deduplicated_and_stale_is_silent(){
        let mut h=WeatherWatch::default();let mut v=serde_json::json!({"city":"上海","temperature":16,"time":1000,"precipitation":[{"startsAt":3600,"endsAt":7200,"kind":"snow","startLabel":"今天09:00","endLabel":"今天10:00"}]});
        let a=h.poll(&v,1000);assert_eq!(a.len(),1);assert!(a[0].detail.contains("10:00"));
        assert_eq!(a[0].detail,"09:00–10:00 · 小时预报");
        assert_eq!(a[0].trailing,"16°C");assert_eq!((a[0].width,a[0].height),(404.,92.));
        assert!(h.poll(&v,1100).is_empty());v["stale"]=true.into();assert!(h.poll(&v,3700).is_empty());
    }
    #[test]fn a2_design_surfaces_keep_explicit_privacy_and_low_battery_state(){
        let message=Alert::message("WeChat","微信",None);
        assert_eq!((message.width,message.height),(404.,92.));
        assert_eq!(message.detail,"隐私模式已隐藏发件人与正文");
        let low=Alert::device("mouse","Mouse","MX Master 3S",true,Some(12),true);
        assert!(low.low);assert_eq!((low.width,low.height),(404.,92.));
        assert_eq!(low.trailing,"12%");assert!(low.title.contains("电量偏低"));
        let healthy=Alert::device("buds","Headphones","AirPods Pro",true,Some(92),false);
        assert!(!healthy.low);assert_eq!((healthy.width,healthy.height),(404.,92.));
    }
    #[test]fn water_and_dismiss_targets_fit_and_do_not_overlap(){
        for width in [404.,440.,488.,592.]{
            let r=Rect::new(24.,24.,width,92.);
            let g=WaterLayout::in_card(r).expect("water layout");
            assert_eq!((g.later.w, g.later.h), (0., 0.));
            assert_eq!(g.record.x+g.record.w, r.x+r.w-18.);
            assert!(g.record.y>=r.y+18.&&g.record.y+g.record.h<=r.y+r.h-18.);
            let stand=Rect::new(24.,24.,width,92.);
            let d=WellnessLayout::in_card(stand).expect("dismiss layout").dismiss;
            assert_eq!(d.x+d.w, stand.x+stand.w-18.);
            assert!(d.y>=stand.y+18.&&d.y+d.h<=stand.y+stand.h-18.);
        }
    }
    #[test]fn taskbar_popup_routes_wellness_but_keeps_quota_on_the_island(){
        let mut h=Hub::default();
        h.enqueue(Alert::wellness(crate::reminder_plugins::Kind::Water)
            .with_hydration(crate::reminder_plugins::Hydration{goal_ml:2000,serving_ml:250,drank_ml:750}));
        assert!(h.next_island_only());
        assert!(!h.next_taskbar_island_only());
        assert_eq!(h.pop_next_taskbar().map(|a|a.key),Some("reminder:hydration".into()));
        h.enqueue(Alert::quota("q","Command Code",[Some(5.),None],[20,10]));
        assert!(h.next_taskbar_island_only());
        assert!(h.pop_next_taskbar().is_none());
        assert!(h.pop_next().is_none(),"quota stays on the island");
    }
    #[test]fn verification_preempts_active_alert_immediately_and_dedups_within_30s(){
        let mut h=Hub::default();let base=Rect::new(114.,24.,260.,40.);
        h.enqueue(Alert::device("d1","Headphones","耳机",true,Some(80),false));
        assert!(h.begin(base,20.,Rect::new(0.,0.,488.,332.),24.,0.,true));
        let otp=Alert::verification("sms","短信","582914".into());
        assert!(h.preempt_or_enqueue(otp.clone(),base,20.,488.,24.,0.5,true));
        assert_eq!(h.active.as_ref().and_then(|a|a.code.as_deref()),Some("582914"));
        // 同验证码在 30 秒去重窗口内不会反复打断
        assert!(!h.preempt_or_enqueue(otp,base,20.,488.,24.,1.0,true));
        // 新验证码可立即再次抢占旧验证码
        let otp2=Alert::verification("sms","短信","990123".into());
        assert!(h.preempt_or_enqueue(otp2,base,20.,488.,24.,2.0,true));
        assert_eq!(h.active.as_ref().and_then(|a|a.code.as_deref()),Some("990123"));
    }
}
