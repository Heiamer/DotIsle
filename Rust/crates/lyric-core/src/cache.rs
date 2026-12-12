//! Versioned, bounded lyric cache. New keys never reuse historic pipeline payloads.
use std::{collections::BTreeMap,path::PathBuf,sync::Mutex,time::{SystemTime,UNIX_EPOCH}};
pub use dotisle_module_storage::persist;
use serde::{de::DeserializeOwned,Serialize,Deserialize};
#[derive(Serialize,Deserialize)]struct Record{written:u64,value:serde_json::Value}
pub struct Cache{path:PathBuf,entries:Mutex<Option<BTreeMap<String,Record>>>}
fn now()->u64{SystemTime::now().duration_since(UNIX_EPOCH).unwrap_or_default().as_secs()}
impl Cache{
 pub fn new(path:PathBuf)->Self{Self{path,entries:Mutex::new(None)}}
 fn load(&self)->BTreeMap<String,Record>{if std::fs::metadata(&self.path).is_ok_and(|m|m.len()<=32*1024*1024){std::fs::read(&self.path).ok().and_then(|b|serde_json::from_slice(&b).ok()).unwrap_or_default()}else{BTreeMap::new()}}
 pub fn get<T:DeserializeOwned>(&self,key:&str)->Option<T>{let mut g=self.entries.lock().ok()?;let rows=g.get_or_insert_with(||self.load());let r=rows.get(key)?;if now().saturating_sub(r.written)>30*86400{return None}serde_json::from_value(r.value.clone()).ok()}
 pub fn put<T:Serialize>(&self,key:&str,value:&T){let Ok(value)=serde_json::to_value(value)else{return};let Ok(mut g)=self.entries.lock()else{return};let rows=g.get_or_insert_with(||self.load());rows.insert(key.into(),Record{written:now(),value});while rows.len()>512{if let Some(k)=rows.iter().min_by_key(|(_,v)|v.written).map(|(k,_)|k.clone()){rows.remove(&k);}}let Ok(data)=serde_json::to_vec(rows)else{return};if data.len()>32*1024*1024{return}let _=persist(&self.path,&data);}
}
#[cfg(test)]mod tests{use super::*;#[test]fn disk_cache_survives_replace_and_ignores_invalid_json(){let p=std::env::temp_dir().join(format!("dotisle-v3-cache-{}.json",std::process::id()));let c=Cache::new(p.clone());c.put("a",&vec![13,24]);c.put("a",&vec![31,42]);assert_eq!(Cache::new(p.clone()).get::<Vec<i32>>("a"),Some(vec![31,42]));std::fs::write(&p,b"broken").unwrap();assert!(Cache::new(p.clone()).get::<Vec<i32>>("a").is_none());let _=std::fs::remove_file(p);}}
