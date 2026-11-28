//! Read-only live probe for the QQ Music -> music DLL -> lyrics DLL -> renderer frame; this check never uses online providers.
use dotisle_module_api::Client;
use serde_json::{json,Value};
use std::{collections::HashSet,time::{Duration,Instant}};

fn main()->Result<(),String>{
 let root=std::env::args_os().nth(1).ok_or("pass a scratch directory")?;
 let root=std::path::PathBuf::from(root);
 std::fs::create_dir_all(&root).map_err(|e|e.to_string())?;
 let seconds=std::env::args().nth(2).and_then(|s|s.parse::<u64>().ok()).unwrap_or(25).clamp(5,120);
 let music=Client::open("music")?;
 let handle=music.call("backend.new",json!({"settings":{"AllowedSources":["QQMusic"],"LocalLyricsOnly":true},"data":root.join("data"),"local":root.join("local"),"logs":root.join("logs")}))?["handle"].as_u64().ok_or("backend handle missing")?;
 let start=Instant::now();let mut seen=HashSet::new();let mut providers=HashSet::new();let mut track=Value::Null;
 let mut line=Value::Null;let mut line_changes=0;let mut previous_position=None;let mut progress=false;
 let mut native=false;let mut paused=false;
 while start.elapsed()<Duration::from_secs(seconds){
  let s=music.call("backend.snapshot",json!({"handle":handle,"last_cover":u64::MAX}))?;
  if s["track"]["sourceApp"]=="QQMusic"{
   let t=&s["track"];let id=t["id"].as_str().unwrap_or("").to_owned();
   if track["id"]!=t["id"]{track=t.clone();line=Value::Null;previous_position=None;}
   seen.insert(id);
   if let Some(p)=s["positionSeconds"].as_f64(){if s["rawSeconds"].is_number(){progress|=previous_position.is_some_and(|last|p>last+0.05);previous_position=Some(p);}}
   native|=s["durationSource"]=="QQ 音乐本机媒体传输";
   paused|=s["isPlaying"]==false;
   if let Some(source)=s["lyricSource"].as_str().filter(|v|!v.is_empty()){
    if providers.insert(source.to_owned()){println!("lyrics provider: {source}");}
    if s["nativeLyricFallback"]==true&&s["frame"]["currentLine"].as_str().is_some_and(|v|!v.is_empty())&&line!=s["frame"]["currentLine"]{line_changes+=1;line=s["frame"]["currentLine"].clone();}
   }
  }
  std::thread::sleep(Duration::from_millis(200));
 }
 music.call("backend.drop",json!({"handle":handle}))?;
 println!("{}",json!({"native":native,"distinctTracks":seen.len(),"hasArtist":track["artist"].as_str().is_some_and(|v|!v.is_empty()),"hasAlbum":track["album"].as_str().is_some_and(|v|!v.is_empty()),"hasSongId":track["songId"].is_string(),"advancing":progress,"pausedObserved":paused,"lyricProviders":providers,"lyricLinesObserved":line_changes}));
 if !native||!progress||line_changes==0{return Err("live path not verified; expected native QQ, advancing playback and a native lyric frame".into())}
 Ok(())
}
