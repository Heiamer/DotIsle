//! QQ Music local transport, adapted from BrimDeck's QqMediaConnection.cs
//! (d3215210e2f337c93784e862bea9830754030819, Apache-2.0).
//! Only the media subscription is used. No player commands, patching or launch.

use crate::media::{unix_ms,MediaSample};
use lyric_core::models::{Playback,Track};
use serde_json::Value;
use std::{fs::{File,OpenOptions},io::{self,Read,Write},os::windows::{fs::OpenOptionsExt,io::AsRawHandle},path::Path,time::{Duration,Instant}};
use windows::{core::PWSTR,Win32::{Foundation::{CloseHandle,HANDLE},System::{Pipes::{GetNamedPipeServerProcessId,PeekNamedPipe},Threading::{OpenProcess,QueryFullProcessImageNameW,PROCESS_NAME_FORMAT,PROCESS_QUERY_LIMITED_INFORMATION}}}};

const MAX_LINE:usize=65_536;
const PIPE:&str=r"\\.\pipe\y.qq.com\QQMusicTransportServer";
const LOGIN:&[u8]=b"{\"cmd\":\"login\",\"params\":{\"appName\":\"DotIsle\",\"appKey\":\"DotIsle\"}}\n";

#[derive(Clone,Copy,Default,PartialEq,Eq)]
enum Status{#[default] Unknown,Stopped,Playing,Paused}
#[derive(Default)]
struct Song{title:String,artist:String,album:String,id:Option<String>,status:Status,progress:Option<(u64,u64,i64)>,lyric:Option<String>}
#[derive(Default)]
struct Subscription{ready:bool,song:Song}

fn text<'a>(data:&'a Value,key:&str)->&'a str{data[key].as_str().unwrap_or_default().trim()}
fn number(v:&Value)->Option<u64>{v.as_u64().or_else(||v.as_str()?.parse().ok())}
fn song_id(data:&Value)->Option<String>{
    for key in ["songmid","mid"]{let mid=text(data,key);if (8..=32).contains(&mid.len())&&mid.bytes().all(|b|b.is_ascii_alphanumeric()){return Some(format!("qq:{mid}"))}}
    for key in ["songid","id"]{if let Some(id)=number(&data[key]).filter(|id|(1..10_000_000_000_000_000).contains(id)){return Some(format!("qqid:{id}"))}}
    None
}

pub(crate) fn system_song_id(raw:&str)->Option<String>{
    if !raw.is_empty()&&raw.bytes().all(|b|b.is_ascii_digit()){
        return (raw.len()<=16&&!raw.starts_with('0')).then(||format!("qqid:{raw}"));
    }
    ((8..=32).contains(&raw.len())&&raw.bytes().all(|b|b.is_ascii_alphanumeric())).then(||format!("qq:{raw}"))
}
impl Subscription{
    fn accept(&mut self,message:&[u8],now:i64)->io::Result<()>{
        let v:Value=serde_json::from_slice(message)?;
        if text(&v,"reply")=="login"{
            if number(&v["code"])!=Some(0){return Err(io::Error::other("QQ media subscription rejected"))}
            self.ready=true;
            return Ok(())
        }
        if !self.ready||!v["data"].is_object(){return Ok(())}
        let d=&v["data"];
        let song=&mut self.song;
        match text(&v,"notify"){
            "song"=>{
                let (title,artist,album)=(text(d,"title"),text(d,"singer"),text(d,"album"));
                let id=song_id(d);
                let changed=title!=song.title||artist!=song.artist||album!=song.album||id.as_ref().zip(song.id.as_ref()).is_some_and(|(a,b)|a!=b);
                if changed{song.progress=None;song.lyric=None;}
                song.title=title.into();song.artist=artist.into();song.album=album.into();if id.is_some()||changed{song.id=id;}
            }
            "status"=>{
                let Some(value)=number(&d["value"])else{return Ok(())};
                // Status notifications carry no playback position. Keep the
                // last progress notification intact across pause and resume.
                song.status=match value{2=>Status::Stopped,3=>Status::Playing,4=>Status::Paused,_=>Status::Unknown};
                if matches!(song.status,Status::Stopped|Status::Unknown){song.lyric=None;}
            }
            "lyric"=>{
                if song.title.is_empty()||song.status==Status::Stopped{return Ok(())}
                if let Some(line)=d["text"].as_str(){
                    let line=line.trim();
                    song.lyric=(!line.is_empty()&&line.len()<=4096).then(||line.split_whitespace().collect::<Vec<_>>().join(" "));
                }
            }
            "progress"=>{
                let Some((len,raw))=number(&d["duration"]).zip(number(&d["playtime"]))else{return Ok(())};
                if len>0&&len<=86_400_000&&raw<=len&&!song.title.is_empty(){song.progress=Some((raw,len,now));}
            }
            _=>{}
        }
        Ok(())
    }

    fn sample(&self)->Option<MediaSample>{
        let s=&self.song;
        if !self.ready||s.title.is_empty()||matches!(s.status,Status::Unknown|Status::Stopped){return None}
        let (raw,len,stamp)=s.progress.unwrap_or_default();
        let mut t=Track::new(format!("QQMusic|{}|{}",s.title,s.artist),&s.title,&s.artist,&s.album,"QQMusic",Duration::from_millis(len));
        t.song_id=s.id.clone();
        let key=format!("qq-transport|{}|{}",t.id,t.song_id.as_deref().unwrap_or(""));
        let playing=s.status==Status::Playing;
        Some(MediaSample{playback:Playback{track:Some(t),is_playing:playing,position:Duration::from_millis(raw),raw_position:s.progress.map(|_|Duration::from_millis(raw)),source_app_user_model_id:"QQMusic.exe".into(),..Default::default()},updated_ms:stamp,status:if playing{"Playing"}else{"Paused"}.into(),rate:1.,cover_identity:key})
    }
}

fn verified_owner(file:&File)->bool{unsafe{
    let mut pid=0;
    if GetNamedPipeServerProcessId(HANDLE(file.as_raw_handle()),&mut pid).is_err()||pid==0{return false}
    let Ok(process)=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,false,pid)else{return false};
    let mut path=[0u16;32768];let mut len=path.len() as u32;
    let ok=QueryFullProcessImageNameW(process,PROCESS_NAME_FORMAT(0),PWSTR(path.as_mut_ptr()),&mut len).is_ok();
    let _=CloseHandle(process);
    ok&&path.get(..len as usize).is_some_and(|w|{
        let exe=String::from_utf16_lossy(w);
        Path::new(&exe).file_name().and_then(|x|x.to_str()).is_some_and(|x|x.eq_ignore_ascii_case("QQMusic.exe"))
    })
}}

struct Wire{file:File,pending:Vec<u8>,opened:Instant,state:Subscription}
impl Wire{
    fn connect()->io::Result<Self>{
        let mut file=OpenOptions::new().read(true).write(true).security_qos_flags(0x0011_0000).open(PIPE)?;
        if !verified_owner(&file){return Err(io::Error::other("unexpected QQ transport owner"))}
        file.write_all(LOGIN)?;
        Ok(Self{file,pending:Vec::new(),opened:Instant::now(),state:Subscription::default()})
    }
    fn read(&mut self)->io::Result<()>{
        if !self.state.ready&&self.opened.elapsed()>Duration::from_millis(1500){return Err(io::Error::other("QQ transport login timeout"))}
        // Keep the media loop bounded; only read bytes already queued for this sole reader.
        for _ in 0..4{
            let mut available=0;
            unsafe{PeekNamedPipe(HANDLE(self.file.as_raw_handle()),None,0,None,Some(&mut available),None)}?;
            if available==0{break}
            let mut buffer=[0;8192];let take=(available as usize).min(buffer.len());
            let n=self.file.read(&mut buffer[..take])?;
            if n==0{return Err(io::Error::other("QQ transport disconnected"))}
            for chunk in buffer[..n].split_inclusive(|&b|b==b'\n'){
                if let Some(line)=chunk.strip_suffix(b"\n"){
                    self.append(line)?;
                    if !self.pending.is_empty(){self.state.accept(&self.pending,unix_ms())?;}
                    self.pending.clear();
                }else{self.append(chunk)?;}
            }
        }
        Ok(())
    }
    fn append(&mut self,bytes:&[u8])->io::Result<()>{
        if self.pending.len()+bytes.len()>MAX_LINE{return Err(io::Error::other("QQ transport frame too large"))}
        self.pending.extend_from_slice(bytes);Ok(())
    }
}

#[derive(Default)]
pub(crate) struct QqCapture{wire:Option<Wire>,retry:Option<Instant>}
impl QqCapture{
    pub(crate) fn lyric(&self)->Option<&str>{self.wire.as_ref()?.state.song.lyric.as_deref()}
    pub(crate) fn read(&mut self,allowed:bool)->Option<MediaSample>{
        if !allowed{*self=Self::default();return None}
        if self.wire.is_none()&&self.retry.is_none_or(|t|Instant::now()>=t){
            self.retry=Some(Instant::now()+Duration::from_secs(5));
            self.wire=Wire::connect().ok();
        }
        if self.wire.as_mut().is_some_and(|wire|wire.read().is_err()){
            self.wire=None;self.retry=Some(Instant::now()+Duration::from_secs(5));
        }
        self.wire.as_ref()?.state.sample()
    }
}

#[cfg(test)]
mod tests{
    use super::*;
    #[test]
    fn captures_full_track_and_resets_progress_on_song_change(){
        let mut wire=Subscription::default();
        let song=br#"{"notify":"song","data":{"title":"Song","singer":"Artist","album":"Album","mid":"abc12345"}}"#;
        wire.accept(song,1000).unwrap();assert!(wire.sample().is_none());
        wire.accept(br#"{"reply":"login","code":0}"#,1000).unwrap();
        wire.accept(song,1000).unwrap();
        wire.accept(br#"{"notify":"status","data":{"value":3}}"#,1000).unwrap();
        wire.accept(br#"{"notify":"progress","data":{"duration":120000,"playtime":4000}}"#,1200).unwrap();
        let f=wire.sample().unwrap();assert_eq!(f.playback.raw_position,Some(Duration::from_secs(4)));
        let t=f.playback.track.unwrap();assert_eq!((t.title.as_str(),t.artist.as_str(),t.album.as_str(),t.song_id.as_deref()),("Song","Artist","Album",Some("qq:abc12345")));
        wire.accept(br#"{"notify":"status","data":{"value":4}}"#,1700).unwrap();
        let paused=wire.sample().unwrap();
        assert!(!paused.playback.is_playing);
        assert_eq!(paused.playback.raw_position,Some(Duration::from_secs(4)));
        assert_eq!(paused.updated_ms,1200);
        wire.accept(br#"{"notify":"lyric","data":{"text":"  current  line  "}}"#,1750).unwrap();
        assert_eq!(wire.song.lyric.as_deref(),Some("current line"));
        wire.accept(br#"{"notify":"song","data":{"title":"Other"}}"#,1800).unwrap();assert!(wire.song.lyric.is_none());assert!(wire.sample().unwrap().playback.raw_position.is_none());
        wire.accept(br#"{"notify":"progress","data":{"duration":500,"playtime":900}}"#,1900).unwrap();assert!(wire.sample().unwrap().playback.raw_position.is_none());
    }
}
