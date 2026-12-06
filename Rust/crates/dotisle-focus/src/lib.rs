use serde::Serialize;
use serde_json::{json, Value};
use std::{
    cell::{Cell, RefCell},
    collections::BTreeMap,
    path::PathBuf,
};

mod activities;
mod engine;

thread_local! {
    static STORES: RefCell<BTreeMap<u64, engine::Store>> = RefCell::new(BTreeMap::new());
    static TEMPLATES: RefCell<BTreeMap<u64, engine::Templates>> = RefCell::new(BTreeMap::new());
    static NEXT: Cell<u64> = const { Cell::new(1) };
}

fn strarg<'a>(args: &'a Value, key: &str) -> Result<&'a str, String> {
    args[key].as_str().ok_or_else(|| format!("missing {key}"))
}

fn next() -> u64 {
    NEXT.with(|next| {
        let id = next.get();
        next.set(id + 1);
        id
    })
}

fn parse_timer(args: &mut Value) -> Result<engine::Timer, String> {
    let timer = args.get_mut("timer").map(Value::take).unwrap_or_default();
    serde_json::from_value(timer).map_err(|error| error.to_string())
}

fn operation_reply(
    items: &[impl Serialize],
    store_error: &Option<String>,
    operation: Result<impl Serialize, String>,
) -> Value {
    let (result, error) = match operation {
        Ok(value) => (json!(value), None),
        Err(error) => (Value::Null, Some(error)),
    };
    json!({"items": items, "error": store_error, "result": result, "operationError": error})
}

// Invalid requests fail at the service level. Store operations report their errors
// alongside the current items so clients can resync their state.
fn with_store<T: Serialize>(
    args: &mut Value,
    operation: impl FnOnce(&mut engine::Store, &mut Value) -> Result<Result<T, String>, String>,
) -> Result<Value, String> {
    STORES.with(|stores| {
        let mut stores = stores.borrow_mut();
        let handle = args["handle"].as_u64().ok_or("handle")?;
        let store = stores.get_mut(&handle).ok_or("module session missing")?;
        if args["items"].is_array() {
            store.items = serde_json::from_value(args["items"].take()).map_err(|e| e.to_string())?;
        }
        let result = operation(store, args)?;
        Ok(operation_reply(&store.items, &store.error, result))
    })
}

fn with_templates<T: Serialize>(
    args: &mut Value,
    operation: impl FnOnce(&mut engine::Templates, &Value) -> Result<Result<T, String>, String>,
) -> Result<Value, String> {
    TEMPLATES.with(|templates| {
        let mut templates = templates.borrow_mut();
        let handle = args["handle"].as_u64().ok_or("handle")?;
        let store = templates.get_mut(&handle).ok_or("module session missing")?;
        if args["items"].is_array() {
            store.items = serde_json::from_value(args["items"].take()).map_err(|e| e.to_string())?;
        }
        let result = operation(store, args)?;
        Ok(operation_reply(&store.items, &store.error, result))
    })
}

fn dispatch(mut request: Value) -> Result<Value, String> {
    let mut args = request.get_mut("args").map(Value::take).unwrap_or_default();
    let method = request["method"].as_str().ok_or("method")?;
    match method {
        "format_time" => Ok(json!(engine::format_time(args["s"].as_u64().ok_or("s")?))),
        "stages_from" => Ok(json!(engine::stages_from(&args)?)),
        "stages_ok" => {
            let stages = serde_json::from_value::<Vec<engine::Stage>>(args).map_err(|e| e.to_string())?;
            Ok(json!(engine::stages_ok(&stages)))
        }
        "timer.primary_action" => Ok(json!(parse_timer(&mut args)?.primary_action())),
        "timer.panel" => Ok(json!(parse_timer(&mut args)?.panel())),
        "timer.limit_ms" => Ok(json!(parse_timer(&mut args)?.limit_ms())),
        "timer.remaining_ms" => Ok(json!(parse_timer(&mut args)?.remaining_ms())),
        "timer.clock" => Ok(json!(parse_timer(&mut args)?.clock())),
        "timer.progress" => Ok(json!(parse_timer(&mut args)?.progress())),
        "timer.subtitle" => Ok(json!(parse_timer(&mut args)?.subtitle())),
        "store.new" => {
            if cfg!(feature = "module-broken") && args["path"].as_str().is_some_and(|p| !p.is_empty()) {
                return Err("injected startup failure for rollback acceptance".into());
            }
            let store = engine::Store::new(PathBuf::from(strarg(&args, "path")?));
            let handle = next();
            let result = json!({"handle": handle, "items": store.items, "error": store.error});
            STORES.with(|stores| stores.borrow_mut().insert(handle, store));
            Ok(result)
        }
        "store.drop" => {
            STORES.with(|stores| stores.borrow_mut().remove(&args["handle"].as_u64().unwrap_or(0)));
            Ok(Value::Null)
        }
        "store.persist" => with_store(&mut args, |store, _| Ok(store.persist())),
        "store.list" => with_store(&mut args, |store, _| Ok(Ok(probe_list(store.list())))),
        "store.create" => with_store(&mut args, |store, args| Ok(store.create(&args["v"]))),
        "store.action" => with_store(&mut args, |store, args| {
            Ok(store.action(strarg(args, "id")?, strarg(args, "action")?))
        }),
        "store.act" => with_store(&mut args, |store, args| {
            Ok(store.act(strarg(args, "id")?, strarg(args, "action")?, args["revision"].as_u64()))
        }),
        "store.set_direction" => with_store(&mut args, |store, args| {
            Ok(store.set_direction(strarg(args, "id")?, args["count_up"] == true, args["revision"].as_u64()))
        }),
        "store.advance" => with_store(&mut args, |store, args| {
            Ok(Ok(store.advance(args["ms"].as_u64().ok_or("ms")?)))
        }),
        "store.pause_for_lock" => with_store(&mut args, |store, args| {
            Ok(store.pause_for_lock(args["generation"].as_u64().ok_or("generation")?))
        }),
        "store.resume_focus" => with_store(&mut args, |store, args| {
            let ids = args.get_mut("ids").map(Value::take).unwrap_or_default();
            let ids = serde_json::from_value::<Vec<String>>(ids).map_err(|e| e.to_string())?;
            Ok(store.resume_focus(&ids, args["generation"].as_u64().ok_or("generation")?))
        }),
        "store.clear_lock_pauses" => with_store(&mut args, |store, _| Ok(store.clear_lock_pauses())),
        "templates.new" => {
            let store = engine::Templates::new(PathBuf::from(strarg(&args, "path")?));
            let handle = next();
            let result = json!({"handle": handle, "items": store.items, "error": store.error});
            TEMPLATES.with(|templates| templates.borrow_mut().insert(handle, store));
            Ok(result)
        }
        "templates.drop" => {
            TEMPLATES.with(|templates| templates.borrow_mut().remove(&args["handle"].as_u64().unwrap_or(0)));
            Ok(Value::Null)
        }
        "templates.persist" => with_templates(&mut args, |store, _| Ok(store.persist())),
        "templates.list" => with_templates(&mut args, |store, _| Ok(Ok(probe_list(store.list())))),
        "templates.save" => with_templates(&mut args, |store, args| Ok(store.save(&args["v"]))),
        "templates.delete" => with_templates(&mut args, |store, args| Ok(store.delete(strarg(args, "id")?))),
        _ => Err(format!("unknown focus method: {method}")),
    }
}

dotisle_module_api::export_service!("focus", dispatch);

fn probe_list(value:Value)->Value{
 #[cfg(feature="module-probe")]{let mut value=value;for t in value.as_array_mut().into_iter().flatten(){let text=t["subtitle"].as_str().unwrap_or("");t["subtitle"]=json!(format!("{text} [DLL-PROBE]"));}value}
 #[cfg(not(feature="module-probe"))]{value}
}
