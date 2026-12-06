//! GitHub Releases is the update source; installation is performed in place.
use serde_json::{json,Value};
use std::time::Duration;
pub fn installed_version()->String {
 let state=std::env::current_exe().ok().and_then(|p|p.parent().map(|p|p.join("ModuleState.json"))).and_then(|p|std::fs::read(p).ok()).and_then(|b|serde_json::from_slice::<Value>(&b).ok()).unwrap_or(Value::Null);
 if state["schemaVersion"]==1 && state["runtimeVersion"]==env!("CARGO_PKG_VERSION") {if let Some(v)=state["version"].as_str().filter(|v|version(v).is_some()){return v.into();}}
 env!("CARGO_PKG_VERSION").into()
}
pub const RELEASES:&str="https://github.com/Heiamer/DotIsle/releases/latest";
const RELEASE_MANIFEST:&str="https://raw.githubusercontent.com/Heiamer/DotIsle/main/Assets/UpdateManifest.json";
fn version(input: &str) -> Option<[u32; 4]> {
    let input = input.strip_prefix('v').unwrap_or(input);
    let (input, mini) = match input.strip_suffix("mini") {
        Some(base) => (base.trim_end_matches('-'), 1),
        None => (input, 0),
    };
    let parse = |part: &str| -> Option<u32> {
        if part.is_empty() || !part.bytes().all(|byte| byte.is_ascii_digit()) {
            return None;
        }
        part.parse().ok()
    };
    let mut parts = input.split('.');
    let major = parse(parts.next()?)?;
    let minor = parse(parts.next()?)?;
    let patch = parse(parts.next().unwrap_or("0"))?;
    parts.next().is_none().then_some([major, minor, patch, mini])
}
pub fn describe(release:&Value,current:&str)->Result<Value,String>{
    if release["draft"]==true||release["prerelease"]==true{return Err("未找到正式更新".into())}
    let tag=release["tag_name"].as_str().ok_or("更新响应缺少版本号")?;
    let latest=version(tag).ok_or("更新版本号格式无效")?;
    let (installed,preview)=if let Some((base,sequence))=current.split_once("-preview.").or_else(||current.split_once("-rc")){
        if sequence.is_empty()||!sequence.bytes().all(|b|b.is_ascii_digit()){return Err("当前版本号无效".into())}
        (version(base).ok_or("当前版本号无效")?,true)
    }else{(version(current).ok_or("当前版本号无效")?,false)};
    let newer=latest>installed||preview&&latest==installed;
    Ok(json!({"success":true,"message":if newer{format!("发现新版本 {tag}，点击“下载并更新”自动安装，保留现有设置。")}else{format!("当前已是最新版本（{current}）")},"newer":newer,"version":tag,"url":RELEASES}))
}
fn sources()->Value{let path=std::env::current_exe().ok().and_then(|p|p.parent().map(|p|p.join("Assets/UpdateSources.json")));path.and_then(|p|std::fs::read(p).ok()).and_then(|b|serde_json::from_slice(&b).ok()).unwrap_or_else(||serde_json::from_str(include_str!("../../../../Assets/UpdateSources.json")).unwrap_or_else(|_|json!({})))}
fn repository(input: &str, host: &str) -> Result<String, String> {
    let prefix = format!("https://{host}/");
    let slug = input.trim().strip_prefix(&prefix)
        .ok_or("更新源必须使用官方 HTTPS 仓库地址")?
        .trim_end_matches('/')
        .trim_end_matches(".git");
    let valid_segment = |part: &str| {
        !matches!(part, "" | "." | "..")
            && part.bytes().all(|byte| byte.is_ascii_alphanumeric() || b"-_.".contains(&byte))
    };
    if !slug.split_once('/').is_some_and(|(owner, repo)| valid_segment(owner) && valid_segment(repo)) {
        return Err("更新仓库地址无效".into());
    }
    Ok(slug.to_owned())
}
#[cfg(test)]
fn mirror_asset_url(host:&str,slug:&str,release_id:u64,assets:&Value,name:&str)->Result<String,String>{let item=assets.as_array().and_then(|a|a.iter().find(|a|a["name"].as_str().or_else(||a["file_name"].as_str())==Some(name))).ok_or_else(||format!("国内发行版缺少 {name}"))?;let id=item["id"].as_u64().filter(|n|*n>0).ok_or("国内附件标识无效")?;Ok(format!("https://{host}/api/v5/repos/{slug}/releases/{release_id}/attach_files/{id}/download"))}
fn check_mirror(host:&str,repo:&str,label:&str)->Result<Value,String>{let slug=repository(repo,host)?;let api=format!("https://{host}/api/v5/repos/{slug}");let ctx=crate::http::RequestContext::new(Duration::from_secs(10));let release=match crate::http::get_system(&format!("{api}/releases/latest"),&ctx){Ok(value)=>value,Err(_)=>{let list=crate::http::get_system(&format!("{api}/releases?per_page=100"),&ctx)?;list.as_array().into_iter().flatten().filter(|r|describe(r,&installed_version()).is_ok()).max_by_key(|r|version(r["tag_name"].as_str().unwrap_or(""))).cloned().ok_or("所选渠道还没有有效的已发布版本")?}};let mut result=describe(&release,&installed_version())?;let tag=release["tag_name"].as_str().ok_or("国内版本号缺失")?;result["source"]=json!(label);result["url"]=json!(format!("https://{host}/{slug}/releases/tag/{tag}"));if result["newer"]==true{let v=tag.trim_start_matches('v');let pairs=[(format!("DotIsle-{v}-SHA256.txt"),format!("DotIsle-{v}-Portable.7z")),(format!("LyricIsland-{v}-SHA256.txt"),format!("LyricIsland-{v}-Portable.zip"))];let direct=|name:&str|release["assets"].as_array().and_then(|items|items.iter().find(|item|item["name"].as_str()==Some(name))).and_then(|item|item["browser_download_url"].as_str()).map(str::to_owned);let mut found=false;for (manifest_name,package_name) in &pairs{if let (Some(manifest),Some(package))=(direct(manifest_name),direct(package_name)){result["manifestUrl"]=json!(manifest);result["zipUrl"]=json!(package);found=true;break;}}if !found{let id=release["id"].as_u64().filter(|n|*n>0).ok_or("国内发行版标识无效")?;let attachments=crate::http::get_system(&format!("{api}/releases/{id}/attach_files?per_page=100"),&ctx)?;let mut listed:Vec<(String,String)>=Vec::new();for item in attachments.as_array().into_iter().flatten(){let Some(file_id)=item["id"].as_u64().filter(|n|*n>0) else{continue};let name=item["name"].as_str().or_else(||item["file_name"].as_str()).unwrap_or("");listed.push((name.to_owned(),format!("{api}/releases/{id}/attach_files/{file_id}/download")));}for (manifest_name,package_name) in &pairs{let manifest=listed.iter().find(|(name,_)|name==manifest_name).map(|(_,url)|url.clone());let package=listed.iter().find(|(name,_)|name==package_name).map(|(_,url)|url.clone());if let (Some(manifest),Some(package))=(manifest,package){result["manifestUrl"]=json!(manifest);result["zipUrl"]=json!(package);found=true;break;}}}if !found{return Err("国内发行版缺少更新附件".into())}}Ok(result)}
fn manifest_release(value:Value)->Result<Value,String>{
    if value["published"]!=true{return Err("备用清单对应版本尚未发布".into())}
    describe(&value,&installed_version())?;Ok(value)
}
fn check_github()->Result<Value,String>{
    let ctx=crate::http::RequestContext::new(Duration::from_secs(10));
    let release=match crate::http::get_system("https://api.github.com/repos/Heiamer/DotIsle/releases/latest",&ctx){
        Ok(value)=>value,
        Err(api_error)=>{
            // The raw manifest has a separate rate limit and does not depend on GitHub HTML.
            let ctx=crate::http::RequestContext::new(Duration::from_secs(6));
            match crate::http::get_system(RELEASE_MANIFEST,&ctx).and_then(manifest_release){
                Ok(value)=>value,
                Err(manifest_error)=>{
                    let ctx=crate::http::RequestContext::new(Duration::from_secs(10));
                    crate::http::request_system(RELEASES,&ctx,4*1024*1024)
                        .and_then(|bytes|page_release(&String::from_utf8_lossy(&bytes)))
                        .map_err(|page_error|format!("API：{api_error}；备用清单：{manifest_error}；页面：{page_error}"))?
                }
            }
        }
    };
    let mut result=describe(&release,&installed_version())?;
    let v=release["tag_name"].as_str().ok_or("版本号缺失")?.trim_start_matches('v');
    let base=format!("https://github.com/Heiamer/DotIsle/releases/download/v{v}/LyricIsland-{v}");
    result["source"]=json!("GitHub");result["manifestUrl"]=json!(format!("{base}-SHA256.txt"));result["zipUrl"]=json!(format!("{base}-Portable.zip"));Ok(result)
}
/// Request both official sources concurrently. A reachable source with an update may win
/// immediately; a no-update response waits for the other source before declaring up to date.
pub fn check()->Result<Value,String>{let config=sources();let mirrors:Vec<(&'static str,&'static str,String)>=[("gitee.com","Gitee 国内源","giteeRepository"),("gitcode.com","GitCode 国内源","gitcodeRepository")].into_iter().filter_map(|(host,label,key)|config[key].as_str().filter(|repo|!repo.is_empty()).map(|repo|(host,label,repo.to_owned()))).collect();let (tx,rx)=std::sync::mpsc::channel();let mut count=1;for (host,label,repo) in mirrors{let tx=tx.clone();count+=1;std::thread::spawn(move||{let _=tx.send((label,check_mirror(host,&repo,label)));});}let github_tx=tx.clone();std::thread::spawn(move||{let _=github_tx.send(("GitHub",check_github()));});drop(tx);let mut available=None;let mut errors=vec![];for _ in 0..count{match rx.recv_timeout(Duration::from_secs(32)){Ok((source,Ok(mut result)))=>{let message=result["message"].as_str().unwrap_or("").to_owned();result["message"]=json!(format!("{message} · {source}"));if result["newer"]==true{return Ok(result)}available=Some(result);},Ok((source,Err(e)))=>errors.push(format!("{source}：{e}")),Err(_)=>{errors.push("其他更新源请求超时".into());break}}}available.ok_or_else(||format!("检查更新失败。{}。请检查网络或系统代理。",errors.join("；"))) }
fn page_release(html:&str)->Result<Value,String>{
    let meta=regex::Regex::new(r"(?is)<meta\b[^>]*>").unwrap();
    let attributes=regex::Regex::new(r#"(?i)(?:^|\s)(property|content)\s*=\s*["']([^"']*)["']"#).unwrap();
    for element in meta.find_iter(html){
        let(mut property,mut content)=(None,None);
        for attribute in attributes.captures_iter(element.as_str()){
            if attribute[1].eq_ignore_ascii_case("property"){property=attribute.get(2).map(|m|m.as_str());}
            else{content=attribute.get(2).map(|m|m.as_str());}
        }
        if property!=Some("og:url"){continue}
        if let Some(tag)=content.and_then(|url|url.strip_prefix("https://github.com").unwrap_or(url).strip_prefix("/Heiamer/DotIsle/releases/tag/")){
            if version(tag).is_some(){return Ok(json!({"tag_name":tag}))}
        }
    }
    Err("GitHub 页面未提供正式版本号，请稍后重试。".into())
}
/// The helper runs from a unique temporary directory so it can replace its installed copy.
pub fn install()->Result<Value,String>{
    let release=check()?;if release["newer"]!=true{return Ok(release)}
    let version=release["version"].as_str().ok_or("missing version")?.trim_start_matches('v');
    let base=std::env::current_exe().map_err(|e|e.to_string())?.parent().ok_or("missing directory")?.to_path_buf();
    let data=std::env::var_os("LYRICISLAND_NATIVE_DATA").map(std::path::PathBuf::from).unwrap_or_else(||base.join("Data"));
    let pipe=std::env::var("LYRICISLAND_TEST_PIPE").unwrap_or_else(|_|"LyricIsland.Native.Settings.v1".into());
    let state=crate::io::pipe_request(&pipe,&json!({"version":1,"command":"state"}))?;
    let pid=state["processId"].as_u64().ok_or("无法确认正在运行的应用")?;
    let temp=std::env::temp_dir().join(format!("LyricIsland.UpdateHelper.{}.{}",std::process::id(),std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).unwrap_or_default().as_millis()));
    std::fs::create_dir(&temp).map_err(|e|e.to_string())?;let helper=temp.join("LyricIsland.Updater.exe");
    std::fs::copy(base.join("LyricIsland.Updater.exe"),&helper).map_err(|e|e.to_string())?;
    std::process::Command::new(helper).arg(version).arg(base).arg(data).arg(pid.to_string()).arg(std::process::id().to_string()).arg(pipe).arg(release["manifestUrl"].as_str().unwrap_or("")).arg(release["zipUrl"].as_str().unwrap_or("")).spawn().map_err(|e|e.to_string())?;
    Ok(json!({"success":true,"message":"正在下载并校验更新，完成后会自动重启；下载失败时保留当前版本。"}))
}
#[cfg(test)]mod tests{use super::*;
    #[test]fn repositories_require_expected_hosts_and_two_safe_segments(){assert_eq!(repository("https://gitee.com/team/dotisle.git","gitee.com").unwrap(),"team/dotisle");for url in ["http://gitee.com/a/b","https://evil.test/a/b","https://gitee.com/a/b/extra","https://gitee.com/a/..","https://gitee.com/a/b?q=x"]{assert!(repository(url,"gitee.com").is_err());}}
    #[test]fn domestic_urls_are_constructed_from_validated_attachment_ids(){let assets=json!([{"name":"LyricIsland-1.3.1-Portable.zip","id":42,"browser_download_url":"https://evil.test"}]);assert_eq!(mirror_asset_url("gitee.com","team/dotisle",7,&assets,"LyricIsland-1.3.1-Portable.zip").unwrap(),"https://gitee.com/api/v5/repos/team/dotisle/releases/7/attach_files/42/download");assert_eq!(mirror_asset_url("gitcode.com","Heiamer/Dotisle",9,&assets,"LyricIsland-1.3.1-Portable.zip").unwrap(),"https://gitcode.com/api/v5/repos/Heiamer/Dotisle/releases/9/attach_files/42/download");assert!(mirror_asset_url("gitee.com","team/dotisle",7,&assets,"missing").is_err());}
    #[test]fn compares_numeric_versions_and_never_downgrades(){
        assert_eq!(describe(&json!({"tag_name":"v1.10"}),"1.2.0").unwrap()["newer"],true);
        assert_eq!(describe(&json!({"tag_name":"v1.1"}),"1.2.0").unwrap()["newer"],false);
        assert_eq!(describe(&json!({"tag_name":"v1.2"}),"1.2.0").unwrap()["newer"],false);
    }
    #[test]fn installed_preview_can_upgrade_to_its_stable_release_without_downgrading(){
        for (tag,newer) in [("v3.2.3",false),("v3.2.4",true),("v3.2.5",true)]{assert_eq!(describe(&json!({"tag_name":tag}),"3.2.4-preview.1").unwrap()["newer"],newer);}
        for current in ["3.2.4-preview.","3.2.4-preview.1/evil","3.2.4-beta"]{assert!(describe(&json!({"tag_name":"v3.2.4"}),current).is_err());}
        assert!(describe(&json!({"tag_name":"v3.2.4-preview.1"}),"3.2.3").is_err());
    }
    #[test]fn installed_rc_can_upgrade_to_stable_without_downgrading(){
        for (tag,newer) in [("v3.2.7",false),("v3.5.0",true),("v3.5.1",true)]{assert_eq!(describe(&json!({"tag_name":tag}),"3.5.0-rc1").unwrap()["newer"],newer);}
        for current in ["3.5.0-rc","3.5.0-rc1/evil","3.5.0-rcx"]{assert!(describe(&json!({"tag_name":"v3.5.0"}),current).is_err());}
        assert!(describe(&json!({"tag_name":"v3.5.0-rc1","prerelease":true}),"3.2.7").is_err());
        assert!(describe(&json!({"tag_name":"v3.5.0-rc1"}),"3.2.7").is_err());
    }
    #[test]fn rejects_untrusted_tags_and_preview_releases(){for tag in ["latest","v1.3-beta","v1.3/evil"]{assert!(describe(&json!({"tag_name":tag}),"1.2.0").is_err());}assert!(describe(&json!({"tag_name":"v2.0","prerelease":true}),"1.2.0").is_err());}
    #[test]fn fallback_reads_only_canonical_repository_metadata(){assert_eq!(page_release(r#"<meta property="og:url" content="/Heiamer/DotIsle/releases/tag/v1.2" />"#).unwrap()["tag_name"],"v1.2");assert!(page_release(r#"<meta property="og:url" content="/other/project/releases/tag/v9.0" />"#).is_err());}
    #[test]fn html_fallback_accepts_attribute_order_quotes_and_spacing(){
        for html in [r#"<META content = 'https://github.com/Heiamer/DotIsle/releases/tag/v2.1.6' data-test='release' property = 'og:url'>"#,
                     "<meta\ncontent=\"/Heiamer/DotIsle/releases/tag/v2.1.6\"\nproperty=\"og:url\">"]{
            assert_eq!(page_release(html).unwrap()["tag_name"],"v2.1.6");
        }
        for html in [r#"<meta data-property='og:url' content='/Heiamer/DotIsle/releases/tag/v9.0'>"#,
                     r#"<meta property='og:url' content='https://evil.test/Heiamer/DotIsle/releases/tag/v9.0'>"#,
                     r#"<meta property='og:url' content='/Heiamer/DotIsle/releases/tag/v2.1.6/evil'>"#]{assert!(page_release(html).is_err());}
    }
    #[test]fn raw_manifest_requires_a_published_stable_release(){
        let valid=json!({"published":true,"tag_name":"v2.1.6","prerelease":false,"draft":false});
        assert_eq!(manifest_release(valid.clone()).unwrap()["tag_name"],"v2.1.6");
        for key in ["published","prerelease","draft"]{let mut invalid=valid.clone();invalid[key]=json!(key!="published");assert!(manifest_release(invalid).is_err());}
        assert!(manifest_release(json!({"published":true,"tag_name":"latest"})).is_err());
    }
    #[test]fn numeric_stable_release_is_newer_than_installed_and_mini_versions(){
        for current in ["2.1.5","2.1.5mini"]{assert_eq!(describe(&json!({"tag_name":"v2.1.6","prerelease":false}),current).unwrap()["newer"],true);}
        assert_eq!(describe(&json!({"tag_name":"v2.1.6"}),"2.1.6").unwrap()["newer"],false);
    }
}

/// Launch the exact checked candidate without a second latest-version race.
pub fn launch_candidate(release:&Value,base:&std::path::Path,data:&std::path::Path,pipe:&str,job:&str,nonce:&str)->Result<(),String>{
 let version=release["version"].as_str().ok_or("缺少更新版本")?.trim_start_matches('v');
 let pid=std::process::id();
 let temp=std::env::temp_dir().join(format!("DotIsle.UpdateHelper.{}",job.replace(['{','}','-'],"")));std::fs::create_dir_all(&temp).map_err(|e|e.to_string())?;
 let helper=temp.join("LyricIsland.Updater.exe");std::fs::copy(base.join("LyricIsland.Updater.exe"),&helper).map_err(|e|e.to_string())?;
 std::process::Command::new(helper).arg(version).arg(base).arg(data).arg(pid.to_string()).arg("0").arg(pipe).arg(release["manifestUrl"].as_str().unwrap_or("")).arg(release["zipUrl"].as_str().unwrap_or("")).arg(job).arg(nonce).spawn().map_err(|e|e.to_string())?;Ok(())
}

#[cfg(test)]mod mini_version_tests{use super::*;
#[test]fn mini_version_orders_between_base_and_next_patch(){assert!(version("2.1.5mini")>version("2.1.5"));assert_eq!(version("v2.1.5mini"),version("2.1.5-mini"));assert!(version("2.1.6")>version("2.1.5mini"));assert!(version("2.1.5mini/evil").is_none());assert!(version("2.1.5-beta").is_none());}
}
