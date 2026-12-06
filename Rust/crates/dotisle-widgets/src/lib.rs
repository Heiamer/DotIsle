use serde_json::{json, Value};
use std::{cell::{Cell, RefCell}, collections::BTreeMap, path::{Path, PathBuf}};

#[cfg(test)]
mod activities;
mod desktop_widgets;
mod timers;
mod weather_forecast;
mod weather_http;
mod widget_config;
mod widget_data;
mod widget_metrics;
mod wireless_battery;
use dotisle_module_storage as lyric_backend;

// Shared metrics must run without allocating placement or widget data caches.
enum State {
    Data(widget_data::Hub),
    Metrics(widget_metrics::Hub),
    Placements(desktop_widgets::Store),
}

thread_local! {
    static STATES: RefCell<BTreeMap<u64, State>> = RefCell::new(BTreeMap::new());
    static NEXT: Cell<u64> = const { Cell::new(1) };
}

fn parse<T: serde::de::DeserializeOwned>(args: &mut Value, key: &str) -> Result<T, String> {
    let value = args.get_mut(key).map(Value::take).unwrap_or_default();
    serde_json::from_value(value).map_err(|e| e.to_string())
}

fn dispatch(mut request: Value) -> Result<Value, String> {
    let mut args = request.get_mut("args").map(Value::take).unwrap_or_default();
    let method = request["method"].as_str().ok_or("method")?;
    match method {
        "launch" => {
            let placements = parse::<Vec<desktop_widgets::Placement>>(&mut args, "placements")?;
            return Ok(widget_data::launch(&placements, args["id"].as_str().ok_or("id")?));
        }
        "host_running" => {
            let data = Path::new(args["data"].as_str().ok_or("data")?);
            return Ok(json!(widget_metrics::host_running(data)));
        }
        _ => {}
    }
    if method.ends_with(".new") {
        let path = PathBuf::from(args["path"].as_str().unwrap_or_default());
        let id = NEXT.with(|next| {
            let id = next.get();
            next.set(id + 1);
            id
        });
        let mut reply = json!({"handle":id,"value":{},"items":[],"error":null});
        let state = match method {
            "data.new" => {
                let hub = widget_data::Hub::new(path);
                reply["value"] = hub.value.clone();
                State::Data(hub)
            }
            "metrics.new" => State::Metrics(Default::default()),
            "placements.new" => {
                let store = desktop_widgets::Store::new(path);
                reply["items"] = json!(store.items);
                reply["error"] = json!(store.error);
                State::Placements(store)
            }
            _ => return Err("unknown widget service".into()),
        };
        STATES.with(|states| states.borrow_mut().insert(id, state));
        return Ok(reply);
    }
    let handle = args["handle"].as_u64().ok_or("handle")?;
    STATES.with(|states| {
        let mut states = states.borrow_mut();
        if method.ends_with(".drop") {
            states.remove(&handle);
            return Ok(Value::Null);
        }
        match states.get_mut(&handle).ok_or("widget session")? {
            State::Data(hub) => {
                match method {
                    "data.advance_focus" => hub.advance_focus(&parse::<Vec<timers::Timer>>(&mut args, "timers")?, parse(&mut args, "elapsed")?),
                    "data.flush" => hub.flush(),
                    "data.poll" => {
                        let placements = parse::<Vec<desktop_widgets::Placement>>(&mut args, "placements")?;
                        hub.poll(&placements, args["focusStats"] != false);
                    }
                    _ => return Err("unknown widget data method".into()),
                }
                Ok(json!({"value":hub.value}))
            }
            State::Metrics(hub) => match method {
                "metrics.refresh_wireless" => {
                    hub.refresh_wireless();
                    Ok(Value::Null)
                }
                "metrics.poll" => {
                    hub.poll();
                    Ok(json!(hub.value))
                }
                _ => Err("unknown widget metrics method".into()),
            },
            State::Placements(store) => {
                if args["items"].is_array() {
                    store.items = parse(&mut args, "items")?;
                }
                let result = match method {
                    "placements.add" => store.add(&args["value"]).map(|id| json!(id)),
                    "placements.update" => store.update(&args["value"]).map(|()| Value::Null),
                    "placements.remove" => store.remove(args["id"].as_str().ok_or("id")?).map(|()| Value::Null),
                    "placements.persist" => store.persist().map(|()| Value::Null),
                    "placements.list" => Ok(store.list()),
                    _ => Err("unknown widget placement method".into()),
                };
                let (result, error) = match result {
                    Ok(value) => (value, None),
                    Err(error) => (Value::Null, Some(error)),
                };
                Ok(json!({"items":store.items,"error":store.error,"result":result,"operationError":error}))
            }
        }
    })
}

dotisle_module_api::export_service!("widgets", dispatch);
