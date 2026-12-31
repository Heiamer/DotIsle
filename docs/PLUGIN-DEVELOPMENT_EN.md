# DotIsle Plugin Development Guide · API v1

[简体中文](PLUGIN-DEVELOPMENT.md)

DotIsle 6.0.0 supports clickable plugin cards in the expanded island, the Control Center's Focus & To-dos page (专注与待办), and Skia desktop widgets. DotIsle reads a UTF-8 `manifest.json` and an optional `state.json` from the folder you import. Start producer scripts yourself in a separate process.

## Make your first clickable card

1. Create a folder called `my-timer`. Save the JSON below as `manifest.json` inside it. If you use Notepad, choose **All files** and **UTF-8** so the file ends in `.json`.

   ```json
   {
     "apiVersion": 1,
     "id": "example.my-timer",
     "name": "My First Plugin",
     "version": "1.0.0",
     "views": {
       "overview": [
         {"kind": "text", "text": "Click below to start a DotIsle countdown."},
         {
           "kind": "button",
           "id": "start",
           "label": "Start 2 minutes",
           "action": {
             "type": "command",
             "command": "timerCreate",
             "value": {"mode": "countdown", "name": "My Plugin Timer", "duration": 120}
           }
         }
       ]
     }
   }
   ```

2. In Control Center, open **System Settings → Extension Management** and click **Import Plugin** (导入插件). Select the entire `my-timer` folder. **My First Plugin** should appear in the list with its switch on.
3. In the plugin's row, choose **放到专注页** (add to the focus page), then open **专注与待办** and scroll down. Click **Start 2 minutes**. A native timer should appear in the island and start counting down. You can also confirm the timer by finding **My Plugin Timer** on the timers page. Each click creates a new timer, which you can delete on that page.
4. To use the card in another location, copy the array under `views.overview` to `views.island` or `views.desktop`. For the island, scroll through activities over the island, select the plugin, and expand it. For the desktop, choose **放到桌面** (add to desktop) in the plugin's row.

The [first-button example](../examples/plugins/first-button) includes all three locations with Chinese labels. It is under `Examples/first-button` in the portable archive.

## Manifest and live data

| Field | Format |
| --- | --- |
| `apiVersion` | Required. Set it to `1`. |
| `id` | Required and unique. Use 1–64 lowercase ASCII letters, digits, dots, or hyphens. Dots cannot start or end the ID or appear consecutively. |
| `name`, `version` | Required. Up to 40 and 32 characters respectively. |
| `description` | Optional. Up to 180 characters. |
| `views` | Declare at least one of `island`, `overview`, and `desktop`. Each view is an ordered array of blocks. |

| Block `kind` | Fields | Standard height |
| --- | --- | --- |
| `text` | `text` or `bind` | 28 DIP |
| `metric` | `text` or `bind`, plus `label` | 56 DIP |
| `progress` | `value` or `bind`, plus `label`. Values range from 0 to 1. | 40 DIP |
| `divider` | No additional fields | 12 DIP |
| `button` | `id`, `label`, `action`, and optional bindings | 43 DIP per button row |

Each view accepts up to eight blocks and 260 DIP of standard height. Up to two buttons share one row at the bottom. Display text is clipped to one line and capped at 160 characters. Block labels are capped at 40 characters. DotIsle draws the blocks using the host's styling.

A `bind` path such as `build.progress` reads `0.75` from `{"build":{"progress":0.75}}` in `state.json`. Paths are 1–128 characters and use letters, digits, underscores, and dots. They resolve object fields. Text and metric blocks accept string, number, and boolean values and show `—` when a field is missing. An invalid progress value falls back to the manifest value, or zero if omitted.

The manifest limit is 64 KiB. The optional state file must be a JSON object up to 128 KiB. DotIsle refreshes files at most once a second. Write data to a temporary file in the same directory, then atomically replace `state.json`. The [hello producer](../examples/plugins/hello/producer.py) uses this pattern.

## Button actions

A button ID follows the plugin ID format and must be unique within its view. Its label must contain 1–24 characters after trimming. The optional `enabled` flag defaults to true. When `enabledBind` is present, its state field must also be the boolean `true`. An action object can contain up to 4,096 UTF-16 code units.

- Use `action.type: "command"` to call a built-in action. Pass arguments through `action.value`. Optional `action.valueBind` replaces the entire value with a field from `state.json`. A missing, null, or oversized value disables the button.
- Use `action.type: "event"` to hand a click to your producer. Set `action.value` to any JSON data your producer needs. DotIsle adds the event to `state.pluginActions` with `sequence`, `pluginId`, `surface`, `actionId`, and `value`.

| Built-in button command | Example value |
| --- | --- |
| `timerCreate` | `{"mode":"countdown","name":"Example","duration":120,"startPaused":true}` |
| `timerAction` | `{"id":"ACTUAL_TIMER_ID","action":"toggle"}` |
| `todoSave` | `{"title":"Review the plugin"}` |
| `todoComplete` | `{"id":"ACTUAL_TODO_ID","completed":true}` |
| `hydrationRecord` | `null` |
| `media` | `{"action":"toggle"}` or `{"action":"seek","seconds":45}`. Also supports `next` and `previous`. |
| `expand` / `collapse` | `null` |
| `islandSelect` | `"plugin:example.my-timer"` or another ID from `state.components` |

Read real timer and to-do IDs from the creation response or the current snapshot. For custom events, process the matching plugin ID in ascending sequence order and deduplicate across snapshots. DotIsle retains the latest 16 clicks and restarts this sequence when the host restarts. On first connection, record the latest sequence to skip old clicks.

To test the declared action with a script, send `{"pluginId":"example.my-timer","surface":"overview","actionId":"start"}` to `POST /api/v1/commands/pluginActionInvoke`. Check `state.timers` for the new timer. Also click the visible card to confirm mouse interaction.

## Local HTTP and WebSocket API

With DotIsle running, read `api-endpoint.json` from the active data folder. Portable copies use `Data` inside the application directory. Installed copies typically use `%APPDATA%\DotIsle\V3`. The discovery file contains `apiVersion`, `baseUrl`, `wsUrl`, and a temporary `token`. Use the exact URL from the file. Send `Authorization: Bearer <token>` with each HTTP request and WebSocket handshake. Omit the `Origin` header. Reread discovery after a restart or authentication failure. Keep the token out of manifests, source control, and logs.

| Endpoint | Purpose |
| --- | --- |
| `GET /api/v1/capabilities` | Read command groups, display constraints, and button capabilities. |
| `GET /api/v1/state` | Get the current state, including activities, timers, plugins, and clicks. |
| `GET /api/v1/status` | List temporary display entries and the selected activity. |
| `POST /api/v1/display` | Create or replace an entry with an `id`, a `title`, and optional `detail`, `ttlSeconds`, and `activate`. |
| `DELETE /api/v1/display/{id}` | Remove a temporary entry by ID. |
| `POST /api/v1/commands/{name}` | Send the command's raw JSON argument, up to 48 KiB with `Content-Type: application/json`. |
| `GET /api/v1/ws` | Subscribe to UTF-8 JSON `snapshot` and `heartbeat` messages. |

Run this in PowerShell from the portable folder to display a message, inspect it, and remove it.

```powershell
$endpoint = Get-Content .\Data\api-endpoint.json -Raw | ConvertFrom-Json
$headers = @{ Authorization = "Bearer $($endpoint.token)" }
$body = @{ id = 'example.build'; title = 'Build passed'; ttlSeconds = 15 } | ConvertTo-Json -Compress
Invoke-RestMethod "$($endpoint.baseUrl)/api/v1/display" -Method Post -Headers $headers -ContentType 'application/json' -Body $body
Invoke-RestMethod "$($endpoint.baseUrl)/api/v1/status" -Headers $headers
Invoke-RestMethod "$($endpoint.baseUrl)/api/v1/display/example.build" -Method Delete -Headers $headers
```

For commands outside the built-in button list, read `capabilities.commands` and call the command from your producer. Import with `pluginInstall` and `{"path":"C:\\Plugins\\my-timer"}`, disable with `pluginEnable` and `{"id":"example.my-timer","enabled":false}`, or unregister with `pluginRemove` and `{"id":"example.my-timer"}`. Check `success` on the response. For media commands, compare the `commandId` with `state.mediaCommand.id` and check `state.mediaCommand.state`.

The WebSocket allows up to eight connections. Each `snapshot.state` replaces the previous state. Snapshot sequence numbers can skip values. Treat the first snapshot as a fresh baseline when reconnecting. If a write returns HTTP 503, check whether it took effect before retrying. On HTTP 422, check arguments, IDs, and enabled state. On HTTP 429, back off before retrying.

## Verify and troubleshoot

- If the plugin does not appear, select the folder containing `manifest.json` and check its API version, unique ID, and JSON syntax. Up to 32 plugins can be imported.
- If a card has no button, check that its view declares it, expand the island if needed, and use a larger desktop widget if the card is clipped. If the button is disabled, inspect the boolean and argument bindings in `state.json`.
- If data stops changing, check that the producer is running and writing in the original imported folder. Removing a plugin unregisters it and leaves its files on disk. Reimport the folder after moving it.
- For a complete example, import [focus-remote](../examples/plugins/focus-remote) and run `python .\Examples\focus-remote\focus_remote.py --data .\Data` from the portable folder. Create a timer, return to the plugin card, then pause and resume it. Read timer state to verify both actions.

When asking a coding model to build a plugin, give it the target views, labels, data fields, and exact actions. Ask for complete files and steps to verify import, one real click, disabled behavior, and recovery after an invalid state file. Include the timer example and have it read `capabilities` before selecting any command outside the built-in button list.
