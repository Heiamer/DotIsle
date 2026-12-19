#include "extensions.h"
#include <fstream>
#include <cwctype>

namespace island {
namespace {
constexpr unsigned maxPlugins = 32, maxDisplays = 16;

bool builtinIcon(View name) {
    static constexpr std::wstring_view names[]{
        L"check",    L"success", L"info",    L"warning", L"error",   L"fail",     L"download", L"upload",
        L"music",    L"bell",    L"star",    L"heart",   L"folder",  L"file",     L"link",     L"play",
        L"pause",    L"stop",    L"refresh", L"sync",    L"loading", L"settings", L"weather",  L"battery",
        L"calendar", L"lock",    L"mail",    L"chat",    L"rocket",  L"code",     L"timer",    L"home"};
    return std::ranges::find(names, name) != std::end(names);
}

bool iconSpecValid(const Text& icon) {
    if (icon.empty()) return true;
    if (icon.size() > 44000) return false;
    if (icon.starts_with(L"data:image/")) {
        auto comma = icon.find(L',');
        if (comma == Text::npos) return false;
        auto header = View(icon).substr(5, comma - 5);
        if (!header.starts_with(L"image/") || !header.ends_with(L";base64") || header.size() <= 13) return false;
        auto mime = header.substr(6, header.size() - 13);
        if (mime != L"png" && mime != L"jpeg" && mime != L"jpg" && mime != L"bmp" && mime != L"gif" && mime != L"ico" &&
            mime != L"x-icon")
            return false;
        auto payload = View(icon).substr(comma + 1);
        if (payload.empty() || payload.size() > 40000) return false;
        return std::ranges::all_of(payload, [](wchar_t ch) {
            return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9') ||
                   ch == L'+' || ch == L'/' || ch == L'=' || ch == L'\r' || ch == L'\n';
        });
    }
    if (icon.starts_with(L"builtin:")) return builtinIcon(View(icon).substr(8));
    if (builtinIcon(icon)) return true;
    // 本地图片文件路径（绝对路径，限定常见位图扩展名且文件必须存在）
    if (icon.size() < 3 || icon[1] != L':' || (icon[2] != L'\\' && icon[2] != L'/') || icon.find(L'\0') != Text::npos)
        return false;
    auto ext = Path(icon).extension().wstring();
    std::ranges::transform(ext, ext.begin(), [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    if (ext != L".png" && ext != L".jpg" && ext != L".jpeg" && ext != L".bmp" && ext != L".gif" && ext != L".ico")
        return false;
    std::error_code ec;
    return std::filesystem::is_regular_file(Path(icon), ec);
}

bool linkSpecValid(const Text& link) {
    if (link.empty()) return true;
    if (link.size() > 2048 || std::ranges::any_of(link, [](wchar_t ch) { return ch < 0x20; })) return false;
    Text lower = link;
    std::ranges::transform(lower, lower.begin(), [](wchar_t ch) { return static_cast<wchar_t>(std::towlower(ch)); });
    if (lower.starts_with(L"https://") || lower.starts_with(L"http://") || lower.starts_with(L"mailto:")) return true;
    return link.size() >= 3 && link[1] == L':' && (link[2] == L'\\' || link[2] == L'/');
}

bool identifier(View text) {
    return !text.empty() && text.size() <= 64 && text.front() != L'.' && text.back() != L'.' &&
           text.find(L"..") == View::npos &&
           text.find_first_not_of(L"abcdefghijklmnopqrstuvwxyz0123456789.-") == View::npos;
}

Extensions::FileStamp statFile(const Path& path) {
    std::error_code ec;
    auto status = std::filesystem::status(path, ec);
    if (ec || !std::filesystem::is_regular_file(status)) return {};
    auto wt = std::filesystem::last_write_time(path, ec);
    if (ec) return {};
    auto sz = std::filesystem::file_size(path, ec);
    if (ec) return {};
    return {true, wt, sz};
}

Object readObject(const Path& path, size_t limit, bool optional = false) {
    std::ifstream input(path, std::ios::binary);
    if (!input && optional && !std::filesystem::exists(path)) return {};
    require(static_cast<bool>(input), L"无法读取插件文件");
    std::string bytes(limit + 1, '\0');
    input.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    require(!input.bad() && static_cast<size_t>(input.gcount()) <= limit, L"插件文件过大或读取失败");
    bytes.resize(static_cast<size_t>(input.gcount()));
    if (bytes.starts_with("\xEF\xBB\xBF")) bytes.erase(0, 3);
    return Object::Parse(winrt::to_hstring(bytes));
}

bool bindingValid(View path) {
    return !path.empty() && path.size() <= 128 && path.front() != L'.' && path.back() != L'.' &&
           path.find(L"..") == View::npos &&
           path.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.") == View::npos;
}

IJsonValue boundValue(const Object& state, View path) {
    IJsonValue value = state;
    while (!path.empty()) {
        if (!value || value.ValueType() != JsonValueType::Object) return nullptr;
        auto dot = path.find(L'.');
        auto parent = value.GetObject();
        // WinRT requires a null-terminated string, even when the key is a path segment.
        Text key(path.substr(0, dot));
        value = parent.HasKey(key) ? parent.Lookup(key) : IJsonValue{nullptr};
        if (dot == View::npos) break;
        path.remove_prefix(dot + 1);
    }
    return value;
}

Text shortText(Text text, size_t maxUnits) {
    std::erase_if(text, [](wchar_t ch) { return iswcntrl(ch) != 0; });
    if (text.size() > maxUnits) {
        text.resize(maxUnits);
        if (text.back() >= 0xd800 && text.back() <= 0xdbff) text.pop_back();
    }
    return text;
}

Object resolveViews(const Object& manifest, const Object& state) {
    auto surfaces = manifest.GetNamedObject(L"views");
    Object result;
    unsigned total = 0;
    for (auto pair : surfaces) {
        auto surface = pair.Key();
        require(surface == L"island" || surface == L"overview" || surface == L"desktop", L"未知插件展示位置");
        auto source = pair.Value().GetArray();
        require(source.Size() <= 8, L"每个展示位置最多 8 块积木");
        unsigned height = 0, buttons = 0;
        std::vector<Text> buttonIDs;
        Array blocks;
        for (auto item : source) {
            auto block = item.GetObject();
            auto kind = field(block, L"kind");
            Object resolved;
            resolved.SetNamedValue(L"kind", str(kind));
            if (kind == L"button") {
                auto id = field(block, L"id"), label = clean(field(block, L"label"), 24);
                require(++buttons <= 2 && identifier(id) && !label.empty() &&
                            std::ranges::find(buttonIDs, id) == buttonIDs.end(),
                        L"按钮需要唯一 ID 和标签，每个视图最多两个按钮");
                buttonIDs.push_back(id);
                if (buttons == 1) height += 43;
                bool enabled = block.GetNamedBoolean(L"enabled", true);
                if (block.HasKey(L"enabledBind")) {
                    auto binding = field(block, L"enabledBind");
                    require(bindingValid(binding), L"按钮启用条件路径无效");
                    auto bound = boundValue(state, binding);
                    enabled = enabled && bound && bound.ValueType() == JsonValueType::Boolean && bound.GetBoolean();
                }
                auto action = block.GetNamedObject(L"action");
                auto type = field(action, L"type"), command = field(action, L"command");
                IJsonValue value = action.HasKey(L"value") ? action.Lookup(L"value") : IJsonValue{nullptr};
                if (!value) value = nil();
                require(action.Stringify().size() <= 4096, L"按钮动作参数过长");
                require(type == L"event" ||
                            (type == L"command" &&
                             (command == L"timerCreate" || command == L"timerAction" || command == L"todoComplete" ||
                              command == L"todoSave" || command == L"hydrationRecord" || command == L"media" ||
                              command == L"expand" || command == L"collapse" || command == L"islandSelect")),
                        L"不支持此按钮动作");
                auto stored = Object::Parse(action.Stringify());
                if (action.HasKey(L"valueBind")) {
                    auto binding = field(action, L"valueBind");
                    require(type == L"command" && bindingValid(binding), L"按钮参数绑定路径无效");
                    value = boundValue(state, binding);
                    if (!value || value.ValueType() == JsonValueType::Null || value.Stringify().size() > 4096) {
                        enabled = false;
                        value = nil();
                    }
                }
                stored.SetNamedValue(L"value", value);
                resolved.SetNamedValue(L"id", str(id));
                resolved.SetNamedValue(L"label", str(label));
                resolved.SetNamedValue(L"enabled", flag(enabled));
                resolved.SetNamedValue(L"action", stored);
            } else if (kind == L"divider") {
                height += 12;
            } else {
                auto binding = field(block, L"bind");
                require(!block.HasKey(L"bind") || bindingValid(binding), L"积木绑定路径无效");
                auto data = boundValue(state, binding);
                auto label = clean(field(block, L"label"), 40);
                if (kind == L"progress") {
                    height += 40;
                    double progress = data && data.ValueType() == JsonValueType::Number
                                          ? data.GetNumber()
                                          : block.GetNamedNumber(L"value", 0);
                    resolved.SetNamedValue(L"value", num(std::clamp(progress, 0., 1.)));
                } else {
                    require(kind == L"metric" || kind == L"text", L"未知插件积木类型");
                    height += kind == L"metric" ? 56 : 28;
                    auto message = clean(field(block, L"text"), 160);
                    if (!binding.empty()) {
                        message = L"—";
                        if (data && data.ValueType() == JsonValueType::String)
                            message = shortText(Text(data.GetString()), 160);
                        else if (data && (data.ValueType() == JsonValueType::Boolean ||
                                          data.ValueType() == JsonValueType::Number))
                            message = data.Stringify();
                    }
                    resolved.SetNamedValue(L"text", str(message));
                }
                resolved.SetNamedValue(L"label", str(label));
            }
            blocks.Append(resolved);
        }
        require(height <= 260, L"插件展示高度超过 260 DIP");
        total += blocks.Size();
        result.SetNamedValue(surface, blocks);
    }
    require(total != 0, L"请至少定义一块展示积木");
    return result;
}

Text pathInput(const Object& value) {
    auto raw = field(value, L"path");
    // Accept local drive paths, including long paths represented through fs::path.
    require(raw.size() >= 3 && raw.size() < 32767 && raw[1] == L':' && (raw[2] == L'\\' || raw[2] == L'/') &&
                raw.find(L'\0') == Text::npos,
            L"请选择本地插件文件夹");
    wchar_t root[] = {raw[0], L':', L'\\', 0};
    require(GetDriveTypeW(root) == DRIVE_FIXED || GetDriveTypeW(root) == DRIVE_REMOVABLE,
            L"请选择本地驱动器上的文件夹");
    return raw;
}
} // namespace

bool Extensions::Plugin::read(bool force, uint64_t* counter) {
    auto curManifest = statFile(path / L"manifest.json");
    auto curState = statFile(path / L"state.json");
    if (!force && hasStamp && curManifest == manifestStamp && curState == stateStamp) return false;
    manifestStamp = curManifest;
    stateStamp = curState;
    hasStamp = true;
    if (counter) ++(*counter);
    auto oldName = name, oldVersion = version, oldDescription = description, oldError = error;
    auto oldViews = views.Stringify();
    try {
        auto manifest = readObject(path / L"manifest.json", 64 << 10);
        auto newID = field(manifest, L"id");
        require(identifier(newID) && (id.empty() || id == newID), L"插件 ID 无效或已改变");
        require(manifest.GetNamedNumber(L"apiVersion", 0) == 1, L"不支持此插件 API 版本");
        auto newName = clean(field(manifest, L"name"), 40);
        auto newVersion = clean(field(manifest, L"version"), 32);
        auto newDescription = clean(field(manifest, L"description"), 180);
        require(!newName.empty() && !newVersion.empty(), L"清单需要名称和版本");
        auto resolved = resolveViews(manifest, readObject(path / L"state.json", 128 << 10, true));
        id = std::move(newID);
        name = std::move(newName);
        version = std::move(newVersion);
        description = std::move(newDescription);
        views = resolved;
        error.clear();
    } catch (const wchar_t* message) {
        error = message;
    } catch (...) {
        error = L"无法读取插件清单或数据，请检查 JSON 格式";
    }
    return oldName != name || oldVersion != version || oldDescription != description || oldError != error ||
           oldViews != views.Stringify();
}

void Extensions::load(const Path& directory) {
    if (directory.empty()) return;
    registry = directory / L"extensions-v1.json";
    try {
        auto saved = readObject(registry, 256 << 10, true).GetNamedArray(L"plugins", Array{});
        require(saved.Size() <= maxPlugins, L"插件注册表条目过多");
        for (auto row : saved) {
            auto value = row.GetObject();
            Plugin plugin;
            plugin.id = field(value, L"id");
            require(identifier(plugin.id) && !plugins.contains(plugin.id), L"插件注册表 ID 无效或重复");
            plugin.path = pathInput(value);
            plugin.enabled = value.GetNamedBoolean(L"enabled");
            plugin.read(true, &fileReads);
            plugins.emplace(plugin.id, std::move(plugin));
        }
    } catch (...) {
        plugins.clear();
        registryError = L"扩展注册表读取失败，原文件已保留";
    }
    rebuildPlugins();
}

void Extensions::rebuildPlugins() {
    Array result;
    for (const auto& [id, plugin] : plugins) {
        Object row;
        row.SetNamedValue(L"id", str(id));
        row.SetNamedValue(L"name", str(plugin.name.empty() ? id : plugin.name));
        row.SetNamedValue(L"version", str(plugin.version));
        row.SetNamedValue(L"description", str(plugin.description));
        row.SetNamedValue(L"enabled", flag(plugin.enabled));
        row.SetNamedValue(L"error", str(plugin.error));
        row.SetNamedValue(L"views", plugin.error.empty() ? plugin.views : Object{});
        result.Append(row);
    }
    pluginSnapshot = result;
}

void Extensions::change(View command, const Object& value, const Object& response) {
    if (!registryError.empty()) throw registryError.c_str();
    require(!registry.empty(), L"插件数据目录不可用");
    auto candidate = plugins;
    if (command == L"pluginInstall") {
        require(candidate.size() < maxPlugins, L"最多导入 32 个插件");
        Plugin plugin;
        plugin.path = pathInput(value);
        plugin.read(true, &fileReads);
        if (!plugin.error.empty()) {
            response.SetNamedValue(L"success", flag(false));
            response.SetNamedValue(L"message", str(plugin.error));
            return;
        }
        require(!candidate.contains(plugin.id), L"已导入同 ID 的插件");
        response.SetNamedValue(L"pluginId", str(plugin.id));
        candidate.emplace(plugin.id, std::move(plugin));
    } else {
        auto found = candidate.find(field(value, L"id"));
        require(found != candidate.end(), L"插件不存在");
        if (command == L"pluginEnable") {
            found->second.enabled = value.GetNamedBoolean(L"enabled");
            if (found->second.enabled) found->second.read(true, &fileReads);
        } else
            candidate.erase(found);
    }
    Array entries;
    for (const auto& [id, plugin] : candidate) {
        Object item;
        item.SetNamedValue(L"id", str(id));
        item.SetNamedValue(L"path", str(plugin.path.native()));
        item.SetNamedValue(L"enabled", flag(plugin.enabled));
        entries.Append(item);
    }
    Object contents;
    contents.SetNamedValue(L"plugins", entries);
    require(contents.Stringify().size() < 85'000, L"插件路径总长度过大");
    saveJson(registry, contents);
    plugins = std::move(candidate);
    rebuildPlugins();
    response.SetNamedValue(L"plugins", pluginSnapshot);
}

bool Extensions::expireDisplays(ULONGLONG now) {
    bool changed = std::erase_if(items, [now](const auto& item) { return item.second.expires <= now; }) != 0;
    if (changed) rebuildDisplays(now);
    return changed;
}

bool Extensions::refresh(ULONGLONG now) {
    bool changed = expireDisplays(now);
    if (now >= nextRead) {
        nextRead = now + 1000;
        bool pluginsChanged = false;
        for (auto& [id, plugin] : plugins)
            if (plugin.enabled) pluginsChanged |= plugin.read(false, &fileReads);
        if (pluginsChanged) rebuildPlugins();
        changed |= pluginsChanged;
    }
    return changed;
}

std::vector<Extensions::PluginTarget> Extensions::enabledTargets() const {
    std::vector<PluginTarget> result;
    result.reserve(plugins.size());
    for (const auto& [id, plugin] : plugins) {
        if (!plugin.enabled) continue;
        result.push_back(PluginTarget{id, plugin.path, plugin.manifestStamp, plugin.stateStamp, plugin.hasStamp});
    }
    return result;
}

bool Extensions::pollPlugin(const PluginTarget& target, FileStamp& manifestStamp, FileStamp& stateStamp, bool& hasStamp,
                            PluginPollResult& out) {
    auto curManifest = statFile(target.path / L"manifest.json");
    auto curState = statFile(target.path / L"state.json");
    if (hasStamp && curManifest == manifestStamp && curState == stateStamp) return false;
    manifestStamp = curManifest;
    stateStamp = curState;
    hasStamp = true;

    out = PluginPollResult{};
    out.id = target.id;
    out.path = target.path;
    out.manifestStamp = curManifest;
    out.stateStamp = curState;
    try {
        auto manifest = readObject(target.path / L"manifest.json", 64 << 10);
        auto newID = field(manifest, L"id");
        require(identifier(newID) && (target.id.empty() || target.id == newID), L"插件 ID 无效或已改变");
        require(manifest.GetNamedNumber(L"apiVersion", 0) == 1, L"不支持此插件 API 版本");
        auto newName = clean(field(manifest, L"name"), 40);
        auto newVersion = clean(field(manifest, L"version"), 32);
        auto newDescription = clean(field(manifest, L"description"), 180);
        require(!newName.empty() && !newVersion.empty(), L"清单需要名称和版本");
        auto resolved = resolveViews(manifest, readObject(target.path / L"state.json", 128 << 10, true));
        out.name = std::move(newName);
        out.version = std::move(newVersion);
        out.description = std::move(newDescription);
        out.viewsJson = Text(resolved.Stringify());
    } catch (const wchar_t* message) {
        out.error = message;
    } catch (...) {
        out.error = L"无法读取插件清单或数据，请检查 JSON 格式";
    }
    return true;
}

bool Extensions::applyPollResults(const std::vector<PluginPollResult>& results) {
    bool pluginsChanged = false;
    for (const auto& res : results) {
        auto found = plugins.find(res.id);
        if (found == plugins.end() || !found->second.enabled || found->second.path != res.path) continue;
        auto& plugin = found->second;
        plugin.manifestStamp = res.manifestStamp;
        plugin.stateStamp = res.stateStamp;
        plugin.hasStamp = true;
        auto oldViews = Text(plugin.views.Stringify());
        if (res.error.empty()) {
            bool diff = plugin.name != res.name || plugin.version != res.version ||
                        plugin.description != res.description || !plugin.error.empty() || oldViews != res.viewsJson;
            if (diff) {
                plugin.name = res.name;
                plugin.version = res.version;
                plugin.description = res.description;
                plugin.error.clear();
                plugin.views = res.viewsJson.empty() ? Object{} : Object::Parse(res.viewsJson);
                pluginsChanged = true;
            }
        } else if (plugin.error != res.error) {
            plugin.error = res.error;
            pluginsChanged = true;
        }
    }
    if (pluginsChanged) rebuildPlugins();
    return pluginsChanged;
}

void Extensions::rebuildDisplays(ULONGLONG now) {
    Array result;
    for (const auto& [id, item] : items) {
        Object row;
        row.SetNamedValue(L"id", str(id));
        row.SetNamedValue(L"componentId", str(L"api:" + id));
        row.SetNamedValue(L"title", str(item.title));
        row.SetNamedValue(L"detail", str(item.detail));
        row.SetNamedValue(L"icon", str(item.icon));
        row.SetNamedValue(L"link", str(item.link));
        row.SetNamedValue(L"progress", item.progress >= 0.f ? num(static_cast<double>(item.progress)) : nil());
        row.SetNamedValue(L"indeterminate", flag(item.indeterminate));
        Array options;
        for (const auto& option : item.options)
            options.Append(str(option));
        row.SetNamedValue(L"options", options);
        row.SetNamedValue(L"expiresInMs", num(static_cast<double>(item.expires > now ? item.expires - now : 0)));
        result.Append(row);
    }
    displaySnapshot = result;
}

void Extensions::display(View command, const Object& value, const Object& response) {
    auto now = GetTickCount64();
    std::erase_if(items, [now](const auto& row) { return row.second.expires <= now; });
    if (command != L"apiDisplayStatus") {
        auto id = field(value, L"id");
        require(identifier(id), L"展示 ID 无效");
        if (command == L"apiDisplaySet") {
            auto title = clean(field(value, L"title"), 80);
            auto detail = clean(field(value, L"detail"), 160);
            auto ttl = integer(value, L"ttlSeconds", 15, 1, 3600);
            require(!title.empty(), L"展示标题不能为空");
            Display next;
            next.title = std::move(title);
            next.detail = std::move(detail);
            next.expires = now + ttl * 1000ULL;
            next.icon = field(value, L"icon");
            require(iconSpecValid(next.icon), L"icon 仅支持内置图标名、本地图片路径或 data:image/*;base64 字符串");
            next.link = field(value, L"link");
            if (next.link.empty()) next.link = field(value, L"url");
            if (next.link.empty()) next.link = field(value, L"path");
            require(linkSpecValid(next.link), L"link/url/path 需要 http(s)、mailto 链接或本地绝对路径");
            next.indeterminate = value.GetNamedBoolean(L"indeterminate", false);
            if (!next.indeterminate && value.HasKey(L"progress") &&
                value.Lookup(L"progress").ValueType() == JsonValueType::Number) {
                auto p = value.GetNamedNumber(L"progress");
                require(std::isfinite(p) && p >= 0.0 && p <= 1.0, L"progress 需要 0 到 1 之间的数字");
                next.progress = static_cast<float>(p);
            }
            if (value.HasKey(L"options") || value.HasKey(L"buttons")) {
                auto list = value.HasKey(L"options") ? value.GetNamedArray(L"options", Array{})
                                                     : value.GetNamedArray(L"buttons", Array{});
                require(list.Size() >= 1 && list.Size() <= 4, L"options 需要 1 到 4 个选项");
                for (auto entry : list) {
                    require(entry.ValueType() == JsonValueType::String, L"options 每项必须是字符串");
                    auto label = clean(Text(entry.GetString()), 24);
                    require(!label.empty(), L"选项文案不能为空");
                    next.options.push_back(std::move(label));
                }
            }
            require(items.contains(id) || items.size() < maxDisplays, L"最多同时展示 16 条内容");
            items.insert_or_assign(id, std::move(next));
        } else
            items.erase(id);
    }
    rebuildDisplays(now);
    response.SetNamedValue(L"items", displaySnapshot);
}

void Extensions::snapshot(const Object& state) const {
    state.SetNamedValue(L"plugins", pluginSnapshot);
    state.SetNamedValue(L"apiDisplays", displaySnapshot);
    state.SetNamedValue(L"apiDisplayActions", displayEvents);
    state.SetNamedValue(L"pluginActions", actionEvents);
    if (!registryError.empty()) state.SetNamedValue(L"pluginError", str(registryError));
}

void Extensions::appendComponents(std::vector<Text>& result) const {
    for (const auto& [id, plugin] : plugins) {
        if (plugin.enabled && plugin.error.empty() && plugin.views.GetNamedArray(L"island", Array{}).Size())
            result.push_back(L"plugin:" + id);
    }
    for (const auto& [id, item] : items)
        result.push_back(L"api:" + id);
}

Object Extensions::action(View pluginId, View surface, View actionId) const {
    auto found = plugins.find(Text(pluginId));
    require(found != plugins.end() && found->second.enabled && found->second.error.empty(), L"插件当前不可用");
    require(surface == L"island" || surface == L"overview" || surface == L"desktop", L"未知按钮位置");
    for (auto entry : found->second.views.GetNamedArray(surface, Array{})) {
        auto item = entry.GetObject();
        if (field(item, L"kind") == L"button" && field(item, L"id") == actionId) {
            require(item.GetNamedBoolean(L"enabled"), L"按钮当前不可用");
            return item.GetNamedObject(L"action");
        }
    }
    throw L"插件按钮不存在";
}

void Extensions::recordAction(View pluginId, View surface, View actionId, const IJsonValue& value) {
    Array next;
    for (unsigned index = actionEvents.Size() < 16 ? 0 : 1; index < actionEvents.Size(); ++index)
        next.Append(actionEvents.GetAt(index));
    Object event;
    event.SetNamedValue(L"sequence", num(++actionSequence));
    event.SetNamedValue(L"pluginId", str(pluginId));
    event.SetNamedValue(L"surface", str(surface));
    event.SetNamedValue(L"actionId", str(actionId));
    event.SetNamedValue(L"value", value);
    next.Append(event);
    actionEvents = next;
}

bool Extensions::present(View component, Activity& card) const {
    if (component.starts_with(L"api:")) {
        const auto& item = items.at(Text(component.substr(4)));
        card.title = item.title;
        card.detail = item.detail;
        card.displayIcon = item.icon;
        card.displayLink = item.link;
        card.displayProgress = item.progress;
        card.displayIndeterminate = item.indeterminate;
        card.buttons.clear();
        for (size_t index = 0; index < item.options.size(); ++index)
            card.buttons.push_back({std::to_wstring(index), item.options[index], true});
    } else if (component.starts_with(L"plugin:")) {
        const auto& plugin = plugins.at(Text(component.substr(7)));
        card.title = plugin.name;
        for (auto item : plugin.views.GetNamedArray(L"island")) {
            auto block = item.GetObject();
            auto kind = field(block, L"kind");
            if (kind == L"button")
                card.buttons.push_back(
                    {field(block, L"id"), field(block, L"label"), block.GetNamedBoolean(L"enabled")});
            else
                card.blocks.push_back({kind, field(block, L"text"), field(block, L"label"),
                                       static_cast<float>(block.GetNamedNumber(L"value", 0))});
        }
    } else
        return false;
    card.id = component;
    card.card = Card::extension;
    return true;
}

Text Extensions::displayLink(View id) const {
    auto found = items.find(Text(id));
    return found != items.end() ? found->second.link : Text{};
}

void Extensions::chooseDisplay(const Object& value, const Object& response) {
    auto id = field(value, L"id");
    auto index = integer(value, L"index", 99, 0, 3);
    auto found = items.find(id);
    require(found != items.end(), L"展示条目不存在或已过期");
    require(static_cast<size_t>(index) < found->second.options.size(), L"选项不存在或已选择");
    auto label = found->second.options[static_cast<size_t>(index)];
    Array next;
    for (unsigned i = displayEvents.Size() < 16 ? 0 : 1; i < displayEvents.Size(); ++i)
        next.Append(displayEvents.GetAt(i));
    Object event;
    event.SetNamedValue(L"sequence", num(++displaySequence));
    event.SetNamedValue(L"id", str(id));
    event.SetNamedValue(L"index", num(static_cast<double>(index)));
    event.SetNamedValue(L"option", str(label));
    next.Append(event);
    displayEvents = next;
    found->second.options.clear();
    rebuildDisplays(GetTickCount64());
    response.SetNamedValue(L"id", str(id));
    response.SetNamedValue(L"index", num(static_cast<double>(index)));
    response.SetNamedValue(L"option", str(label));
}
} // namespace island
