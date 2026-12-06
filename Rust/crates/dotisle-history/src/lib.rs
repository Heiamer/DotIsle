use serde_json::{json, Value};
use std::{
    cell::{Cell, RefCell},
    collections::BTreeMap,
    path::PathBuf,
};

mod engine;
mod todos;

thread_local! {
    static STORES: RefCell<BTreeMap<u64, engine::Store>> = RefCell::new(BTreeMap::new());
    static NEXT: Cell<u64> = const { Cell::new(1) };
}

fn strarg<'a>(args: &'a Value, key: &str) -> Result<&'a str, String> {
    args[key].as_str().ok_or_else(|| format!("missing {key}"))
}

fn with_store(
    args: &mut Value,
    operation: impl FnOnce(&mut engine::Store, &Value) -> Result<Value, String>,
) -> Result<Value, String> {
    STORES.with(|stores| {
        let mut stores = stores.borrow_mut();
        let handle = args["handle"].as_u64().ok_or("handle")?;
        let store = stores.get_mut(&handle).ok_or("module session missing")?;
        if !args["items"].is_null() {
            store.items = serde_json::from_value(args["items"].take()).map_err(|e| e.to_string())?;
        }
        let result = operation(store, args)?;
        let mut response = json!({
            "items": store.items,
            "error": store.error,
            "result": null,
            "operationError": null,
        });
        response["result"] = result;
        Ok(response)
    })
}

fn dispatch(mut request: Value) -> Result<Value, String> {
    let method = request.get_mut("method").map(Value::take).unwrap_or_default();
    let method = method.as_str().ok_or("method")?;
    let args = &mut request["args"];
    match method {
        "store.new" => {
            let store = engine::Store::new(PathBuf::from(strarg(args, "path")?));
            let handle = NEXT.with(|next| {
                let handle = next.get();
                next.set(handle + 1);
                handle
            });
            let response = json!({"handle": handle, "items": store.items, "error": store.error});
            STORES.with(|stores| stores.borrow_mut().insert(handle, store));
            Ok(response)
        }
        "store.drop" => {
            STORES.with(|stores| stores.borrow_mut().remove(&args["handle"].as_u64().unwrap_or(0)));
            Ok(Value::Null)
        }
        "store.list" => with_store(args, |store, _| Ok(store.list())),
        "store.record" => with_store(args, |store, args| {
            store.record(
                strarg(args, "kind")?,
                strarg(args, "app_id")?,
                strarg(args, "app_name")?,
                strarg(args, "title")?,
                strarg(args, "body")?,
                args["todo_id"].as_str().map(str::to_owned),
                args["source_id"].as_str(),
            );
            Ok(Value::Null)
        }),
        "store.prune" => with_store(args, |store, args| {
            store.prune(
                args["days"].as_u64().ok_or("days")? as u32,
                args["now"].as_i64().ok_or("now")?,
            );
            Ok(Value::Null)
        }),
        "store.clear" => with_store(args, |store, args| {
            store.clear(args["kind"].as_str());
            Ok(Value::Null)
        }),
        _ => Err(format!("unknown module method: {method}")),
    }
}

dotisle_module_api::export_service!("history", dispatch);
