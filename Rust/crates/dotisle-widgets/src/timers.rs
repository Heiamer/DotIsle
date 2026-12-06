// Host-side focus wire adapter. Business logic lives in dotisle_focus.dll.
use serde::{Serialize,Deserialize};
use serde_json::json;
#[cfg(test)]
use {serde_json::Value, std::path::PathBuf};
#[derive(Clone, Debug, PartialEq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Stage {
    pub name: String,
    pub seconds: u64,
}
#[derive(Clone, Debug, Serialize, Deserialize, Default)]
#[serde(rename_all = "camelCase")]
pub struct Workflow {
    #[serde(default)]
    pub stages: Vec<Stage>,
    #[serde(default)]
    pub stage_index: usize,
    #[serde(default)]
    pub waiting: bool,
    #[serde(default)]
    pub template_id: Option<String>,
}
#[derive(Clone, Debug, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct Timer {
    pub id: String,
    pub name: String,
    pub mode: String,
    pub duration: u64,
    pub focus: u64,
    pub rest: u64,
    pub rounds: u32,
    pub round: u32,
    pub phase: String,
    pub elapsed_ms: u64,
    pub running: bool,
    pub finished: bool,
    #[serde(default)]
    pub todo_id: Option<String>,
    #[serde(default)]
    pub workflow: Option<Workflow>,
    #[serde(default)]
    pub pause_reason: Option<String>,
    #[serde(default)]
    pub revision: u64,
    #[serde(default)]
    pub laps: Vec<u64>,
    #[serde(default)]
    pub count_up: bool,
}

impl Timer {
    pub fn remaining_ms(&self) -> u64 {
        dotisle_module_api::call("focus", "timer.remaining_ms", json!({"timer": self}))
            .and_then(|value| serde_json::from_value(value).map_err(|error| error.to_string()))
            .unwrap_or_default()
    }
}

#[cfg(test)]
pub struct Store{session:dotisle_module_api::Session,pub items:Vec<Timer>,pub error:Option<String>}
#[cfg(test)]
impl Store{pub fn new(path:PathBuf)->Self{let (session,reply)=dotisle_module_api::Session::new("focus","store",json!({"path":path}));let mut this=Self{session,items:vec![],error:None};match reply{Ok(v)=>this.sync(&v),Err(e)=>this.error=Some(e)};this}
fn sync(&mut self,v:&Value){if let Ok(items)=serde_json::from_value(v["items"].clone()){self.items=items;}self.error=v["error"].as_str().map(str::to_owned);}
fn invoke(&mut self,method:&str,mut args:Value)->Result<Value,String>{args["items"]=json!(self.items);let reply=self.session.invoke(method,args)?;self.sync(&reply);if let Some(e)=reply["operationError"].as_str(){return Err(e.into());}Ok(reply["result"].clone())}
pub fn create(&mut self,v:&Value)->Result<String,String>{let value=self.invoke("create",json!({"v":v}));value.and_then(|v|serde_json::from_value(v).map_err(|e|e.to_string()))}
}
