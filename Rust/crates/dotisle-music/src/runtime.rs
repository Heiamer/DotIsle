//! Owns the non-GUI lifecycle: media, resolution jobs, clocks, artwork and cancellation.
use std::{path::PathBuf,sync::{Arc,Mutex,Condvar,atomic::{AtomicBool,AtomicU64,Ordering}},time::{Duration,Instant}};
use serde_json::{Value,json};
use base64::{Engine,engine::general_purpose::STANDARD};
use lyric_core::{models::*};use crate::lyrics_client::Timeline;
use crate::{media::{Media,MediaSample,unix_ms},clock::{PlaybackClock,TimingSource},netease::NeteaseTimeline,http::{self,RequestContext},io};

// A stalled worker may retain metadata,
// but its old feed must stop supplying a running playback clock.
const SMTC_FEED_MAX_AGE: Duration = Duration::from_millis(500);

fn sample_delay(fullscreen: bool, command_running: bool, normal_ms: u64) -> Duration {
    if fullscreen && !command_running {
        SMTC_FEED_MAX_AGE / 2
    } else {
        Duration::from_millis(normal_ms)
    }
}

fn lyric_position(position: Duration, offset_ms: f64) -> Duration {
    let position_ms = position.as_millis().min(u64::MAX as u128) as u64;
    let offset_ms = offset_ms.clamp(-5000., 5000.).round() as i64;
    Duration::from_millis(position_ms.saturating_add_signed(offset_ms))
}

struct ActiveSession {
    source_id: String,
    session: windows::Media::Control::GlobalSystemMediaTransportControlsSession,
}
struct State{settings:Value,playback:Playback,clock:PlaybackClock,sync:Timeline,active:Option<Arc<ActiveSession>>,events:u64,cover:Option<Arc<Vec<u8>>>,cover_version:u64,cover_key:String,artwork_identity:String,duration_source:String,qq_lyric:Option<String>,native_status:String,native_error:Option<String>,track_key:String,pending_weak:Option<(Instant,Instant,String)>,last_strong_track:Option<Track>,netease_target:Option<crate::netease_control::Target>,netease_sample:Option<crate::netease::TimingSample>,media_command:Value,smtc_can_seek:bool,netease_ready:bool,refresh_lyrics:bool}
#[derive(Clone)]struct MediaFeed{sample:MediaSample,active:Option<Arc<ActiveSession>>,events:u64,captured:Instant}
pub struct Backend{fullscreen:AtomicBool,control_wake:(Mutex<u64>,Condvar),state:Mutex<State>,media_feed:Mutex<Option<MediaFeed>>,command_queue:Mutex<crate::media_commands::Queue>,command_running:AtomicBool,command_sequence:AtomicU64,closed:AtomicBool,generation:AtomicU64,started:Instant,data:PathBuf,local:PathBuf,logs:PathBuf,search_cancel:Mutex<Option<Arc<AtomicBool>>>}
impl Backend{
    pub fn set_fullscreen(&self, active: bool) {
        self.fullscreen.store(active, Ordering::Relaxed);
    }

    fn wait_for_sample(&self, normal_ms: u64) {
        std::thread::sleep(sample_delay(
            self.fullscreen.load(Ordering::Relaxed),
            self.command_running.load(Ordering::Relaxed),
            normal_ms,
        ));
    }

    pub fn new(settings:Value,data:PathBuf,local:PathBuf,logs:PathBuf)->Arc<Self>{
        let backend=Arc::new(Self{fullscreen:AtomicBool::new(false),control_wake:(Mutex::new(0),Condvar::new()),media_feed:Mutex::new(None),data,local,logs,
            state:Mutex::new(State{settings,playback:Playback::idle(),clock:PlaybackClock::default(),sync:Timeline::new(),active:None,events:0,cover:None,cover_version:0,cover_key:String::new(),artwork_identity:String::new(),duration_source:"等待歌曲信息".into(),qq_lyric:None,native_status:"等待网易云".into(),native_error:None,track_key:String::new(),pending_weak:None,last_strong_track:None,netease_target:None,netease_sample:None,media_command:Value::Null,smtc_can_seek:false,netease_ready:false,refresh_lyrics:false}),command_queue:Mutex::new(Default::default()),command_running:AtomicBool::new(false),command_sequence:AtomicU64::new(0),closed:AtomicBool::new(false),generation:AtomicU64::new(0),started:Instant::now(),search_cancel:Mutex::new(None)});
        io::log(&backend.logs,"BUILD",&format!("Version={}; Backend=Rust; GUI=Vello; Shell=winit; HTTP=WinHTTP",env!("CARGO_PKG_VERSION")));
        let worker=backend.clone();std::thread::spawn(move||worker.run());let health=backend.clone();std::thread::spawn(move||health.control_health());let media=backend.clone();std::thread::spawn(move||media.media_feed());backend
    }
    pub fn close(&self){self.closed.store(true,Ordering::Release);self.wake_control();self.generation.fetch_add(1,Ordering::AcqRel);if let Ok(mut c)=self.search_cancel.lock(){if let Some(c)=c.take(){c.store(true,Ordering::Release)}}}
    fn wake_control(&self){if let Ok(mut epoch)=self.control_wake.0.lock(){*epoch=epoch.wrapping_add(1);self.control_wake.1.notify_one();}}
    pub fn apply(&self, settings: Value) {
        if let Ok(mut state) = self.state.lock() {
            if crate::netease_control::cdp_port(&state.settings) != crate::netease_control::cdp_port(&settings) {
                state.netease_ready = false;
            }
            let folders_changed = state.settings["LocalFolders"] != settings["LocalFolders"];
            state.settings = settings;
            if folders_changed {
                self.generation.fetch_add(1, Ordering::AcqRel);
                if let Ok(mut slot) = self.search_cancel.lock() {
                    if let Some(cancel) = slot.take() { cancel.store(true, Ordering::Release); }
                }
                state.refresh_lyrics = true;
            }
        }
        self.wake_control();
    }
    pub fn snapshot(&self,last_cover:u64)->Value{
        let Ok(mut s)=self.state.lock()else{return json!({"error":"backend lock failed"})};
        let mut playback=s.playback.clone();playback.can_seek=s.smtc_can_seek||s.netease_ready&&s.netease_target.is_some()&&s.netease_sample.as_ref().is_some_and(|n|(0..800).contains(&(unix_ms()-n.captured_ms)));let position=s.clock.position(self.started.elapsed().as_secs_f64());let duration=playback.track.as_ref().map(|t|t.duration.as_secs_f64()).unwrap_or(0.);
        playback.position=Duration::from_secs_f64(if duration>0.{position.min(duration)}else{position}.clamp(0.,86400.));
        let offset=s.settings["OffsetMilliseconds"].as_f64().unwrap_or(0.);let mut lyric_playback=playback.clone();lyric_playback.position=lyric_position(playback.position,offset);
        let mut frame=s.sync.get_display_frame(&lyric_playback);
        let mut lyric_source=s.sync.current_lyric_source_app();
        let native_lyric=lyric_source.is_none()&&playback.track.as_ref().is_some_and(|t|t.source_app=="QQMusic")&&s.qq_lyric.is_some();
        if native_lyric{
            // QQ publishes one live line, not a full timeline: do not fabricate
            // a line index, future lyrics, word timing, or a cached document.
            frame.current_line=s.qq_lyric.as_deref().unwrap_or_default().to_owned();
            lyric_source=Some("QQMusic");
        }
        let previous_line=s.sync.previous_line().to_owned();
        let track=playback.track.as_ref().map(|t|json!({"id":t.id,"title":t.title,"artist":t.artist,"album":t.album,"sourceApp":t.source_app,"durationSeconds":t.duration.as_secs_f64(),"songId":t.song_id}));
        let cover=if s.cover_version!=last_cover{s.cover.clone()}else{None};
        let mut snapshot=json!({
            "version":env!("CARGO_PKG_VERSION"),"backend":"Rust","track":track,
            "isPlaying":playback.is_playing,"positionSeconds":playback.position.as_secs_f64(),
            "rawSeconds":playback.raw_position.map(|p|p.as_secs_f64()),
            "sourceId":playback.source_app_user_model_id,"activeSource":s.active.as_ref().map(|active|&active.source_id),
            "canSeek":playback.can_seek,"seekStatus":if s.netease_ready{"网易云后台进度控制已连接"}else if s.smtc_can_seek{"系统媒体进度控制"}else{"播放器尚未提供静默进度通道"},
            "neteaseAttention":crate::netease_attention::diagnostics(),"mediaCommand":s.media_command,
            "isCoverLoading":playback.is_cover_loading,"coverVersion":s.cover_version,"cover":null,
            "artworkIdentity":s.artwork_identity,"durationSource":s.duration_source,"nativeStatus":s.native_status,
            "nativeError":s.native_error,"events":s.events,"localClock":s.clock.local,"clockStatus":s.clock.status,
            "lyricSource":lyric_source,"nativeLyricFallback":native_lyric,
            "frame":{"previousLine":previous_line,"currentLine":frame.current_line,"nextLine":frame.next_line,"title":frame.title,"lineProgress":frame.line_progress,"currentLineIndex":frame.current_line_index,"isPureMusic":frame.is_pure_music,"wordScanProgress":frame.word_scan_progress,"currentTranslation":frame.current_translation,"currentRomanization":frame.current_romanization,"nextTranslation":frame.next_translation,"hasTrackTranslation":frame.has_track_translation}
        });
        drop(s);
        if let Some(bytes)=cover {snapshot["cover"]=Value::String(STANDARD.encode(bytes.as_slice()));}
        snapshot
    }

    pub fn enqueue(self:&Arc<Self>,action:&str,seconds:f64)->Result<u64,String>{
        if !["toggle","play","pause","previous","next","seek","synchronize"].contains(&action){return Err("无效的播放操作".into())}
        if self.closed.load(Ordering::Acquire){return Err("播放服务已关闭".into())}
        let (track,seconds)={let s=self.state.lock().map_err(|_|"backend lock")?;let seconds=if action=="seek"{
            if !s.smtc_can_seek&&!(s.netease_ready&&s.netease_target.is_some()&&s.netease_sample.as_ref().is_some_and(|n|(0..800).contains(&(unix_ms()-n.captured_ms)))){return Err("当前播放器未提供可用的进度控制通道".into())}
            crate::netease_control::bounded_target(seconds,s.playback.track.as_ref().map(|t|t.duration.as_secs_f64()).unwrap_or(0.))?
        }else{seconds};(s.track_key.clone(),seconds)};
        let id=self.command_sequence.fetch_add(1,Ordering::AcqRel)+1;
        let mut queue=self.command_queue.lock().map_err(|_|"command queue lock")?;
        queue.push(crate::media_commands::Request{id,action:action.into(),seconds,track:track.clone()})?;
        if let Ok(mut s)=self.state.lock(){s.media_command=json!({"id":id,"action":action,"state":"queued","track":track,"targetSeconds":seconds});}
        if !self.command_running.swap(true,Ordering::AcqRel){let worker=self.clone();std::thread::spawn(move||loop{
            let request={let Ok(mut q)=worker.command_queue.lock()else{worker.command_running.store(false,Ordering::Release);return};match q.pop(){Some(request)=>request,None=>{worker.command_running.store(false,Ordering::Release);return}}};
            if worker.closed.load(Ordering::Acquire){worker.command_running.store(false,Ordering::Release);return}
            worker.command_state(request.id,"pending",None,None);
            match worker.command_for(&request.action,request.seconds,&request.track,Some(request.id)){
                Ok(true)=>worker.command_state(request.id,"confirmed",None,None),
                Ok(false)=>worker.command_state(request.id,"failed",None,Some("播放器未确认操作，请重试".into())),
                Err(error)=>worker.command_state(request.id,"failed",None,Some(error)),
            }
        });}
        Ok(id)
    }
    fn command_state(&self,id:u64,state:&str,route:Option<&str>,error:Option<String>){
        if let Ok(mut s)=self.state.lock(){if s.media_command["id"].as_u64()==Some(id){s.media_command["state"]=json!(state);if let Some(route)=route{s.media_command["route"]=json!(route);}s.media_command["error"]=json!(error);if state=="confirmed"{s.media_command["actualSeconds"]=json!(s.playback.position.as_secs_f64());}}}
    }
    pub fn command(&self,action:&str,seconds:f64)->Result<bool,String>{let key=self.state.lock().map_err(|_|"backend lock")?.track_key.clone();self.command_for(action,seconds,&key,None)}
    fn command_for(&self,action:&str,seconds:f64,key:&str,id:Option<u64>)->Result<bool,String>{
        if action=="synchronize"{if let Ok(mut s)=self.state.lock(){s.clock.synchronize(seconds,self.started.elapsed().as_secs_f64());return Ok(true)}return Ok(false)}
        unsafe{let _=windows::Win32::System::WinRT::RoInitialize(windows::Win32::System::WinRT::RO_INIT_MULTITHREADED);}
        let (session,before,duration,native,song_id,port)={let s=self.state.lock().map_err(|_|"backend lock")?;
            if s.track_key!=key{return Err("歌曲已切换，已取消旧歌曲的播放操作".into())}
            let source=s.playback.track.as_ref().map(|t|t.source_app.as_str()).unwrap_or("");
            let session=s.active.as_ref().filter(|active|crate::media::normalize_source(&active.source_id)==source).cloned();
            (session,s.playback.is_playing,s.playback.track.as_ref().map(|t|t.duration.as_secs_f64()).unwrap_or(0.),s.netease_target.clone().filter(|_|s.netease_ready&&s.netease_sample.as_ref().is_some_and(|n|(0..800).contains(&(unix_ms()-n.captured_ms)))),s.netease_sample.as_ref().map(|n|n.song_id.clone()).unwrap_or_default(),crate::netease_control::cdp_port(&s.settings)) };
        let session=session.as_ref().map(|active|&active.session);
        if matches!(action,"previous"|"next") {
            let (track,target)={
                let state=self.state.lock().map_err(|_|"backend lock")?;
                (state.playback.track.clone(),state.netease_target.clone())
            };
            if let Some(track)=track.filter(|track|track.source_app=="Netease") {
                let target=target.or_else(||{
                    let mut players=crate::netease_control::players().into_iter().filter(|player|{
                        crate::netease_window::metadata(player).is_some_and(|(title,artist)|{
                            title==track.title && artist==track.artist
                        })
                    });
                    let player=players.next()?;
                    players.next().is_none().then_some(player)
                });
                let valid=|| !self.closed.load(Ordering::Acquire) && self.state.lock().is_ok_and(|state|{
                    state.track_key==key && id.is_none_or(|id|state.media_command["id"].as_u64()==Some(id))
                });
                if let Some(target)=target {
                    match crate::netease_window::skip(&target,action=="next",&valid) {
                        Ok(())=>{
                            if let Some(id)=id{self.command_state(id,"pending",Some("NeteaseBackground"),None)}
                            let until=Instant::now()+Duration::from_millis(1800);
                            while Instant::now()<until && !self.closed.load(Ordering::Acquire){
                                if self.state.lock().is_ok_and(|state|state.track_key!=key && state.playback.track.as_ref().is_some_and(|current|current.source_app=="Netease")){return Ok(true)}
                                std::thread::sleep(Duration::from_millis(40));
                            }
                            return Ok(false)
                        }
                        Err(error) if session.is_none()=>return Err(error),
                        Err(_)=>{}
                    }
                }
                if !valid(){return Ok(false)}
            }
        }
        if action=="seek"{
            let seconds=crate::netease_control::bounded_target(seconds,duration)?;
            for attempt in 0..2{
            let sent_ms=unix_ms();let mut sent=false;let mut route="SMTC";let mut dispatched_target=seconds;
            if let Ok(mut state) = self.state.lock() {
                if state.track_key != key || id.is_some_and(|id| state.media_command["id"].as_u64() != Some(id)) {
                    return Ok(false);
                }
                state.clock.begin_seek(seconds, sent_ms, self.started.elapsed().as_secs_f64());
            }
            if let Some(session)=session.as_ref(){if session.GetPlaybackInfo().and_then(|p|p.Controls()).and_then(|c|c.IsPlaybackPositionEnabled()).unwrap_or(false){sent=Media::command(session,"seek",seconds).unwrap_or(false);}}
            if let Some(target)=native.as_ref().filter(|_|!sent){
                let valid=||!self.closed.load(Ordering::Acquire)&&self.state.lock().is_ok_and(|s|s.track_key==key&&id.is_none_or(|id|s.media_command["id"].as_u64()==Some(id))&&s.netease_target.as_ref()==Some(target)&&s.netease_sample.as_ref().is_some_and(|n|n.song_id==song_id&&(0..800).contains(&(unix_ms()-n.captured_ms))));
                (route,dispatched_target)=target.seek(port,seconds,duration,&song_id,&valid)?;sent=true;
            }
            if !sent{if let Some(session)=session.as_ref(){if session.GetPlaybackInfo().and_then(|p|p.Controls()).and_then(|c|c.IsPlaybackPositionEnabled()).unwrap_or(false){sent=Media::command(session,"seek",seconds).unwrap_or(false);}}}
            if !sent{return Err("当前播放器没有可用的进度控制通道".into())}
            if let Some(id)=id{self.command_state(id,"pending",Some(route),None);}
            io::log(&self.logs,"MEDIA_CMD",&format!("seek target={seconds:.3}; dispatched={dispatched_target:.3}; route={route}; awaiting real player position"));
            let until=Instant::now()+Duration::from_millis(2600);
            while Instant::now()<until{
                if self.closed.load(Ordering::Acquire){return Ok(false)}
                {let s=self.state.lock().map_err(|_|"backend lock")?;if s.track_key!=key{return Err("歌曲已切换，已取消进度确认".into())}
                    if id.is_some_and(|id|s.media_command["id"].as_u64()!=Some(id)){return Ok(false)}
                    if native.is_some()&&s.netease_target.as_ref()==native.as_ref(){if let Some(sample)=s.netease_sample.as_ref(){if crate::netease_control::seek_acknowledged(seconds,dispatched_target,sample.position,sample.playing,sent_ms,sample.captured_ms,unix_ms()){return Ok(true)}}}
                }
                if route=="SMTC"{if let Some(session)=session.as_ref(){if let Ok(t)=session.GetTimelineProperties(){if let (Ok(position),Ok(updated))=(t.Position(),t.LastUpdatedTime()){let captured=updated.UniversalTime/10000-11644473600000;if crate::netease_control::acknowledged(seconds,position.Duration as f64/10000000.,before,sent_ms,captured,unix_ms()){return Ok(true)}}}}}
                std::thread::sleep(Duration::from_millis(40));
            }
            if route!="NeteaseBackground"||attempt==1{break}
            io::log(&self.logs,"MEDIA_CMD","NetEase seek not acknowledged; retrying once after a fresh track/command check");
            }
            Err("播放器未确认进度跳转，请重试；不会用本地计时冒充成功".into())
        }else{
            let Some(session)=session else{return Ok(false)};
            let sent_ms=unix_ms();let dispatched=Media::command(&session,action,seconds).map_err(|e|e.to_string())?;
            if matches!(action,"toggle"|"play"|"pause"){
                if !dispatched&&native.is_none(){return Ok(false)}
                let until=Instant::now()+Duration::from_millis(1200);
                while Instant::now()<until{if self.closed.load(Ordering::Acquire){return Ok(false)}
                    {let s=self.state.lock().map_err(|_|"backend lock")?;if s.track_key!=key||id.is_some_and(|id|s.media_command["id"].as_u64()!=Some(id)){return Ok(false)}
                        if native.is_some(){if s.netease_target.as_ref()==native.as_ref()&&s.netease_sample.as_ref().is_some_and(|sample|sample.song_id==song_id&&crate::netease_control::playback_acknowledged(action,before,sample.playing,sent_ms,sample.captured_ms,unix_ms())){return Ok(true)}}
                    }
                    // A native timeline is authoritative; an old SMTC state must
                    // neither reject a real change nor confirm a stale one.
                    if native.is_some(){std::thread::sleep(Duration::from_millis(40));continue}
                    let playing=session.GetPlaybackInfo().and_then(|p|p.PlaybackStatus()).map_err(|e|e.to_string())?==windows::Media::Control::GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
                    if match action{"toggle"=>playing!=before,"play"=>playing,"pause"=>!playing,_=>true}{return Ok(true)}std::thread::sleep(Duration::from_millis(40));}
                return Ok(false)
            }Ok(dispatched)
        }
    }
    /// Probe control capability independently from media sampling.
    fn control_health(self:Arc<Self>){
        let mut observed=0;
        while !self.closed.load(Ordering::Acquire){
            let key=match self.state.lock(){Ok(s)=>(s.netease_target.clone(),crate::netease_control::cdp_port(&s.settings),s.track_key.clone(),s.netease_sample.as_ref().map(|n|n.song_id.clone()).unwrap_or_default()),Err(_)=>break};
            let ready=key.0.as_ref().is_some_and(|t|t.available()&&(t.background_available()||crate::netease_cdp::probe(t.pid,key.1,&key.3)));
            if let Ok(mut s)=self.state.lock(){if s.netease_target==key.0&&crate::netease_control::cdp_port(&s.settings)==key.1&&s.track_key==key.2{s.netease_ready=ready;}}
            let Ok(epoch)=self.control_wake.0.lock()else{return};
            if *epoch==observed&&!self.closed.load(Ordering::Acquire){if let Ok((epoch,_))=self.control_wake.1.wait_timeout(epoch,Duration::from_millis(if ready{1000}else{250})){observed=*epoch;}}else{observed=*epoch;}

        }
    }
    /// WinRT providers may stall for seconds. Native NetEase sampling must keep running.
    fn media_feed(self:Arc<Self>){
        let mut media:Option<Media>=None;let mut retry=Instant::now();
        while !self.closed.load(Ordering::Acquire){
            let filter=match self.state.lock(){Ok(s)=>{crate::media::SourceFilter::from_settings(&s.settings)},Err(_)=>return};
            if media.is_none()&&Instant::now()>=retry{match Media::new(){Ok(m)=>media=Some(m),Err(e)=>{io::log(&self.logs,"SMTC",&e.to_string());retry=Instant::now()+Duration::from_secs(5);}}}
            if let Some(reader)=media.as_mut(){match reader.read(&filter){
                Ok(sample)=>{
                    let active=reader.active.clone().map(|session|Arc::new(ActiveSession{
                        source_id:sample.playback.source_app_user_model_id.clone(),session,
                    }));
                    let feed=MediaFeed{sample,active,events:reader.events.load(Ordering::Relaxed),captured:Instant::now()};
                    let retired=self.media_feed.lock().ok().and_then(|mut slot|slot.replace(feed));
                    drop(retired);
                },
                Err(error)=>{io::log(&self.logs,"SMTC",&error.to_string());media=None;retry=Instant::now()+Duration::from_secs(1);},
            }}
            let playing = self.media_feed.lock().ok().is_some_and(|feed| feed.as_ref().is_some_and(|feed| feed.sample.playback.is_playing));
            self.wait_for_sample(if playing { 64 } else { 160 });
        }
    }
    fn run(self:Arc<Self>){
        let mut netease=NeteaseTimeline::new(self.local.clone());let mut qq=crate::qq_capture::QqCapture::default();let mut last_cover=String::new();let mut cover_retry=Instant::now();let mut durations=crate::duration::DurationResolver::new(self.data.join("database/track-durations-v1.json"));
        while !self.closed.load(Ordering::Acquire){
            let (filter,online,local_lyrics_only)=match self.state.lock(){Ok(s)=>{(crate::media::SourceFilter::from_settings(&s.settings),s.settings["OnlineSongInfo"].as_bool().unwrap_or(false),s.settings["LocalLyricsOnly"]==true)},Err(_)=>break};
            netease.port=self.state.lock().map(|s|crate::netease_control::cdp_port(&s.settings)).unwrap_or(crate::netease_cdp::DEFAULT_PORT);
            if filter.allows("cloudmusic.exe"){netease.read(online)}else{netease.latest=None;}
            let feed=self.media_feed.lock().ok().and_then(|f|f.clone()).filter(|f|f.captured.elapsed()<Duration::from_secs(5)&&filter.allows(&f.sample.playback.source_app_user_model_id));
            let (mut sample,mut active,events)=feed.map(|mut f|{
                if f.captured.elapsed()>=SMTC_FEED_MAX_AGE{f.sample.playback.raw_position=None;}
                (f.sample,f.active,f.events)
            }).unwrap_or_else(||(MediaSample{playback:Playback::idle(),updated_ms:0,status:"Closed".into(),rate:1.,cover_identity:String::new()},None,0));
            let mut timing_source=TimingSource::Smtc;
            let mut qq_transport=false;
            if let Some(mut capture)=qq.read(filter.allows("QQMusic.exe")){
                let system=sample.playback.track.as_ref();
                let qq_system=system.is_some_and(|t|t.source_app=="QQMusic");
                if qq_system||system.is_none()||!sample.playback.is_playing&&capture.playback.is_playing{
                    // Keep system controls/cover only when the real selected SMTC session
                    // reports the same song. Never send QQ actions to a different player.
                    let matches=system.zip(capture.playback.track.as_ref()).is_some_and(|(a,b)|
                        a.source_app=="QQMusic"&&a.title.trim().eq_ignore_ascii_case(b.title.trim())&&
                        (a.artist.trim().is_empty()||b.artist.trim().is_empty()||a.artist.trim().eq_ignore_ascii_case(b.artist.trim())));
                    if matches{
                        capture.playback.cover_image_bytes=sample.playback.cover_image_bytes.clone();
                        capture.playback.is_cover_loading=sample.playback.is_cover_loading;
                        capture.playback.can_seek=sample.playback.can_seek;
                        if let (Some(local),Some(system))=(capture.playback.track.as_mut(),system){
                            if local.artist.is_empty(){local.artist.clone_from(&system.artist);}
                            if local.album.is_empty(){local.album.clone_from(&system.album);}
                            if local.song_id.is_none(){local.song_id=system.song_id.as_deref().and_then(crate::qq_capture::system_song_id);}
                        }
                        if capture.playback.raw_position.is_none()&&sample.playback.raw_position.is_some(){
                            capture.playback.raw_position=sample.playback.raw_position;
                            capture.playback.position=sample.playback.position;
                            capture.updated_ms=sample.updated_ms;capture.rate=sample.rate;
                            if let Some(t)=capture.playback.track.as_mut(){t.duration=system.map(|t|t.duration).unwrap_or_default();}
                        }else{
                            timing_source=TimingSource::Qq;
                        }
                    }else{active=None;timing_source=TimingSource::Qq;}
                    qq_transport=true;
                    sample=capture;
                }
            }
            {
                    if sample.playback.track.is_none(){
                        if let Some((title,artist))=crate::media::netease_window_metadata(&filter){
                            sample.playback.track=Some(Track::new(format!("Netease|{title}|{artist}"),title,artist,"","Netease",Duration::ZERO));sample.playback.source_app_user_model_id="cloudmusic.exe".into();
                        }
                    }
                    if sample.playback.track.is_none(){if let Some(n)=netease.latest.as_ref().filter(|n|unix_ms()-n.captured_ms<800){
                        let mut track=Track::new(format!("Netease|{}",n.song_id),&n.title,&n.artist,&n.album,"Netease",Duration::from_secs_f64(n.duration));track.song_id=Some(n.song_id.clone());sample.playback.track=Some(track);sample.playback.source_app_user_model_id="cloudmusic.exe".into();
                    }}
                    let mut cover_url=None;
                    if let Some(t)=sample.playback.track.as_mut(){if let Some(n)=netease.matching(t){
                        cover_url=n.cover_url.clone();if t.title.trim().is_empty()||t.title.eq_ignore_ascii_case("Unknown Title"){t.title=n.title.clone();}if t.artist.trim().is_empty(){t.artist=n.artist.clone();}if t.album.trim().is_empty(){t.album=n.album.clone();}
                        {
                            t.song_id=Some(n.song_id);t.duration=Duration::from_secs_f64(n.duration);sample.playback.is_playing=n.playing;sample.playback.raw_position=Some(Duration::from_secs_f64(n.position));sample.updated_ms=n.captured_ms;timing_source=TimingSource::Netease;
                        }
                    }}
                    if !local_lyrics_only&&!(qq_transport&&sample.playback.raw_position.is_none()){durations.enrich(&mut sample.playback);}
                    let job=self.accept(&sample,timing_source,active,events,&netease,if qq_transport{qq.lyric()}else{None});
                    if let Ok(mut state)=self.state.lock(){if timing_source!=TimingSource::Netease{state.duration_source=if qq_transport&&sample.playback.track.as_ref().is_some_and(|t|!t.duration.is_zero()){ "QQ 音乐本机媒体传输".into() }else{durations.source.clone()};}}
                    if let Some(track)=job{self.start_search(track);}
                    let key=sample.playback.track.as_ref().map(|t|Timeline::build_stable_track_identity(t)).unwrap_or_default();
                    if key!=last_cover{last_cover=key.clone();cover_retry=Instant::now();}
                    if let Some(url)=cover_url{let needed=self.state.lock().is_ok_and(|s|s.cover.is_none());if needed&&Instant::now()>=cover_retry{cover_retry=Instant::now()+Duration::from_secs(15);self.start_artwork(key,url);}}
                }

            self.wait_for_sample(if sample.playback.is_playing || netease.latest.is_some() { 48 } else { 160 });
        }
    }
    fn accept(&self,sample:&MediaSample,timing_source:TimingSource,active:Option<Arc<ActiveSession>>,events:u64,netease:&NeteaseTimeline,qq_lyric:Option<&str>)->Option<Track>{
        let _retired;
        let mut s=self.state.lock().ok()?;let mut p=sample.playback.clone();
        if let (Some(old),Some(new))=(&s.last_strong_track,&p.track){
            let same_source=old.source_app==new.source_app;let same_title=old.title.trim()==new.title.trim();let weak=same_source&&same_title&&!old.artist.trim().is_empty()&&new.artist.trim().is_empty();
            if weak{
                let now=Instant::now();let id=Timeline::build_stable_track_identity(new);
                if s.pending_weak.as_ref().is_none_or(|(_,_,key)|*key!=id){s.pending_weak=Some((now+Duration::from_millis(750),now+Duration::from_millis(1500),id))}
                if s.pending_weak.as_ref().is_some_and(|(quiet,max,_)|now<*quiet&&now<*max){p.track=s.last_strong_track.clone();}
            }else{s.pending_weak=None;s.last_strong_track=p.track.clone();}
        }else{s.pending_weak=None;s.last_strong_track=p.track.clone();}
        let key=p.track.as_ref().map(Timeline::build_stable_track_identity).unwrap_or_default();
        // Do not carry a direct QQ lyric through a track switch or another player.
        if s.qq_lyric.as_deref()!=qq_lyric{s.qq_lyric=qq_lyric.map(str::to_owned);}
        let changed=key!=s.track_key;
        if changed{s.track_key=key.clone();s.cover_key=sample.cover_identity.clone();}
        let cover=p.cover_image_bytes.take();
        if changed || (cover.is_some() && cover.as_ref()!=s.cover.as_deref()) {
            s.cover=cover.map(Arc::new);
            s.cover_version+=1;
            s.artwork_identity.clear();
        }
        let now=self.started.elapsed().as_secs_f64();let unix=unix_ms();
        let position=s.clock.observe(&p,sample.updated_ms,unix,now,sample.rate,timing_source);p.position=Duration::from_secs_f64(position.clamp(0.,86400.));
        s.duration_source=if timing_source==TimingSource::Netease{"网易云实时读取"}else if p.track.as_ref().is_some_and(|t|t.duration>Duration::ZERO){"播放器"}else{"正在补取歌曲时长"}.into();
        s.smtc_can_seek=p.can_seek;let next_target=p.track.as_ref().and_then(|t|netease.control_target(t));if changed||next_target!=s.netease_target{s.netease_ready=false;self.wake_control();}s.netease_target=next_target;s.netease_sample=p.track.as_ref().and_then(|t|netease.matching(t));p.can_seek|=s.netease_ready&&s.netease_target.is_some()&&p.track.as_ref().is_some_and(|t|t.duration>Duration::ZERO);
        _retired=std::mem::replace(&mut s.active,active);
        s.events=events;s.native_status=netease.status.clone();s.native_error=netease.error.clone();s.playback=p.clone();
        if let Some(track)=p.track{
            let refresh = std::mem::take(&mut s.refresh_lyrics);
            if s.sync.begin_track(&track) || refresh { return Some(track) }
        }else if changed{
            s.sync.get_display_frame(&Playback::idle());self.generation.fetch_add(1,Ordering::AcqRel);if let Ok(mut c)=self.search_cancel.lock(){if let Some(c)=c.take(){c.store(true,Ordering::Release)}}
        }
        None
    }
    fn start_search(self:&Arc<Self>,track:Track){
        let generation=self.generation.fetch_add(1,Ordering::AcqRel)+1;let cancel=Arc::new(AtomicBool::new(false));
        if let Ok(mut previous)=self.search_cancel.lock(){if let Some(old)=previous.replace(cancel.clone()){old.store(true,Ordering::Release)}}
        let backend=self.clone();std::thread::spawn(move||{
            if !wait_delay(&cancel,Duration::from_millis(750)){return}
            // Metadata can arrive before the matching timeline. Read the current
            // duration for this exact song after debounce, not the initial zero.
            let (track,started_at)=if let Ok(mut s)=backend.state.lock(){
                let key=Timeline::build_stable_track_identity(&track);
                let Some(latest)=s.playback.track.as_ref().filter(|latest|Timeline::build_stable_track_identity(latest)==key).cloned()else{return};
                let apple_timeline=latest.source_app=="AppleMusic"&&s.playback.is_playing&&s.playback.raw_position.is_some()&&!s.clock.local;
                let started=apple_timeline.then(||unix_ms().saturating_sub((s.clock.position(backend.started.elapsed().as_secs_f64())*1000.).round() as i64));
                (latest,started)
            }else{return};
            let mut result=Lookup::unavailable();
            for (attempt,delay) in [0,2,5].into_iter().enumerate(){
                if attempt>0&&!wait_delay(&cancel,Duration::from_secs(delay)){return}
                if cancel.load(Ordering::Acquire){return}result=backend.resolve(&track,started_at,cancel.clone());
                if result.status!=LookupStatus::TransientFailure{break}
            }
            if let Ok(mut s)=backend.state.lock(){
                if !backend.closed.load(Ordering::Acquire) && !cancel.load(Ordering::Acquire) && backend.generation.load(Ordering::Acquire)==generation {
                    s.sync.complete_search(&track,result.lyrics.as_ref());
                }
            }
        });
    }
    fn resolve(&self,track:&Track,started_at:Option<i64>,cancel:Arc<AtomicBool>)->Lookup{
        let settings=self.state.lock().map(|s|s.settings.clone()).unwrap_or_default();
        let Ok(client)=dotisle_module_api::Client::open("lyrics")else{return Lookup::unavailable();};
        let Ok(id)=client.call("search.start",json!({"track":track,"playbackStartedUnixMs":started_at,"settings":settings,"data":self.data,"logs":self.logs})).and_then(|v|v.as_u64().ok_or("lyric job missing".into()))else{return Lookup::unavailable();};
        loop{if cancel.load(Ordering::Acquire)||self.closed.load(Ordering::Acquire){let _=client.call("search.cancel",json!({"id":id}));return Lookup::unavailable();}
         match client.call("search.poll",json!({"id":id})){Ok(v)=>{if v["ready"]==true{return Lookup{lyrics:serde_json::from_value(v["lyrics"].clone()).unwrap_or(None),status:match v["status"].as_str(){Some("found")=>LookupStatus::Found,Some("missing")=>LookupStatus::Missing,_=>LookupStatus::TransientFailure}};}},Err(_)=>return Lookup::unavailable()}
         std::thread::sleep(Duration::from_millis(40));
        }
    }
    fn start_artwork(self:&Arc<Self>,key:String,url:String){
        let Some(rest)=url.strip_prefix("https://").or_else(||url.strip_prefix("http://"))else{return};let host=rest.split('/').next().unwrap_or("").to_ascii_lowercase();if host!="music.126.net"&&!host.ends_with(".music.126.net"){return}
        let url=format!("https://{rest}{}",if rest.contains('?'){""}else{"?param=300y300"});let backend=self.clone();
        std::thread::spawn(move||{let ctx=RequestContext::new(Duration::from_secs(5));match http::request(&url,"GET",&[],"","",&ctx,4*1024*1024){Ok(bytes)=>{if let Ok(mut s)=backend.state.lock(){if s.track_key==key&&s.cover.is_none()&&!backend.closed.load(Ordering::Acquire){s.cover=Some(Arc::new(bytes));s.cover_version+=1;s.artwork_identity=format!("Netease|{}|{}",s.playback.track.as_ref().and_then(|t|t.song_id.clone()).unwrap_or_default(),url);s.playback.is_cover_loading=false;}}},Err(e)=>io::log(&backend.logs,"ARTWORK",&e)}});
    }
}
fn wait_delay(cancel:&AtomicBool,delay:Duration)->bool{let until=Instant::now()+delay;while Instant::now()<until{if cancel.load(Ordering::Acquire){return false}std::thread::sleep(Duration::from_millis(30));}true}

#[cfg(test)]
mod lyric_timing_tests {
    use super::*;

    #[test]
    fn fullscreen_slows_both_workers_without_expiring_the_feed_or_delaying_command_checks() {
        for normal_ms in [48, 64, 160] {
            let normal = Duration::from_millis(normal_ms);
            let reduced = sample_delay(true, false, normal_ms);
            assert!(normal < reduced && reduced < SMTC_FEED_MAX_AGE);
            assert_eq!(sample_delay(true, true, normal_ms), normal);
            assert_eq!(sample_delay(false, false, normal_ms), normal);
        }
    }

    #[test]
    fn lyric_offset_advances_or_delays_the_cursor_in_milliseconds() {
        let before_cue = Duration::from_millis(1999);
        assert_eq!(lyric_position(before_cue, 1.).as_millis(), 2000);
        assert_eq!(lyric_position(before_cue, 0.).as_millis(), 1999);
        assert_eq!(lyric_position(Duration::from_secs(2), -1.).as_millis(), 1999);
        assert_eq!(lyric_position(before_cue, -2500.), Duration::ZERO);
    }
}
