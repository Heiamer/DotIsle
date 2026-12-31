# DotIsle Python SDK (6.0.3)

版本号与 DotIsle 主程序保持一致，仅使用 Python 标准库（3.9+），覆盖点屿本地 API 的全部公开功能。

```python
from dotisle import DotIsleClient, builtin_icon

client = DotIsleClient(data_dir=r"C:\DotIsle\Data")
client.push("demo.build", "构建完成", detail="8 个任务通过",
            icon=builtin_icon("check"), progress=1.0,
            link=r"C:\Projects\demo", options=["打开目录", "知道了"])
event = client.wait_action("demo.build", timeout=60)
print(event["index"], event["option"])
```

- 数据目录省略时依次查找 `DOTISLE_DATA` 与 `%APPDATA%\DotIsle\V3\api-endpoint.json`。显式设置 `portable=True` 时，最后再查找当前工作目录中的 `./Data/api-endpoint.json`。
- `push` 的 `icon` 支持 `builtin_icon(name)`、本地图片绝对路径或 `icon_from_file(path)`。
- `progress` 为 0..1；`indeterminate=True` 显示流光不确定进度条。
- `link` / `url` / `path` 使展开卡片可点击打开本地文件、文件夹或链接。
- `options`（1–4 项）在展开卡片底部显示按钮；点击结果记录在 `state()["apiDisplayActions"]`，`wait_action()` 会轮询等待。

## 功能覆盖

`COMMANDS` 常量与 `public_commands()` 列出全部公开命令（与 `capabilities.commands` 同步）；每个命令都有对应方法，`command(name, value)` 可直接调用任意公开命令。

| 分组 | 方法 |
| --- | --- |
| 通用 | `capabilities()` `status()` `state()` `command()` `public_commands()` `wait_state()` |
| 展示条目 | `push()` `push_message()` `remove()` `wait_action()` |
| 灵动岛 | `expand()` `collapse()` `toggle_visibility()` `set_island_state()` `select_component()` `cycle_component()` `dismiss_notice()` `preview_island()` `update_persistent()` `gesture_practice()` `identify_monitors()` |
| 媒体 | `media()` `media_toggle()` `media_next()` `media_previous()` `media_seek()` `favorite()` `netease_enable_silent()` `preview_playback_progress()` |
| 计时 / 专注 | `timer_create()` `timer_action()` `timer_workflow_edit()` `workflow_template_save()` `workflow_template_delete()` `focus_resume()` `focus_resume_dismiss()` |
| 待办 / 快速提醒 | `todos()` `todo_save()` `todo_restore()` `todo_complete()` `todo_delete()` `todo_snooze()` `quick_reminder_preview()` `quick_reminder_commit()` |
| 通知 / 提示 / 音效 | `toggle_notifications()` `notification_preview()` `notification_source_icon()` `history_clear()` `history_open()` `sound_preview()` `device_sound_preview()` `device_preview()` `osd_preview()` `sound_select()` `reset_builtin_sounds()` `app_rule_save()` `app_rule_action()` `app_rule_clear_usage()` `foreground_info()` |
| 系统 | `toggle_mic_mute()` `widget_volume()` `weather_set_city()` `weather_locate()` `weather_refresh()` `collect_logs()` `synchronize()` `clear_error()` `usb_list()` `usb_eject()` `usb_open()` `system_toggle_status()` `system_toggle()` |
| 设置 | `open_settings()` `open_focus_settings()` `update_setting()` `reset_motion()` `reset_appearance()` `reset_settings_colors()` `toggle_autostart()` `hotkey_status()` `hotkey_update()` `hotkey_reset()` |
| 扩展 / 插件 | `extension_set_enabled()` `reminder_plugin_configure()` `hydration_record()` `ai_quota_configure()` `ai_quota_refresh()` `ai_quota_source_add()` `ai_quota_source_remove()` `ai_quota_source_trigger()` `plugin_install()` `plugin_enable()` `plugin_remove()` `plugin_action_invoke()` |
| 组件 | `widget_add()` `widget_update()` `widget_remove()` `widget_launch()` `widget_peek_toggle()` `overview_widget_set()` `overview_widget_remove()` |
| 更新 | `update_channel()` `update_source()` `update_check()` `update_download()` `update_cancel()` `update_review()` `update_install()` |

```python
client.media_next()
timer = client.timer_create(mode="countdown", name="构建计时", duration=300, start_paused=True)
client.todo_save("同步构建结果", date="2026-12-18", time="09:30")
client.update_setting("SettingsTheme", "Dark")
client.weather_set_city("上海")
client.update_channel("stable")
```

运行测试：

```powershell
$env:PYTHONPATH = "sdk/python"; python -m unittest discover -s sdk/python/tests -v
```
