//! Native SMTC sessions. Every WinRT operation has an explicit bounded wait.
use std::{sync::{Arc,atomic::{AtomicU64,Ordering}},time::{Duration,Instant,SystemTime,UNIX_EPOCH},sync::mpsc};
use windows::{core::{Interface,IUnknown,Result},Foundation::TypedEventHandler,Media::Control::*,Storage::Streams::{DataReader,InputStreamOptions}};
use lyric_core::models::{Track,Playback};
use crate::brimdeck_smtc::{self,BrowserSwapGuard,TimelineReading,TimelineOwnership,WholeSecondClock,ticks_to_seconds};
use GlobalSystemMediaTransportControlsSession as Session;
use GlobalSystemMediaTransportControlsSessionPlaybackStatus as PlaybackStatus;

macro_rules! wait {
    ($operation:expr)=>{{
        let operation=$operation?;let deadline=Instant::now()+Duration::from_secs(2);
        while operation.Status()?.0==0{
            if Instant::now()>deadline{let _=operation.Cancel();return Err(windows::core::Error::from_hresult(windows::core::HRESULT(0x800705B4u32 as i32)))}
            std::thread::sleep(Duration::from_millis(5));
        }
        operation.GetResults()?
    }};
}
pub fn unix_ms()->i64{SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default().as_millis() as i64}
/// Read-only diagnostics: report the capabilities advertised by every session.
/// Never issues a seek, play/pause or other media command.
pub fn control_diagnostics()->Result<serde_json::Value>{
    unsafe{let _=windows::Win32::System::WinRT::RoInitialize(windows::Win32::System::WinRT::RO_INIT_MULTITHREADED);}
    let manager=wait!(GlobalSystemMediaTransportControlsSessionManager::RequestAsync());
    let current=manager.GetCurrentSession().ok();let sessions=manager.GetSessions()?;let mut rows=vec![];
    for i in 0..sessions.Size()?{let s=sessions.GetAt(i)?;let info=s.GetPlaybackInfo()?;let timeline=s.GetTimelineProperties()?;
        rows.push(serde_json::json!({"sourceId":s.SourceAppUserModelId()?.to_string(),"isCurrent":current.as_ref()==Some(&s),"status":info.PlaybackStatus()?.0,"canSeek":info.Controls()?.IsPlaybackPositionEnabled()?,"positionSeconds":timeline.Position()?.Duration as f64/10000000.,"startSeconds":timeline.StartTime()?.Duration as f64/10000000.,"endSeconds":timeline.EndTime()?.Duration as f64/10000000.}));
    }Ok(serde_json::json!({"readOnly":true,"sessions":rows}))
}
pub fn normalize_source(source:&str)->String{
    let s=source.to_lowercase();
    for (needles,name) in [(&["qqmusic","qq音乐"][..],"QQMusic"),(&["cloudmusic","netease","163music","music.163","wyy"][..],"Netease"),(&["kugou","kugoomusic","酷狗"][..],"Kugou"),(&["kwmusic","kuwo","酷我"][..],"Kuwo"),(&["spotify"][..],"Spotify"),(&["sodamusic","汽水音乐"][..],"SodaMusic"),(&["migu","咪咕"][..],"Migu"),(&["applemusic","apple music"][..],"AppleMusic"),(&["youtubemusic","youtube music"][..],"YouTubeMusic"),(&["potplayer"][..],"PotPlayer"),(&["saltplayer","salt player"][..],"SaltPlayer"),(&["lx-music","lxmusic"][..],"LXMusic"),(&["musicfree"][..],"MusicFree"),(&["yesplaymusic"][..],"YesPlayMusic"),(&["cider"][..],"Cider"),(&["foobar"][..],"Foobar2000"),(&["musicbee"][..],"MusicBee"),(&["aimp"][..],"AIMP"),(&["chrome","msedge","firefox","browser","opera","brave","vivaldi"][..],"Browser")]{
        if needles.iter().any(|n|s.contains(n)){return name.into()}
    }
    source.into()
}
pub fn normalize_metadata(source:&str,title:&str,artist:&str)->(String,String){
    let title=title.trim();let artist=artist.trim();
    if artist.is_empty()&&["Kugou","QQMusic","Kuwo","SodaMusic"].contains(&source){
        for separator in [" - "," – "," — "]{if let Some((singer,song))=title.split_once(separator){if !singer.trim().is_empty()&&!song.trim().is_empty(){return(song.trim().into(),singer.trim().into())}}}
    }
    (title.into(),artist.into())
}
/// Which media sessions may drive the island.
///
/// Expressed as exclusions, not as an allow-list: a session responds unless its source is named in
/// `ignored`. That is what lets a player nobody has heard of work without being added first — the
/// old allow-list silently ignored 汽水音乐, PotPlayer and every local player that was not one of the
/// six defaults. `only` is the diagnostic counterpart: the verification harnesses pin the island to
/// a single session with it, and it stays empty in normal operation.
#[derive(Debug,Clone,Default)]
pub struct SourceFilter{pub ignored:Vec<String>,pub only:Vec<String>}
impl SourceFilter{
    pub(crate) fn from_settings(settings: &serde_json::Value) -> Self {
        let list = |key: &str| settings[key].as_array().map(|values|
            values.iter().filter_map(serde_json::Value::as_str).map(str::to_owned).collect::<Vec<_>>());
        let mut ignored = list("IgnoredSources").unwrap_or_else(|| vec!["Browser".into()]);
        // The current browser toggle owns the legacy Browser exclusion. Callers
        // without the toggle still get the old allow/ignore-list behavior.
        if let Some(enabled) = settings["BrowserMediaEnabled"].as_bool() {
            ignored.retain(|rule| !rule.eq_ignore_ascii_case("Browser"));
            if !enabled { ignored.push("Browser".into()); }
        }
        Self { ignored, only: list("AllowedSources").unwrap_or_default() }
    }

    pub fn allows(&self,source:&str)->bool{
        if blocked(source){return false}
        if !self.only.is_empty()&&!self.only.iter().any(|rule|matches(rule,source)){return false}
        !self.ignored.iter().any(|rule|matches(rule,source))
    }
}
pub fn matches(rule:&str,source:&str)->bool{
    if rule.eq_ignore_ascii_case(source)||rule.eq_ignore_ascii_case(&normalize_source(source)){return true}
    let program=|s:&str|s.trim().trim_matches('"').rsplit(['\\','/']).next().unwrap_or(s).trim_end_matches(".exe").to_lowercase();
    let r=program(rule);r==program(source)||!r.contains('.')&&source.to_lowercase().split(['.','!','/','\\',':']).any(|p|p==r)
}
pub fn blocked(source:&str)->bool{let s=source.to_lowercase();["explorer","shellexperiencehost","searchhost","startmenuexperiencehost"].iter().any(|p|s.contains(p))}
pub fn netease_window_metadata(filter:&SourceFilter)->Option<(String,String)>{
    if !filter.allows("cloudmusic.exe"){return None}
    type Cache=(Instant,Option<(String,String)>);
    static CACHE:std::sync::OnceLock<std::sync::Mutex<Cache>>=std::sync::OnceLock::new();
    let mut cache=CACHE.get_or_init(||std::sync::Mutex::new((Instant::now()-Duration::from_secs(2),None))).lock().ok()?;
    if cache.0.elapsed()<Duration::from_secs(1){return cache.1.clone()}
    use windows::Win32::{UI::WindowsAndMessaging::{EnumWindows,IsWindowVisible,GetWindowTextW,GetWindowThreadProcessId},Foundation::{HWND,LPARAM,CloseHandle},System::Threading::{OpenProcess,PROCESS_QUERY_LIMITED_INFORMATION,QueryFullProcessImageNameW,PROCESS_NAME_WIN32}};
    unsafe extern "system" fn visit(window:HWND,param:LPARAM)->windows::core::BOOL{
        if !IsWindowVisible(window).as_bool(){return windows::core::BOOL(1)}let result=&mut *(param.0 as *mut Option<(String,String)>);
        let mut title=[0u16;1024];let count=GetWindowTextW(window,&mut title);if count<=0{return windows::core::BOOL(1)}
        let title=String::from_utf16_lossy(&title[..count as usize]);let Some((song,artist))=title.split_once(['-','|','—'])else{return windows::core::BOOL(1)};
        if song.trim().is_empty()||artist.trim().is_empty(){return windows::core::BOOL(1)}
        let mut pid=0;GetWindowThreadProcessId(window,Some(&mut pid));if let Ok(process)=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,false,pid){
            let mut name=[0u16;32768];let mut length=name.len() as u32;let ok=QueryFullProcessImageNameW(process,PROCESS_NAME_WIN32,windows::core::PWSTR(name.as_mut_ptr()),&mut length).is_ok();let _=CloseHandle(process);
            if ok{let path=String::from_utf16_lossy(&name[..length as usize]);let name=path.rsplit('\\').next().unwrap_or("").to_ascii_lowercase();if name=="cloudmusic.exe"{*result=Some((song.trim().into(),artist.trim().into()));return windows::core::BOOL(0)}}
        }windows::core::BOOL(1)
    }
    let mut result=None;unsafe{let _=EnumWindows(Some(visit),LPARAM(&mut result as *mut _ as isize));}*cache=(Instant::now(),result.clone());result
}
// Automatic SMTC selection adapted from H0308/taskbar-lyrics-displayer
// src/media/smtc_monitor.cpp and smtc/smtc_common.cpp, commit 3fae9287dfb0.
// Apache-2.0; see licenses/Lyrics-Upstream-NOTICE.txt. DotIsle source filters
// and polling are kept, and the upstream manual preference path is not ported.
fn same_session(left:&Session,right:&Session)->bool{
    if left.as_raw()==right.as_raw(){return true}
    match (left.cast::<IUnknown>(),right.cast::<IUnknown>()){
        (Ok(left),Ok(right))=>left.as_raw()==right.as_raw(),
        _=>false,
    }
}

fn session_priority(status:PlaybackStatus,current:bool,selected:bool)->Option<u8>{
    match status{
        PlaybackStatus::Playing=>Some(if current{0}else{1}),
        PlaybackStatus::Opened|PlaybackStatus::Changing|PlaybackStatus::Paused|PlaybackStatus::Stopped=>
            Some(if selected{2}else if current{3}else{4}),
        _=>None,
    }
}
#[derive(Clone)]pub struct MediaSample { pub playback:Playback,pub updated_ms:i64,pub status:String,pub rate:f64,pub cover_identity:String }
pub struct Media {
    manager:GlobalSystemMediaTransportControlsSessionManager,
    pub active:Option<GlobalSystemMediaTransportControlsSession>,
    pub events:Arc<AtomicU64>,manager_tokens:(i64,i64),session_tokens:Option<(GlobalSystemMediaTransportControlsSession,i64,i64,i64)>,
    cached_timeline:Option<GlobalSystemMediaTransportControlsSessionTimelineProperties>,cached_properties:Option<GlobalSystemMediaTransportControlsSessionMediaProperties>,properties_at:Instant,properties_events:u64,blank_since:Option<Instant>,
    browser_swap:BrowserSwapGuard,browser_shown:Option<MediaSample>,timeline_owner:TimelineOwnership,whole_seconds:WholeSecondClock,clock_track:String,
    artwork:crate::artwork::ArtworkCache,cover_rx:Option<mpsc::Receiver<(String,Option<Vec<u8>>)>>,cover_retry:Instant,property_events:Arc<AtomicU64>,cover_events:u64,
}
impl Media{
    pub fn new()->Result<Self>{
        unsafe{let _=windows::Win32::System::WinRT::RoInitialize(windows::Win32::System::WinRT::RO_INIT_MULTITHREADED);}
        let manager=wait!(GlobalSystemMediaTransportControlsSessionManager::RequestAsync());let events=Arc::new(AtomicU64::new(0));
        let count=events.clone();let a=manager.SessionsChanged(&TypedEventHandler::new(move|_,_|{count.fetch_add(1,Ordering::Relaxed);Ok(())}))?;
        let count=events.clone();let b=manager.CurrentSessionChanged(&TypedEventHandler::new(move|_,_|{count.fetch_add(1,Ordering::Relaxed);Ok(())}))?;
        Ok(Self{manager,active:None,events,manager_tokens:(a,b),session_tokens:None,cached_timeline:None,cached_properties:None,properties_at:Instant::now(),properties_events:u64::MAX,blank_since:None,browser_swap:Default::default(),browser_shown:None,timeline_owner:Default::default(),whole_seconds:Default::default(),clock_track:String::new(),artwork:Default::default(),cover_rx:None,cover_retry:Instant::now(),property_events:Arc::new(AtomicU64::new(0)),cover_events:u64::MAX})
    }
    pub fn read(&mut self,filter:&SourceFilter)->Result<MediaSample>{
        let sessions=self.manager.GetSessions()?;
        let current=self.manager.GetCurrentSession().ok();
        let mut best=None;
        let mut priority=u8::MAX;
        // Only consider listed sessions, even if Windows returns a stale CurrentSession.
        for i in 0..sessions.Size()?{
            let Ok(session)=sessions.GetAt(i)else{continue};
            let Ok(id)=session.SourceAppUserModelId()else{continue};
            let source_id=id.to_string();
            if source_id.trim().is_empty()||!filter.allows(&source_id){continue}
            let Ok(info)=session.GetPlaybackInfo()else{continue};
            let Ok(status)=info.PlaybackStatus()else{continue};
            let is_current=current.as_ref().is_some_and(|s|same_session(s,&session));
            let is_selected=self.active.as_ref().is_some_and(|s|same_session(s,&session));
            let Some(rank)=session_priority(status,is_current,is_selected)else{continue};
            if rank<priority{
                priority=rank;
                best=Some((session,source_id,info,status));
                if rank==0{break}
            }
        }
        let Some((session,source_id,info,status))=best else{self.set_active(None);return Ok(MediaSample{playback:Playback::idle(),updated_ms:0,status:"Closed".into(),rate:1.,cover_identity:String::new()})};
        self.set_active(Some(session.clone()));
        let source=normalize_source(&source_id);
        let events=self.property_events.load(Ordering::Acquire);
        if self.cached_properties.is_none() || events!=self.properties_events || self.properties_at.elapsed()>=Duration::from_millis(800){
            // A transient provider error must not tear down a valid session.
            match Self::properties(&session){Ok(p)=>{let blank=p.Title().map(|s|s.is_empty()).unwrap_or(true);let had_title=self.cached_properties.as_ref().and_then(|p|p.Title().ok()).is_some_and(|s|!s.is_empty());let now=Instant::now();if source!="Browser"&&blank&&had_title{let since=*self.blank_since.get_or_insert(now);if now.duration_since(since)>=Duration::from_millis(1500){self.cached_properties=Some(p);}}else{self.blank_since=None;self.cached_properties=Some(p);}self.properties_events=events;},Err(_)=>{}}
            self.properties_at=Instant::now();
        }
        let Some(props)=self.cached_properties.as_ref()else{
            // A responsive Windows session may publish metadata after playback status.
            // Do not tear down its listeners or reuse another provider's title.
            let mut playback=Playback::idle();
            playback.source_app_user_model_id=source_id;
            return Ok(MediaSample{playback,updated_ms:0,status:"WaitingMetadata".into(),rate:1.,cover_identity:String::new()});
        };
        let mut title=props.Title().map(|s|s.to_string()).unwrap_or_default();let mut artist=props.Artist().map(|s|s.to_string()).unwrap_or_default();
        if artist.trim().is_empty(){artist=props.AlbumArtist().map(|s|s.to_string()).unwrap_or_default()}
        if source=="Netease"&&(title.trim().is_empty()||title.eq_ignore_ascii_case("Unknown Title")){if let Some((name,singer))=netease_window_metadata(filter){title=name;artist=singer;}}
        let mut song_id=None;if let Ok(genres)=props.Genres(){for i in 0..genres.Size().unwrap_or(0){if let Ok(genre)=genres.GetAt(i){if let Some(id)=genre_song_id(&source,&genre.to_string()){song_id=Some(id);break}}}}

        let (title,artist)=normalize_metadata(&source,&title,&artist);let album=props.AlbumTitle().map(|s|s.to_string()).unwrap_or_default();
        let (artist,album)=brimdeck_smtc::artist_album(&source,artist,album);
        let playing=status==GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
        let status_name=match status{GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing=>"Playing",GlobalSystemMediaTransportControlsSessionPlaybackStatus::Paused=>"Paused",GlobalSystemMediaTransportControlsSessionPlaybackStatus::Stopped=>"Stopped",GlobalSystemMediaTransportControlsSessionPlaybackStatus::Closed=>"Closed",_=>"Changing"};
        let cover_key=format!("{source_id}|{title}|{artist}|{album}|{}",song_id.as_deref().unwrap_or(""));
        if self.clock_track!=cover_key{self.clock_track.clone_from(&cover_key);self.whole_seconds=Default::default();}
        let timeline=session.GetTimelineProperties().ok();
        let timeline_available=timeline.is_some();
        let timeline=timeline.or_else(||self.cached_timeline.clone());self.cached_timeline=timeline.clone();
        let now=Instant::now();let unix=unix_ms();
        let rate=info.PlaybackRate().ok().and_then(|r|r.Value().ok()).filter(|r|r.is_finite()&&(0.0..=32.).contains(r)).unwrap_or(1.);
        let timing=timeline.as_ref().and_then(read_timeline).filter(|t|!title.is_empty()&&self.timeline_owner.accept(&cover_key,*t));
        let duration=timing.map_or(0.,TimelineReading::duration);
        let position=timing.and_then(|t|t.position(unix).map(|position|(t,position)));
        // Cached properties can preserve the range, but are no evidence of
        // position when the current provider read failed.
        let (raw_position,updated_ms)=position.filter(|_|timeline_available).map_or((None,0),|(t,position)|{
            let raw=if source=="AppleMusic"{self.whole_seconds.correct(t,position,playing,rate)}else{ticks_to_seconds(position)};
            (Some(raw),t.stamp_ms)
        });
        let raw=raw_position.unwrap_or(0.);
        let browser=source=="Browser";
        if browser{
            let unix=unix_ms();
            let known=raw_position.filter(|raw|updated_ms>0&&updated_ms<=unix&&duration>0.&&*raw<=duration)
                .map(|raw|(raw+(if playing{(unix-updated_ms)as f64/1000.*rate.max(0.)}else{0.})).min(duration));
            if let Some(old)=self.browser_shown.as_ref(){
                if let Some(track)=old.playback.track.as_ref(){
                    if self.browser_swap.holds(old.playback.is_playing,(&track.title,&track.artist),playing,(&title,&artist),known,now){
                        return Ok(old.clone())
                    }
                }
            }
        }
        if self.artwork.select(cover_key.clone(),now){self.cover_rx=None;self.cover_retry=now;}
        if events!=self.cover_events{self.cover_retry=now;self.cover_events=events;}
        if let Some(receiver) = &self.cover_rx {
            match receiver.try_recv() {
                Ok((key, bytes)) => {
                    self.cover_rx = None;
                    self.artwork.accept(&key, bytes, now);
                }
                Err(mpsc::TryRecvError::Disconnected) => self.cover_rx = None,
                Err(mpsc::TryRecvError::Empty) => {}
            }
        }
        // Thumbnail streams are independent of song metadata/timeline polling.
        if self.cover_rx.is_none()&&now>=self.cover_retry{
            self.cover_retry=now+Duration::from_millis(if self.artwork.bytes.is_none(){350}else{1500});
            let props=props.clone();let key=cover_key.clone();let(tx,rx)=mpsc::channel();self.cover_rx=Some(rx);
            std::thread::spawn(move || {
                use windows::Win32::System::WinRT::{RoInitialize, RoUninitialize, RO_INIT_MULTITHREADED};
                let initialized = unsafe { RoInitialize(RO_INIT_MULTITHREADED) }.is_ok();
                let bytes = Self::cover(&props).ok().flatten();
                drop(props);
                if initialized { unsafe { RoUninitialize() }; }
                let _ = tx.send((key, bytes));
            });
        }
        let is_media=!title.trim().is_empty()&&status_name!="Closed";
        let track=if is_media{Some(Track{id:format!("{source}|{title}|{artist}"),title,artist,album,source_app:source,duration:Duration::from_secs_f64(duration.min(86400.)),song_id})}else{None};
        let sample=MediaSample{playback:Playback{track,is_playing:playing,position:Duration::from_secs_f64(raw.clamp(0.,86400.)),raw_position:raw_position.map(|raw|Duration::from_secs_f64(raw.clamp(0.,86400.))),extrapolated_position:None,cover_image_bytes:self.artwork.bytes.clone(),is_cover_loading:self.artwork.bytes.is_none(),source_app_user_model_id:source_id,can_seek:position.is_some()&&info.Controls().ok().and_then(|c|c.IsPlaybackPositionEnabled().ok()).unwrap_or(false)},updated_ms,status:status_name.into(),rate,cover_identity:cover_key};
        if browser{self.browser_shown=Some(sample.clone());}
        Ok(sample)
    }
    fn properties(session:&GlobalSystemMediaTransportControlsSession)->Result<GlobalSystemMediaTransportControlsSessionMediaProperties>{Ok(wait!(session.TryGetMediaPropertiesAsync()))}
    fn cover(props:&GlobalSystemMediaTransportControlsSessionMediaProperties)->Result<Option<Vec<u8>>>{
        let Ok(thumbnail)=props.Thumbnail()else{return Ok(None)};
        let stream=wait!(thumbnail.OpenReadAsync());let size=stream.Size()?;
        if size==0||size>4*1024*1024{return Ok(None)}
        let input=stream.GetInputStreamAt(0)?;let reader=DataReader::CreateDataReader(&input)?;
        reader.SetInputStreamOptions(InputStreamOptions::None)?;let count=wait!(reader.LoadAsync(size as u32));
        let mut bytes=vec![0u8;count as usize];reader.ReadBytes(&mut bytes)?;let _=reader.Close();Ok(Some(bytes))
    }
    fn set_active(&mut self,active:Option<GlobalSystemMediaTransportControlsSession>){
        match (&self.active,&active){(Some(left),Some(right)) if same_session(left,right)=>return,(None,None)=>return,_=>{}}
        if let Some((s,p,m,t))=self.session_tokens.take(){let _=s.RemovePlaybackInfoChanged(p);let _=s.RemoveMediaPropertiesChanged(m);let _=s.RemoveTimelinePropertiesChanged(t);}
        self.cached_timeline=None;self.cached_properties=None;self.blank_since=None;self.timeline_owner=Default::default();self.whole_seconds=Default::default();self.clock_track.clear();self.browser_swap=Default::default();self.browser_shown=None;self.artwork.select(String::new(),Instant::now());self.cover_rx=None;self.cover_retry=Instant::now();
        self.active=active.clone();
        if let Some(s)=active{
            let c=self.events.clone();let p=s.PlaybackInfoChanged(&TypedEventHandler::new(move|_,_|{c.fetch_add(1,Ordering::Relaxed);Ok(())})).unwrap_or(0);
            let c=self.events.clone();let properties=self.property_events.clone();let m=s.MediaPropertiesChanged(&TypedEventHandler::new(move|_,_|{c.fetch_add(1,Ordering::Relaxed);properties.fetch_add(1,Ordering::Release);Ok(())})).unwrap_or(0);
            let c=self.events.clone();let t=s.TimelinePropertiesChanged(&TypedEventHandler::new(move|_,_|{c.fetch_add(1,Ordering::Relaxed);Ok(())})).unwrap_or(0);
            self.session_tokens=Some((s,p,m,t));
        }
    }
    pub fn command(session:&GlobalSystemMediaTransportControlsSession,action:&str,seconds:f64)->Result<bool>{
        Ok(match action{"toggle"=>wait!(session.TryTogglePlayPauseAsync()),"play"=>wait!(session.TryPlayAsync()),"pause"=>wait!(session.TryPauseAsync()),"next"=>wait!(session.TrySkipNextAsync()),"previous"=>wait!(session.TrySkipPreviousAsync()),"seek"=>{if !seconds.is_finite()||seconds<0.||!session.GetPlaybackInfo()?.Controls()?.IsPlaybackPositionEnabled()?{return Ok(false)}let Some(target)=read_timeline(&session.GetTimelineProperties()?).and_then(|t|t.seek(seconds))else{return Ok(false)};wait!(session.TryChangePlaybackPositionAsync(target))},_=>false})
    }
}
fn read_timeline(t:&GlobalSystemMediaTransportControlsSessionTimelineProperties)->Option<TimelineReading>{
    Some(TimelineReading{start:t.StartTime().ok()?.Duration,end:t.EndTime().ok()?.Duration,
        min_seek:t.MinSeekTime().ok().map(|t|t.Duration),max_seek:t.MaxSeekTime().ok().map(|t|t.Duration),
        position:t.Position().ok()?.Duration,stamp_ms:t.LastUpdatedTime().ok()?.UniversalTime/10000-11644473600000})
}
impl Drop for Media{fn drop(&mut self){self.set_active(None);let _=self.manager.RemoveSessionsChanged(self.manager_tokens.0);let _=self.manager.RemoveCurrentSessionChanged(self.manager_tokens.1);}}
#[cfg(test)]mod tests{use super::*;#[test]fn rules_preserve_whitelist_boundaries(){assert!(matches("QQMusic","QQMusic.exe"));assert!(matches("Browser","chrome.exe"));assert!(!matches("Spotify","chrome.exe"));assert!(blocked("Microsoft.Windows.ShellExperienceHost"));}
/// The filter answers "does this respond?" for every player the app has never heard of, which is the
/// whole point of turning the old allow-list around. Only what is named here stays silent.
#[test]fn only_named_players_are_excluded(){
    let filter=SourceFilter{ignored:vec!["Browser".into()],only:vec![]};
    assert!(filter.allows("SodaMusic.exe"));
    assert!(filter.allows("PotPlayerMini64.exe"));
    assert!(filter.allows("QQMusic.exe"));
    assert!(!filter.allows("chrome.exe"));
    assert!(!filter.allows("Microsoft.Windows.ShellExperienceHost"));
}
#[test]fn browser_toggle_overrides_the_legacy_exclusion_on_each_read(){
    let mut settings = serde_json::json!({"IgnoredSources":["browser","Netease"], "BrowserMediaEnabled":false});
    for enabled in [false, true, false] {
        settings["BrowserMediaEnabled"] = enabled.into();
        let filter = SourceFilter::from_settings(&settings);
        for source in ["Chrome.exe", "MSEdge", "Mozilla.Firefox", "brave.exe"] {
            assert_eq!(filter.allows(source), enabled, "{source}");
        }
        assert!(!filter.allows("cloudmusic.exe"));
        assert!(filter.allows("QQMusic.exe"));
        assert!(!filter.allows("Microsoft.Windows.ShellExperienceHost"));
    }
}
#[test]fn missing_browser_toggle_keeps_legacy_lists_and_diagnostic_pins(){
    assert!(!SourceFilter::from_settings(&serde_json::json!({})).allows("Chrome.exe"));
    assert!(SourceFilter::from_settings(&serde_json::json!({"IgnoredSources":[]})).allows("Chrome.exe"));
    assert!(!SourceFilter::from_settings(&serde_json::json!({"IgnoredSources":[], "BrowserMediaEnabled":false})).allows("Chrome.exe"));
    let pinned = SourceFilter::from_settings(&serde_json::json!({"BrowserMediaEnabled":true,"AllowedSources":["LyricIsland.Verify13"]}));
    assert!(pinned.allows("LyricIsland.Verify13"));
    assert!(!pinned.allows("Chrome.exe"));
}
/// A blocked built-in still reaches its aliases: 网易云 is one session id in SMTC and another in the
/// window-title fallback, and both have to go quiet together.
#[test]fn exclusion_follows_aliases_and_the_diagnostic_pin(){
    let netease=SourceFilter{ignored:vec!["Netease".into()],only:vec![]};
    assert!(!netease.allows("cloudmusic.exe"));
    assert!(!netease.allows("Netease"));
    assert!(netease.allows("QQMusic.exe"));
    let pinned=SourceFilter{ignored:vec![],only:vec!["LyricIsland.Verify13".into()]};
    assert!(pinned.allows("LyricIsland.Verify13"));
    assert!(!pinned.allows("QQMusic.exe"));
}
#[test]fn automatic_session_priority_keeps_paused_player_until_another_plays(){
    use PlaybackStatus as S;
    let selected=session_priority(S::Paused,false,true);
    let unrelated_current=session_priority(S::Paused,true,false);
    assert!(selected.unwrap()<unrelated_current.unwrap());
    assert!(session_priority(S::Playing,false,false).unwrap()<selected.unwrap());
    assert!(session_priority(S::Playing,true,false).unwrap()<session_priority(S::Playing,false,false).unwrap());
}
#[test]fn automatic_session_priority_skips_ghosts_but_keeps_transition_states(){
    use PlaybackStatus as S;
    assert_eq!(session_priority(S::Closed,true,true),None);
    for status in [S::Opened,S::Changing,S::Stopped]{
        assert_eq!(session_priority(status,false,true),Some(2));
    }
    assert_eq!(session_priority(S::Paused,false,false),Some(4));
    assert_eq!(session_priority(S::Paused,true,false),Some(3));
}}




fn genre_song_id(source:&str,genre:&str)->Option<String>{let prefixes:&[&str]=match source{"Netease"=>&["NCM-"],"QQMusic"=>&["QQ-"],"Kugou"=>&["KG-","KUGOU-","KGM-"],_=>&[]};for prefix in prefixes{if genre.get(..prefix.len()).is_some_and(|p|p.eq_ignore_ascii_case(prefix)){let id=&genre[prefix.len()..];if source=="Kugou"{if id.len()==32&&id.bytes().all(|b|b.is_ascii_hexdigit()){return Some(id.into())}}else if !id.is_empty()&&id.bytes().all(|b|b.is_ascii_alphanumeric()){return Some(id.into())}}}None}
#[cfg(test)]mod domestic_tests{use super::*;
 #[test]fn player_aliases_and_combined_titles_are_normalized(){for alias in ["KuGouMusic.exe","Kugou","酷狗音乐"]{assert_eq!(normalize_source(alias),"Kugou");}assert_eq!(normalize_metadata("Kugou","歌手 - 歌曲",""),("歌曲".into(),"歌手".into()));assert_eq!(normalize_metadata("Kugou","歌曲 - Live","歌手"),("歌曲 - Live".into(),"歌手".into()));assert_eq!(normalize_metadata("Spotify","A - B",""),("A - B".into(),"".into()));}
 #[test]fn hash_namespaces_do_not_confuse_numeric_song_ids(){assert!(genre_song_id("Kugou","KG-12345").is_none());assert!(genre_song_id("QQMusic","NCM-12345").is_none());assert_eq!(genre_song_id("Kugou","kg-0123456789abcdef0123456789ABCDEF").as_deref(),Some("0123456789abcdef0123456789ABCDEF"));}
}
