//! Local lyrics adapters adapted from BrimDeck (Apache-2.0, d3215210e2f3).
//! Reads only the individual player lyric caches. No player modifications or network I/O.
use crate::{crypto, formats};
use lyric_core::{identity, models::*};
use regex::Regex;
use std::{
    fs::{self, File, Metadata},
    io::Read,
    os::windows::{ffi::OsStrExt, fs::MetadataExt},
    path::{Component, Path, PathBuf, Prefix},
    sync::{atomic::{AtomicBool, Ordering}, LazyLock},
    time::{SystemTime, UNIX_EPOCH},
};

const MAX_FILE: u64 = 2 * 1024 * 1024;
const MAX_FILES: usize = 8192;
const REPARSE_POINT: u32 = 0x400;
const TTML_NS: &str = "http://www.w3.org/ns/ttml";

pub(crate) fn find(track: &Track, started_ms: Option<i64>, cancel: &AtomicBool) -> Option<Selection> {
    if cancel.load(Ordering::Acquire) { return None; }
    match track.source_app.as_str() {
        "AppleMusic" => {
            let now = file_time(SystemTime::now())?;
            let started = started_ms.filter(|&v| v <= now && v >= now - 86_400_000)?;
            let packages = PathBuf::from(std::env::var_os("LOCALAPPDATA")?).join("Packages");
            if !local_drive(&packages) { return None; }
            let mut roots = Vec::new();
            for e in fs::read_dir(packages).ok()?.take(MAX_FILES).flatten() {
                if !e.file_name().to_string_lossy().starts_with("AppleInc.AppleMusicWin_") { continue; }
                let package = e.path();
                let ac = package.join("AC");
                let root = ac.join("INetCache");
                if [&package, &ac, &root].into_iter().all(|p| real_dir(p)) { roots.push(root); }
            }
            apple(&roots, track, started, now, cancel)
        }
        "Kugou" => {
            let ini = PathBuf::from(std::env::var_os("APPDATA")?).join("KuGou8/KuGou.ini");
            if !local_drive(&ini) { return None; }
            let root = kugou_root(&read_bounded(&ini, 1024 * 1024)?)?;
            if !local_drive(&root) || !local_drive(&root.canonicalize().ok()?) || !real_dir(&root) { return None; }
            kugou(&root, track, cancel)
        }
        _ => None,
    }
}

fn local_drive(path: &Path) -> bool {
    let Some(Component::Prefix(p)) = path.components().next() else { return false };
    let letter = match p.kind() { Prefix::Disk(c) | Prefix::VerbatimDisk(c) => c, _ => return false };
    if !path.has_root() || path.components().any(|c| c == Component::ParentDir) { return false; }
    let root = format!("{}:\\", char::from(letter));
    let wide = std::ffi::OsStr::new(&root).encode_wide().chain([0]).collect::<Vec<_>>();
    // DRIVE_REMOVABLE and DRIVE_FIXED only; never follow a configured UNC or mapped network drive.
    #[link(name = "kernel32")]
    extern "system" { fn GetDriveTypeW(root: *const u16) -> u32; }
    matches!(unsafe { GetDriveTypeW(wide.as_ptr()) }, 2 | 3)
}

fn real_dir(p: &Path) -> bool {
    p.symlink_metadata().is_ok_and(|m| m.is_dir() && m.file_attributes() & REPARSE_POINT == 0)
}

fn read_bounded(path: &Path, limit: u64) -> Option<Vec<u8>> {
    let m = path.symlink_metadata().ok()?;
    if !m.is_file() || m.file_attributes() & REPARSE_POINT != 0 || m.len() > limit { return None; }
    let mut out = Vec::new();
    File::open(path).ok()?.take(limit + 1).read_to_end(&mut out).ok()?;
    (out.len() as u64 <= limit).then_some(out)
}

fn select(provider: &str, id: &str, content: Lyrics) -> Selection {
    Selection { provider_id: Provider::new(provider), candidate_id: id.to_owned(), content, score: 100 }
}

fn file_time(time: SystemTime) -> Option<i64> {
    time.duration_since(UNIX_EPOCH).ok()?.as_millis().try_into().ok()
}

fn near_start(m: &Metadata, started: i64, now: i64) -> bool {
    [m.created().ok(), m.modified().ok()].into_iter().flatten().filter_map(file_time)
        .any(|time| (started - 5_000..=started.saturating_add(15_000).min(now.saturating_add(1_000))).contains(&time))
}

// BrimDeck keys the Apple cache by TTML duration and time of creation. We do not
// guess from earlier files or choose between two different IDs of the same length.
fn apple(roots: &[PathBuf], track: &Track, started: i64, now: i64, cancel: &AtomicBool) -> Option<Selection> {
    let duration = u64::try_from(track.duration.as_millis()).ok()?;
    if duration == 0 { return None; }
    let mut dirs = roots.iter().cloned().map(|p| (p,0)).collect::<Vec<_>>();
    let mut seen = 0;
    let mut parsed = 0;
    let mut found: Option<(String,Lyrics)> = None;
    while let Some((dir, depth)) = dirs.pop() {
        let Ok(entries) = fs::read_dir(dir) else { continue };
        for e in entries.flatten() {
            seen += 1;
            if seen > MAX_FILES || cancel.load(Ordering::Relaxed) { return None; }
            let Ok(kind) = e.file_type() else { continue };
            let p = e.path();
            if depth < 5 && kind.is_dir() && real_dir(&p) { dirs.push((p, depth+1)); continue; }
            if !kind.is_file() { continue; }
            let name = e.file_name(); let name = name.to_string_lossy();
            if !name.starts_with("ttmlLyrics") || !name.ends_with(".json") { continue; }
            let Ok(m) = e.metadata() else { continue };
            if !near_start(&m,started,now) { continue; }
            parsed += 1;
            if parsed > 32 { return None; }
            let Some((id, lyric)) = read_bounded(&p,MAX_FILE).and_then(|bytes| apple_entry(&bytes,duration)) else { continue };
            if found.as_ref().is_some_and(|(old, content)| old != &id || !same_lines(content,&lyric)) { return None; }
            found = Some((id,lyric));
        }
    }
    found.map(|(id,content)| select("AppleMusicLocal",&id,content))
}

fn apple_entry(bytes: &[u8], duration: u64) -> Option<(String,Lyrics)> {
    let value: serde_json::Value = serde_json::from_slice(bytes.strip_prefix(b"\xef\xbb\xbf").unwrap_or(bytes)).ok()?;
    if value["status"] != "success" { return None; }
    let id = value["lyricsId"].as_str().filter(|id| !id.is_empty() && id.len()<=128)?;
    let text = value["ttml"].as_str()?;
    let doc = roxmltree::Document::parse(text).ok()?;
    let root = doc.root_element();
    if !root.has_tag_name((TTML_NS,"tt")) { return None; }
    let body = root.children().find(|n| n.has_tag_name((TTML_NS,"body")))?;
    let length = formats::time(body.attribute("dur")?)?;
    if length == 0 || length.abs_diff(duration) > 1000 { return None; }
    let lyrics = formats::parse(&Payload { format: Format::Ttml, original: text.to_owned(), translation: String::new(), instrumental: false }).ok()?;
    (lyrics.usable() && lyrics.lines.iter().all(|line| line.at <= length)).then(|| (id.to_owned(),lyrics))
}

fn kugou_root(bytes: &[u8]) -> Option<PathBuf> {
    let text = if bytes.starts_with(&[0xff,0xfe]) || bytes.starts_with(&[0xfe,0xff]) || bytes.get(1) == Some(&0) {
        let (bytes, big) = if bytes.starts_with(&[0xfe,0xff]) { (&bytes[2..],true) }
            else { (bytes.strip_prefix(&[0xff,0xfe]).unwrap_or(bytes),false) };
        String::from_utf16(&bytes.chunks_exact(2).map(|b| if big { u16::from_be_bytes([b[0],b[1]]) } else { u16::from_le_bytes([b[0],b[1]]) }).collect::<Vec<_>>()).ok()?
    } else { std::str::from_utf8(bytes).ok()?.trim_start_matches('\u{feff}').to_owned() };
    let folder = text.lines().filter_map(|row| row.split_once('='))
        .find(|(key,_)| key.trim().eq_ignore_ascii_case("LyricPath"))?.1.trim().trim_matches('"');
    (!folder.is_empty() && folder.len()<=2048 && !folder.contains('\0')).then(|| PathBuf::from(folder))
}

static KRC_NAME: LazyLock<Regex> = LazyLock::new(|| Regex::new(r"^(.+?) - (.+)-([0-9a-fA-F]{32})-[0-9]+-[0-9a-fA-F]+$").unwrap());

fn kugou(root: &Path, track: &Track, cancel: &AtomicBool) -> Option<Selection> {
    let hash = track.song_id.as_deref().map(|s| s.strip_prefix("kugou:").unwrap_or(s))
        .filter(|s| s.len()==32 && s.bytes().all(|c| c.is_ascii_hexdigit()));
    let artist = artist_key(&track.artist);
    let title = identity::normalized(&track.title);
    if hash.is_none() && (artist.is_empty() || title.is_empty()) { return None; }
    let mut found: Option<(String,Lyrics)> = None;
    let mut matched = 0;
    for (i,e) in fs::read_dir(root).ok()?.enumerate() {
        if i>=MAX_FILES || cancel.load(Ordering::Relaxed) { return None; }
        let Ok(e) = e else { continue };
        let name = e.file_name(); let name = name.to_string_lossy();
        if !name.to_ascii_lowercase().ends_with(".krc") { continue; }
        let Some(m) = KRC_NAME.captures(&name[..name.len()-4]) else { continue };
        if !hash.map_or_else(|| artist==artist_key(&m[1]) && title==identity::normalized(&m[2]), |h| h.eq_ignore_ascii_case(&m[3])) { continue; }
        matched += 1;
        if matched>24 { return None; }
        let Some(bytes) = read_bounded(&e.path(),MAX_FILE) else { continue };
        if !bytes.starts_with(b"krc1") { continue; }
        let Ok(text) = crypto::krc_text(&bytes) else { continue };
        if hash.is_none() && !track.duration.is_zero() && text.lines().find_map(|r| r.trim().strip_prefix("[total:")?.strip_suffix(']')?.parse::<u64>().ok().filter(|&n| n>0))
            .is_some_and(|len| track.duration.as_millis().abs_diff(len as u128)>2000) { continue; }
        let Ok(lyrics) = formats::parse(&Payload { format: Format::Krc, original: text, translation: String::new(), instrumental: false }) else { continue };
        if !lyrics.usable() { continue; }
        if hash.is_none() && found.as_ref().is_some_and(|(_, previous)| !same_lines(previous,&lyrics)) { return None; }
        if hash.is_some() { return Some(select("KugouLocal",&m[3],lyrics)); }
        found=Some((m[3].to_owned(),lyrics));
    }
    found.map(|(id,lyrics)| select("KugouLocal",&id,lyrics))
}

fn artist_key(s: &str) -> Vec<String> {
    let mut names=identity::artists(s).iter().map(|a| identity::normalized(a)).filter(|a| !a.is_empty()).collect::<Vec<_>>();
    names.sort(); names.dedup(); names
}

fn same_lines(a:&Lyrics,b:&Lyrics)->bool {
    a.lines.len()==b.lines.len() && a.lines.iter().zip(&b.lines).all(|(a,b)| a.at==b.at && a.text==b.text)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::{io::Write,time::Duration};
    const HASH: &str = "11111111111111111111111111111111";

    #[test]
    fn apple_matches_local_ttml_length_and_preserves_real_word_timing() {
        let bytes = serde_json::to_vec(&serde_json::json!({"status":"success","lyricsId":"123","ttml":r#"<tt xmlns="http://www.w3.org/ns/ttml"><body dur="2:00.5"><div><p begin="2s" end="4s"><span begin="2s" end="3s">晨</span><span begin="3s" end="4s">光</span></p></div></body></tt>"#})).unwrap();
        let (_, lyric)=apple_entry(&bytes,120_000).unwrap();
        assert_eq!(lyric.lines[0].text,"晨光");
        assert_eq!(lyric.lines[0].words[1].at,3000);
        assert!(apple_entry(&bytes,100_000).is_none());
        let root=std::env::temp_dir().join(format!("dotisle-apple-cache-{}",std::process::id()));
        fs::create_dir_all(&root).unwrap();
        let first=root.join("ttmlLyrics1.json"); let second=root.join("ttmlLyrics2.json");
        fs::write(&first,&bytes).unwrap();
        let t=Track::new("fixture","Apple fixture","Artist","Album","AppleMusic",Duration::from_secs(120));
        let now=file_time(SystemTime::now()).unwrap();
        let c=AtomicBool::new(false);
        assert!(apple(std::slice::from_ref(&root),&t,now,now,&c).is_some());
        assert!(apple(std::slice::from_ref(&root),&t,now-20_000,now,&c).is_none());
        let mut other:serde_json::Value=serde_json::from_slice(&bytes).unwrap();other["lyricsId"]=serde_json::json!("222");
        fs::write(&second,serde_json::to_vec(&other).unwrap()).unwrap();
        assert!(apple(std::slice::from_ref(&root),&t,now,now,&c).is_none());
        fs::remove_file(first).unwrap();fs::remove_file(second).unwrap();let _=fs::remove_dir(root);
    }

    #[test]
    fn kugou_accepts_valid_hash_and_rejects_ambiguous_metadata_matches() {
        let root=std::env::temp_dir().join(format!("dotisle-kugou-cache-{}",std::process::id()));
        fs::create_dir_all(&root).unwrap();
        let write=|file:&Path, word:&str| {
            let mut out=flate2::write::ZlibEncoder::new(Vec::new(),flate2::Compression::fast());
            out.write_all(format!("[total:120000]\n[2500,2000]<0,1000,0>{word}<1000,1000,0>光").as_bytes()).unwrap();
            let key=b"@Gaw^2tGQ61-\xce\xd2ni";
            let data=b"krc1".iter().copied().chain(out.finish().unwrap().into_iter().enumerate().map(|(i,b)|b^key[i%16])).collect::<Vec<_>>();
            fs::write(file,data).unwrap();
        };
        let a=root.join(format!("Artist - Song-{HASH}-2-AB.krc"));
        let b=root.join("Artist - Song-22222222222222222222222222222222-2-CD.krc");
        write(&a,"晨");
        let mut t=Track::new("id","Song","Artist","","Kugou",Duration::from_secs(120));
        let c=AtomicBool::new(false);
        assert_eq!(kugou(&root,&t,&c).unwrap().content.lines[0].words[1].at,3500);
        write(&b,"暮");
        assert!(kugou(&root,&t,&c).is_none());
        t.song_id=Some(HASH.into());t.title="Tagged differently".into();
        assert_eq!(kugou(&root,&t,&c).unwrap().content.lines[0].text,"晨光");
        fs::remove_file(a).unwrap();fs::remove_file(b).unwrap();let _=fs::remove_dir(root);
        let wide="[Lyrics]\r\nLyricPath=\"D:\\Tracks\\Lyric\"\r\n".encode_utf16().flat_map(u16::to_le_bytes).collect::<Vec<_>>();
        assert_eq!(kugou_root(&wide).unwrap(),PathBuf::from(r"D:\Tracks\Lyric"));
        assert!(!local_drive(Path::new(r"\\server\share\lyrics")));
    }
}
