use serde_json::{json,Value};use std::sync::Arc;
#[derive(Clone,Debug,Default,serde::Serialize,serde::Deserialize)]
pub struct Notice {pub app_id:String,pub app_name:String,pub title:String,pub body:String,pub icon:Option<Vec<u8>>,#[serde(default,skip_serializing_if="Option::is_none")]pub source_id:Option<String>}
#[derive(Clone,Default,serde::Serialize,serde::Deserialize)]
pub struct Policy {pub enabled:bool,pub paused:bool,pub whitelist_enabled:bool,pub allowed:Vec<String>,pub blacklist_enabled:bool,#[serde(default)]pub message_apps:Vec<String>,pub blocked:Vec<String>}
#[derive(serde::Serialize,serde::Deserialize)]pub struct MessageHint {pub app_id:String,pub app_name:String,#[serde(default)]pub icon:Option<Vec<u8>>,#[serde(default)]pub source_id:Option<String>}
#[derive(serde::Serialize,serde::Deserialize)]pub enum Event { Notice(Notice), MessageHint(MessageHint), State(Value) }
fn request<T:serde::de::DeserializeOwned>(method:&str,args:Value)->Result<T,String>{serde_json::from_value(dotisle_module_api::call("notifications",method,args)?).map_err(|e|e.to_string())}
impl Notice {
    pub fn example(base: &std::path::Path) -> Self {
        request("example", json!({"base":base})).unwrap_or_default()
    }

    pub fn icon_source(&self) -> &str {
        self.source_id.as_deref().unwrap_or(&self.app_id)
    }

    // The legacy payload can contain a sender avatar. Modern notices carry a
    // separate source identity, and their icon comes from that identity.
    pub fn fallback_icon(&self) -> Option<&[u8]> {
        if self.source_id.is_some() { None } else { self.icon.as_deref() }
    }
}
impl Policy {
pub fn from_settings(v:&Value)->Self{request("policy",v.clone()).unwrap_or_default()}
pub fn permits(&self,id:&str,name:&str)->bool{request("permits",json!({"policy":self,"id":id,"name":name})).unwrap_or(false)}
pub fn should_show(&self)->bool{request("should_show",json!(self)).unwrap_or(false)}
}
pub struct EventQueue(Arc<dotisle_module_api::Session>);
impl EventQueue {pub fn try_iter(&self)->std::vec::IntoIter<Event>{self.0.invoke("poll",json!({})).ok().and_then(|v|serde_json::from_value::<Vec<Event>>(v).ok()).unwrap_or_default().into_iter()}}
pub struct Listener{pub events:EventQueue,session:Arc<dotisle_module_api::Session>}
impl Listener{pub fn new(policy:Policy)->Self{let(session,_)=dotisle_module_api::Session::new("notifications","listener",json!(policy));let session=Arc::new(session);Self{events:EventQueue(session.clone()),session}}pub fn configure(&self,policy:Policy){let _=self.session.invoke("configure",json!({"policy":policy}));}}
pub fn diagnostics()->Value{request("diagnostics",json!({})).unwrap_or_else(|e|json!({"error":e}))}
