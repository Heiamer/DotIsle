#include "plugins.h"
#include <cwctype>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <fstream>
#include <vector>

namespace island {
namespace {
constexpr size_t kMaxManifestBytes = 64 * 1024;
constexpr size_t kMaxStateBytes = 128 * 1024;
constexpr size_t kMaxStoreBytes = 1024 * 1024;
constexpr unsigned kMaxPlugins = 32;
constexpr unsigned kMaxBlocks = 8;
constexpr unsigned kMaxHeight = 260;
constexpr size_t kMaxTextChars = 160;
constexpr size_t kMaxLabelChars = 40;

struct RawBlock {
    std::wstring kind, text, label, bind;
    bool hasText = false, hasBind = false, hasValue = false;
    double value = 0;
};
struct RawView {
    std::vector<RawBlock> blocks;
};

struct BoundValue {
    bool found = false;
    JsonValueType type = JsonValueType::Null;
    std::wstring text;
    double number = 0;
};

size_t codePoints(std::wstring_view value) {
    size_t count = 0;
    for (auto unit : value) if (unit < 0xdc00 || unit > 0xdfff) ++count;
    return count;
}

std::wstring stripControls(std::wstring_view value) {
    std::wstring out;
    out.reserve(value.size());
    for (auto unit : value) if (!iswcntrl(unit)) out.push_back(unit);
    return out;
}

std::wstring trim(std::wstring value) {
    value.erase(0, value.find_first_not_of(L" \t\r\n"));
    value.erase(value.find_last_not_of(L" \t\r\n") + 1);
    return value;
}

std::wstring truncate(std::wstring value, size_t limit) {
    size_t count = 0, index = 0;
    for (; index < value.size(); ++index) {
        if (value[index] >= 0xdc00 && value[index] <= 0xdfff) continue;
        if (++count > limit) break;
    }
    value.resize(index);
    return value;
}

std::wstring formatNumber(double value) {
    if (!std::isfinite(value)) return L"—";
    if (std::floor(value) == value && std::abs(value) < 1e15) {
        wchar_t buffer[64]{};
        swprintf(buffer, 64, L"%.0f", value);
        return buffer;
    }
    wchar_t buffer[64]{};
    swprintf(buffer, 64, L"%.10g", value);
    return buffer;
}

size_t utf8Bytes(std::wstring_view value) {
    int length = WideCharToMultiByte(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    return length > 0 ? static_cast<size_t>(length) : value.size();
}

bool validPluginId(std::wstring_view id) {
    if (id.empty() || id.size() > 64) return false;
    if (id.front() == L'.' || id.back() == L'.') return false;
    if (id.find(L"..") != std::wstring_view::npos) return false;
    for (auto ch : id) {
        if ((ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9') || ch == L'.' || ch == L'-') continue;
        return false;
    }
    return true;
}

bool validBind(std::wstring_view path) {
    if (path.empty() || path.size() > 128) return false;
    if (path.front() == L'.' || path.back() == L'.') return false;
    bool segment = false;
    for (auto ch : path) {
        if (ch == L'.') {
            if (!segment) return false;
            segment = false;
            continue;
        }
        if ((ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') || (ch >= L'0' && ch <= L'9') || ch == L'_') {
            segment = true;
            continue;
        }
        return false;
    }
    return segment;
}

winrt::hstring readBounded(const Path& path, uint64_t limit, const wchar_t* tooLarge, const wchar_t* invalid) {
    std::error_code ec;
    auto size = std::filesystem::file_size(path, ec);
    require(!ec, invalid);
    require(size <= limit, tooLarge);
    std::ifstream stream(path, std::ios::binary);
    require(!!stream, invalid);
    std::string bytes(static_cast<size_t>(size), '\0');
    if (size && !stream.read(bytes.data(), static_cast<std::streamsize>(size))) throw invalid;
    if (bytes.starts_with("\xef\xbb\xbf")) bytes.erase(0, 3);
    return winrt::to_hstring(bytes);
}

Object parseObjectFile(const Path& path, uint64_t limit, const wchar_t* tooLarge, const wchar_t* invalid) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        try {
            auto text = readBounded(path, limit, tooLarge, invalid);
            return Object::Parse(text);
        } catch (const wchar_t* message) {
            if (std::wstring_view(message) == tooLarge || attempt == 1) throw;
        } catch (...) {
            if (attempt == 1) throw invalid;
        }
    }
    throw invalid;
}

RawBlock parseBlock(const Object& block) {
    auto kindValue = block.TryLookup(L"kind");
    require(kindValue && kindValue.ValueType() == JsonValueType::String, L"积木缺少 kind");
    RawBlock raw;
    raw.kind = Text(kindValue.GetString());
    if (raw.kind != L"text" && raw.kind != L"metric" && raw.kind != L"progress" && raw.kind != L"divider")
        throw L"未知积木类型";
    if (auto text = block.TryLookup(L"text")) {
        require(text.ValueType() == JsonValueType::String, L"积木 text 必须是字符串");
        raw.text = clean(Text(text.GetString()), kMaxTextChars);
        raw.hasText = true;
    }
    if (auto label = block.TryLookup(L"label")) {
        require(label.ValueType() == JsonValueType::String, L"积木 label 必须是字符串");
        raw.label = clean(Text(label.GetString()), kMaxLabelChars);
    }
    if (auto bind = block.TryLookup(L"bind")) {
        require(bind.ValueType() == JsonValueType::String, L"积木 bind 必须是字符串");
        auto path = trim(Text(bind.GetString()));
        require(validBind(path), L"积木 bind 路径无效");
        raw.bind = std::move(path);
        raw.hasBind = true;
    }
    if (auto value = block.TryLookup(L"value")) {
        require(value.ValueType() == JsonValueType::Number, L"积木 value 必须是数字");
        raw.value = value.GetNumber();
        require(std::isfinite(raw.value), L"积木 value 无效");
        raw.hasValue = true;
    }
    if (raw.kind == L"text") {
        require(raw.hasText || raw.hasBind, L"text 积木需要 text 或 bind");
    } else if (raw.kind == L"metric") {
        require(raw.hasText || raw.hasBind, L"metric 积木需要 text 或 bind");
    } else if (raw.kind == L"progress") {
        if (!raw.hasBind && !raw.hasValue) raw.value = 0;
    } else if (raw.kind == L"divider") {
        raw.text.clear(); raw.label.clear(); raw.bind.clear();
        raw.hasText = raw.hasBind = raw.hasValue = false;
    }
    return raw;
}

unsigned blockHeight(std::wstring_view kind) {
    if (kind == L"metric") return 56;
    if (kind == L"progress") return 40;
    if (kind == L"divider") return 12;
    return 28;
}

RawView parseView(const Array& list) {
    require(list.Size() <= kMaxBlocks, L"每个展示位置最多 8 块积木");
    RawView view;
    unsigned height = 0;
    for (auto entry : list) {
        require(entry.ValueType() == JsonValueType::Object, L"积木必须是对象");
        auto block = parseBlock(entry.GetObject());
        height += blockHeight(block.kind);
        require(height <= kMaxHeight, L"展示位置总高度超过 260 DIP");
        view.blocks.push_back(std::move(block));
    }
    return view;
}

struct Manifest {
    std::wstring id, name, version, description;
    RawView island, overview, desktop;
    bool hasIsland = false, hasOverview = false, hasDesktop = false;
};

Manifest parseManifest(const Object& root) {
    auto api = root.TryLookup(L"apiVersion");
    require(api && api.ValueType() == JsonValueType::Number && api.GetNumber() == 1, L"仅支持 apiVersion 1");
    Manifest manifest;
    auto idValue = root.TryLookup(L"id");
    require(idValue && idValue.ValueType() == JsonValueType::String, L"清单缺少 id");
    manifest.id = Text(idValue.GetString());
    require(validPluginId(manifest.id), L"插件 id 无效");
    auto nameValue = root.TryLookup(L"name");
    require(nameValue && nameValue.ValueType() == JsonValueType::String, L"清单缺少 name");
    manifest.name = clean(Text(nameValue.GetString()), 40);
    require(!manifest.name.empty(), L"插件名称不能为空");
    auto versionValue = root.TryLookup(L"version");
    require(versionValue && versionValue.ValueType() == JsonValueType::String, L"清单缺少 version");
    manifest.version = clean(Text(versionValue.GetString()), 32);
    require(!manifest.version.empty() && utf8Bytes(manifest.version) <= 32, L"插件版本无效");
    if (auto description = root.TryLookup(L"description")) {
        require(description.ValueType() == JsonValueType::String, L"插件说明必须是字符串");
        manifest.description = clean(Text(description.GetString()), 180);
    }
    auto viewsValue = root.TryLookup(L"views");
    require(viewsValue && viewsValue.ValueType() == JsonValueType::Object, L"清单缺少 views");
    auto views = viewsValue.GetObject();
    bool any = false;
    for (auto pair : views) {
        auto keyText = pair.Key();
        auto key = std::wstring_view(keyText.c_str(), keyText.size());
        auto value = pair.Value();
        require(value.ValueType() == JsonValueType::Array, L"展示位置必须是数组");
        if (key == L"island") {
            manifest.island = parseView(value.GetArray());
            manifest.hasIsland = true;
            any = any || !manifest.island.blocks.empty();
        } else if (key == L"overview") {
            manifest.overview = parseView(value.GetArray());
            manifest.hasOverview = true;
            any = any || !manifest.overview.blocks.empty();
        } else if (key == L"desktop") {
            manifest.desktop = parseView(value.GetArray());
            manifest.hasDesktop = true;
            any = any || !manifest.desktop.blocks.empty();
        } else {
            throw L"未知展示位置";
        }
    }
    require(any, L"至少定义一个展示位置");
    return manifest;
}

BoundValue lookupBound(const Object& state, std::wstring_view path) {
    BoundValue result;
    if (!state) return result;
    std::vector<std::wstring> segments;
    size_t start = 0;
    while (start <= path.size()) {
        auto dot = path.find(L'.', start);
        if (dot == std::wstring_view::npos) dot = path.size();
        segments.emplace_back(path.substr(start, dot - start));
        start = dot + 1;
    }
    Object current = state;
    for (size_t index = 0; index < segments.size(); ++index) {
        auto value = current.TryLookup(segments[index]);
        if (!value) return result;
        if (index + 1 == segments.size()) {
            result.found = true;
            result.type = value.ValueType();
            if (result.type == JsonValueType::String) {
                result.text = Text(value.GetString());
            } else if (result.type == JsonValueType::Number) {
                result.number = value.GetNumber();
            } else if (result.type == JsonValueType::Boolean) {
                result.text = value.GetBoolean() ? L"true" : L"false";
            }
            return result;
        }
        if (value.ValueType() != JsonValueType::Object) return result;
        current = value.GetObject();
    }
    return result;
}

std::wstring resolvedText(const RawBlock& block, const Object& state) {
    if (block.hasBind) {
        auto bound = lookupBound(state, block.bind);
        if (!bound.found) return L"—";
        if (bound.type == JsonValueType::String) return truncate(stripControls(bound.text), kMaxTextChars);
        if (bound.type == JsonValueType::Number) return formatNumber(bound.number);
        if (bound.type == JsonValueType::Boolean) return bound.text;
        return L"—";
    }
    return truncate(stripControls(block.text), kMaxTextChars);
}

double resolvedProgress(const RawBlock& block, const Object& state) {
    if (block.hasBind) {
        auto bound = lookupBound(state, block.bind);
        if (bound.found) {
            double value = 0;
            bool valid = false;
            if (bound.type == JsonValueType::Number) {
                value = bound.number;
                valid = std::isfinite(value);
            } else if (bound.type == JsonValueType::String) {
                auto text = trim(stripControls(bound.text));
                if (!text.empty()) {
                    wchar_t* end = nullptr;
                    value = std::wcstod(text.c_str(), &end);
                    valid = end && end != text.c_str() && *end == 0 && std::isfinite(value);
                }
            }
            if (valid) return std::clamp(value, 0.0, 1.0);
        }
    }
    double fallback = block.hasValue ? block.value : 0.0;
    if (!std::isfinite(fallback)) fallback = 0;
    return std::clamp(fallback, 0.0, 1.0);
}

PluginView resolveView(const RawView& raw, const Object& state) {
    PluginView view;
    for (const auto& block : raw.blocks) {
        PluginBlock resolved;
        resolved.kind = block.kind;
        if (block.kind == L"text") {
            resolved.text = resolvedText(block, state);
        } else if (block.kind == L"metric") {
            resolved.text = resolvedText(block, state);
            resolved.label = truncate(stripControls(block.label), kMaxLabelChars);
        } else if (block.kind == L"progress") {
            resolved.label = truncate(stripControls(block.label), kMaxLabelChars);
            resolved.value = resolvedProgress(block, state);
        }
        view.blocks.push_back(std::move(resolved));
    }
    return view;
}

std::wstring normalizedPath(const Path& path) {
    std::error_code ec;
    auto absolute = std::filesystem::absolute(path, ec);
    if (ec) absolute = path;
    return absolute.lexically_normal().wstring();
}
}

void Plugins::load(const Path& dataDirectory) {
    directory = dataDirectory;
    store = directory.empty() ? Path{} : directory / L"plugins.json";
    stored.clear();
    plugins.clear();
    pluginError.clear();
    lastRefresh = 0;
    if (store.empty() || !std::filesystem::exists(store)) return;
    try {
        auto text = readBounded(store, kMaxStoreBytes, L"plugins.json 过大", L"plugins.json 读取失败");
        Array list{nullptr};
        try {
            list = Array::Parse(text);
        } catch (...) {
            auto root = Object::Parse(text);
            auto value = root.TryLookup(L"plugins");
            require(value && value.ValueType() == JsonValueType::Array, L"plugins.json 读取失败");
            list = value.GetArray();
        }
        require(list.Size() <= kMaxPlugins, L"插件数量超出限制");
        std::set<std::wstring> ids;
        for (auto entry : list) {
            if (entry.ValueType() != JsonValueType::Object) continue;
            auto item = entry.GetObject();
            auto id = field(item, L"id");
            auto path = field(item, L"path");
            if (!validPluginId(id) || path.empty() || !Path(path).is_absolute()) continue;
            if (!ids.insert(id).second) continue;
            Stored record;
            record.id = id;
            record.path = normalizedPath(Path(path));
            if (item.HasKey(L"enabled") && item.Lookup(L"enabled").ValueType() == JsonValueType::Boolean)
                record.enabled = item.GetNamedBoolean(L"enabled", true);
            stored.push_back(std::move(record));
        }
    } catch (const wchar_t* message) {
        pluginError = message;
        stored.clear();
    } catch (...) {
        pluginError = L"plugins.json 读取失败";
        stored.clear();
    }
    reloadAll();
}

void Plugins::saveStore() const {
    if (store.empty()) return;
    Array list;
    for (const auto& record : stored) {
        Object item;
        item.SetNamedValue(L"id", str(record.id));
        item.SetNamedValue(L"path", str(record.path));
        item.SetNamedValue(L"enabled", flag(record.enabled));
        list.Append(item);
    }
    saveJson(store, list);
}

PluginInfo Plugins::parsePlugin(const std::wstring& expectedId, const std::wstring& rawPath, bool enabled) {
    Path directoryPath(rawPath);
    require(directoryPath.is_absolute(), L"插件路径必须是绝对目录");
    std::error_code ec;
    require(std::filesystem::is_directory(directoryPath, ec) && !ec, L"插件目录不存在");
    auto manifestPath = directoryPath / L"manifest.json";
    require(std::filesystem::is_regular_file(manifestPath, ec) && !ec, L"缺少 manifest.json");
    auto manifest = parseManifest(parseObjectFile(manifestPath, kMaxManifestBytes, L"manifest.json 超过 64 KiB", L"manifest.json 不是有效的 JSON 对象"));
    if (!expectedId.empty()) require(manifest.id == expectedId, L"插件 ID 与安装信息不一致");
    Object state{nullptr};
    auto statePath = directoryPath / L"state.json";
    if (std::filesystem::exists(statePath, ec) && !ec) {
        require(std::filesystem::is_regular_file(statePath, ec) && !ec, L"state.json 无效");
        state = parseObjectFile(statePath, kMaxStateBytes, L"state.json 超过 128 KiB", L"state.json 不是有效的 JSON 对象");
    } else {
        state = Object{};
    }
    PluginInfo info;
    info.id = manifest.id;
    info.name = manifest.name;
    info.version = manifest.version;
    info.description = manifest.description;
    info.path = rawPath;
    info.enabled = enabled;
    info.island = resolveView(manifest.island, state);
    info.overview = resolveView(manifest.overview, state);
    info.desktop = resolveView(manifest.desktop, state);
    return info;
}

bool Plugins::reloadAll() {
    std::vector<PluginInfo> next;
    next.reserve(stored.size());
    for (const auto& record : stored) {
        PluginInfo info;
        try {
            info = parsePlugin(record.id, record.path, record.enabled);
        } catch (const wchar_t* message) {
            info.id = record.id;
            info.name = record.id;
            info.path = record.path;
            info.enabled = record.enabled;
            info.error = message;
        } catch (...) {
            info.id = record.id;
            info.name = record.id;
            info.path = record.path;
            info.enabled = record.enabled;
            info.error = L"插件读取失败";
        }
        next.push_back(std::move(info));
    }
    bool changed = next != plugins;
    plugins = std::move(next);
    return changed;
}

bool Plugins::poll(ULONGLONG now) {
    if (lastRefresh && now >= lastRefresh && now - lastRefresh < 1000) return false;
    lastRefresh = now;
    if (stored.empty()) {
        bool changed = !plugins.empty();
        plugins.clear();
        return changed;
    }
    return reloadAll();
}

void Plugins::install(const Object& value, const Object& response) {
    try {
        pluginError.clear();
        auto rawPath = field(value, L"path");
        require(!rawPath.empty(), L"请选择插件目录");
        Path path(rawPath);
        require(path.is_absolute(), L"插件路径必须是绝对目录");
        require(stored.size() < kMaxPlugins, L"最多安装 32 个插件");
        auto info = parsePlugin({}, normalizedPath(path), true);
        for (const auto& record : stored) require(record.id != info.id, L"相同 ID 的插件已安装");
        Stored record{info.id, normalizedPath(path), true};
        stored.push_back(record);
        try { saveStore(); } catch (...) { stored.pop_back(); throw; }
        reloadAll();
        lastRefresh = GetTickCount64();
        response.SetNamedValue(L"message", str(L"插件已安装"));
        response.SetNamedValue(L"plugins", list());
    } catch (const wchar_t* message) {
        pluginError = message;
        throw;
    } catch (...) {
        pluginError = L"插件安装失败";
        throw L"插件安装失败";
    }
}

void Plugins::enable(const Object& value, const Object& response) {
    try {
        pluginError.clear();
        auto id = field(value, L"id");
        require(validPluginId(id), L"插件标识无效");
        auto found = std::ranges::find(stored, id, &Stored::id);
        require(found != stored.end(), L"插件不存在");
        require(value.HasKey(L"enabled") && value.Lookup(L"enabled").ValueType() == JsonValueType::Boolean, L"缺少 enabled 参数");
        bool enabled = value.GetNamedBoolean(L"enabled", true);
        bool previous = found->enabled;
        found->enabled = enabled;
        try { saveStore(); } catch (...) { found->enabled = previous; throw; }
        reloadAll();
        lastRefresh = GetTickCount64();
        response.SetNamedValue(L"message", str(enabled ? L"插件已启用" : L"插件已停用"));
        response.SetNamedValue(L"plugins", list());
    } catch (const wchar_t* message) {
        pluginError = message;
        throw;
    } catch (...) {
        pluginError = L"插件状态更新失败";
        throw L"插件状态更新失败";
    }
}

void Plugins::remove(const Object& value, const Object& response) {
    try {
        pluginError.clear();
        auto id = field(value, L"id");
        require(validPluginId(id), L"插件标识无效");
        auto found = std::ranges::find(stored, id, &Stored::id);
        if (found == stored.end()) {
            response.SetNamedValue(L"message", str(L"插件不存在或已移除"));
            response.SetNamedValue(L"plugins", list());
            return;
        }
        auto backup = stored;
        stored.erase(found);
        try { saveStore(); } catch (...) { stored = std::move(backup); throw; }
        reloadAll();
        lastRefresh = GetTickCount64();
        response.SetNamedValue(L"message", str(L"插件已移除"));
        response.SetNamedValue(L"plugins", list());
    } catch (const wchar_t* message) {
        pluginError = message;
        throw;
    } catch (...) {
        pluginError = L"插件移除失败";
        throw L"插件移除失败";
    }
}

Array Plugins::blocksArray(const PluginView& view) {
    Array blocks;
    for (const auto& block : view.blocks) {
        Object item;
        item.SetNamedValue(L"kind", str(block.kind));
        if (block.kind == L"text") {
            item.SetNamedValue(L"text", str(block.text));
        } else if (block.kind == L"metric") {
            item.SetNamedValue(L"text", str(block.text));
            item.SetNamedValue(L"label", str(block.label));
        } else if (block.kind == L"progress") {
            item.SetNamedValue(L"label", str(block.label));
            item.SetNamedValue(L"value", num(block.value));
        }
        blocks.Append(item);
    }
    return blocks;
}

Array Plugins::list() const {
    Array result;
    for (const auto& plugin : plugins) {
        Object item;
        item.SetNamedValue(L"id", str(plugin.id));
        item.SetNamedValue(L"name", str(plugin.name.empty() ? plugin.id : plugin.name));
        item.SetNamedValue(L"version", str(plugin.version));
        item.SetNamedValue(L"description", str(plugin.description));
        item.SetNamedValue(L"enabled", flag(plugin.enabled));
        item.SetNamedValue(L"error", str(plugin.error));
        Object views;
        views.SetNamedValue(L"island", blocksArray(plugin.island));
        views.SetNamedValue(L"overview", blocksArray(plugin.overview));
        views.SetNamedValue(L"desktop", blocksArray(plugin.desktop));
        item.SetNamedValue(L"views", views);
        result.Append(item);
    }
    return result;
}

const PluginInfo* Plugins::find(std::wstring_view id) const {
    for (const auto& plugin : plugins) if (plugin.id == id) return &plugin;
    return nullptr;
}
}
