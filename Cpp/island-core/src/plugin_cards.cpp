#include "plugin_cards.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

namespace island::plugin_cards {

namespace {

std::string cleanText(std::string_view raw, std::size_t maxLen) {
    std::string out;
    out.reserve(std::min(raw.size(), maxLen));
    for (unsigned char c : raw) {
        if (out.size() >= maxLen) break;
        if (c < 0x20 || c == 0x7f) continue;
        out.push_back(static_cast<char>(c));
    }
    return out;
}

std::string jsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (c < 0x20) {
                char buf[8]{};
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
    return out;
}

std::string pathToUtf8(const std::filesystem::path& p) {
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

// Minimal strict JSON parser (zero external dependencies)
struct MiniJson {
    enum class Kind { Null, Bool, Number, String, Array, Object };
    Kind kind = Kind::Null;
    bool b = false;
    double n = 0.0;
    std::string s;
    std::vector<MiniJson> arr;
    std::map<std::string, MiniJson> obj;

    [[nodiscard]] const MiniJson* get(std::string_view key) const {
        if (kind != Kind::Object) return nullptr;
        auto it = obj.find(std::string(key));
        return it == obj.end() ? nullptr : &it->second;
    }
};

class MiniJsonParser {
public:
    explicit MiniJsonParser(std::string_view src) : src_(src) {}

    bool parse(MiniJson& out) {
        skipWs();
        if (!parseValue(out, 0)) return false;
        skipWs();
        return pos_ == src_.size();
    }

private:
    static constexpr int kMaxDepth = 32;
    std::string_view src_;
    std::size_t pos_ = 0;

    void skipWs() noexcept {
        while (pos_ < src_.size()) {
            char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool parseValue(MiniJson& out, int depth) {
        if (depth > kMaxDepth || pos_ >= src_.size()) return false;
        skipWs();
        if (pos_ >= src_.size()) return false;
        char c = src_[pos_];
        if (c == '{') return parseObject(out, depth + 1);
        if (c == '[') return parseArray(out, depth + 1);
        if (c == '"') {
            out = MiniJson{};
            out.kind = MiniJson::Kind::String;
            return parseString(out.s);
        }
        if (c == 't' && src_.substr(pos_, 4) == "true") {
            pos_ += 4;
            out = MiniJson{};
            out.kind = MiniJson::Kind::Bool;
            out.b = true;
            return true;
        }
        if (c == 'f' && src_.substr(pos_, 5) == "false") {
            pos_ += 5;
            out = MiniJson{};
            out.kind = MiniJson::Kind::Bool;
            out.b = false;
            return true;
        }
        if (c == 'n' && src_.substr(pos_, 4) == "null") {
            pos_ += 4;
            out = MiniJson{};
            out.kind = MiniJson::Kind::Null;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber(out);
        return false;
    }

    bool parseString(std::string& out) {
        if (pos_ >= src_.size() || src_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < src_.size()) {
            char c = src_[pos_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) return false;
            if (c == '\\') {
                if (pos_ >= src_.size()) return false;
                char esc = src_[pos_++];
                switch (esc) {
                case '"':
                    out.push_back('"');
                    break;
                case '\\':
                    out.push_back('\\');
                    break;
                case '/':
                    out.push_back('/');
                    break;
                case 'b':
                    out.push_back('\b');
                    break;
                case 'f':
                    out.push_back('\f');
                    break;
                case 'n':
                    out.push_back('\n');
                    break;
                case 'r':
                    out.push_back('\r');
                    break;
                case 't':
                    out.push_back('\t');
                    break;
                case 'u': {
                    if (pos_ + 4 > src_.size()) return false;
                    unsigned cp = 0;
                    for (int i = 0; i < 4; ++i) {
                        char h = src_[pos_++];
                        cp <<= 4;
                        if (h >= '0' && h <= '9')
                            cp |= static_cast<unsigned>(h - '0');
                        else if (h >= 'a' && h <= 'f')
                            cp |= static_cast<unsigned>(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F')
                            cp |= static_cast<unsigned>(h - 'A' + 10);
                        else
                            return false;
                    }
                    if (cp <= 0x7F) {
                        out.push_back(static_cast<char>(cp));
                    } else if (cp <= 0x7FF) {
                        out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    } else {
                        out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
                        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    }
                    break;
                }
                default:
                    return false;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }

    bool parseNumber(MiniJson& out) {
        std::size_t start = pos_;
        if (src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) return false;
        while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_])))
            ++pos_;
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) return false;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_])))
                ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) return false;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_])))
                ++pos_;
        }
        try {
            double val = std::stod(std::string(src_.substr(start, pos_ - start)));
            if (!std::isfinite(val)) return false;
            out = MiniJson{};
            out.kind = MiniJson::Kind::Number;
            out.n = val;
            return true;
        } catch (...) {
            return false;
        }
    }

    bool parseArray(MiniJson& out, int depth) {
        ++pos_;
        out = MiniJson{};
        out.kind = MiniJson::Kind::Array;
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            return true;
        }
        while (pos_ < src_.size()) {
            MiniJson elem;
            if (!parseValue(elem, depth)) return false;
            out.arr.push_back(std::move(elem));
            skipWs();
            if (pos_ >= src_.size()) return false;
            if (src_[pos_] == ']') {
                ++pos_;
                return true;
            }
            if (src_[pos_] != ',') return false;
            ++pos_;
        }
        return false;
    }

    bool parseObject(MiniJson& out, int depth) {
        ++pos_;
        out = MiniJson{};
        out.kind = MiniJson::Kind::Object;
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return true;
        }
        while (pos_ < src_.size()) {
            skipWs();
            std::string key;
            if (!parseString(key)) return false;
            skipWs();
            if (pos_ >= src_.size() || src_[pos_] != ':') return false;
            ++pos_;
            MiniJson val;
            if (!parseValue(val, depth)) return false;
            out.obj.insert_or_assign(std::move(key), std::move(val));
            skipWs();
            if (pos_ >= src_.size()) return false;
            if (src_[pos_] == '}') {
                ++pos_;
                return true;
            }
            if (src_[pos_] != ',') return false;
            ++pos_;
        }
        return false;
    }
};

std::optional<std::string> readBoundedFile(const std::filesystem::path& path, std::size_t maxBytes) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) return std::nullopt;
    const auto sz = std::filesystem::file_size(path, ec);
    if (ec || sz > maxBytes) return std::nullopt;
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return std::nullopt;
    std::string data(static_cast<std::size_t>(sz), '\0');
    if (sz > 0) {
        ifs.read(data.data(), static_cast<std::streamsize>(sz));
        if (ifs.bad()) return std::nullopt;
        data.resize(static_cast<std::size_t>(ifs.gcount()));
    }
    if (data.starts_with("\xEF\xBB\xBF")) data.erase(0, 3);
    return data;
}

bool isValidEntryType(std::string_view t) noexcept {
    return t == "ipc" || t == "state-file" || t == "command" || t == "card";
}

bool isValidActionStyle(std::string_view s) noexcept {
    return s == "default" || s == "primary" || s == "danger";
}

} // namespace

bool isValidPluginId(std::string_view id) noexcept {
    if (id.empty() || id.size() > 64) return false;
    if (id.front() == '.' || id.back() == '.') return false;
    if (id.find("..") != std::string_view::npos) return false;
    for (unsigned char c : id) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_';
        if (!ok) return false;
    }
    return true;
}

bool isValidPermissionToken(std::string_view token) noexcept {
    if (token.empty() || token.size() > 48) return false;
    if (token.front() == '.' || token.back() == '.' || token.find("..") != std::string_view::npos) return false;
    for (unsigned char c : token) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_';
        if (!ok) return false;
    }
    return true;
}

bool isValidHexColor(std::string_view color) noexcept {
    if (color.empty()) return true;
    if (color.size() != 7 || color[0] != '#') return false;
    for (std::size_t i = 1; i < 7; ++i) {
        unsigned char c = static_cast<unsigned char>(color[i]);
        if (!std::isxdigit(c)) return false;
    }
    return true;
}

bool isSafePluginSubdir(const std::filesystem::path& pluginsRoot, const std::filesystem::path& candidateDir) noexcept {
    std::error_code ec;
    const auto normRoot = std::filesystem::weakly_canonical(pluginsRoot, ec);
    if (ec || normRoot.empty()) return false;
    const auto normCand = std::filesystem::weakly_canonical(candidateDir, ec);
    if (ec || normCand.empty()) return false;

    // Candidate must be a strict direct child of pluginsRoot (no traversal or nested escape).
    if (normCand.parent_path() != normRoot) return false;

    const auto leaf = pathToUtf8(normCand.filename());
    return isValidPluginId(leaf);
}

ValidationResult validateManifest(const PluginManifest& manifest) {
    if (!isValidPluginId(manifest.id)) {
        return {false, "插件 ID 无效（仅允许小写字母、数字、点、横线、下划线，长度 1..64 且禁止 ..）"};
    }
    if (manifest.name.empty() || manifest.name.size() > 64) {
        return {false, "插件名称长度必须在 1..64 之间"};
    }
    if (manifest.version.empty() || manifest.version.size() > 32) {
        return {false, "插件版本长度必须在 1..32 之间"};
    }
    if (manifest.author.size() > 64) {
        return {false, "插件作者长度不能超过 64"};
    }
    if (manifest.description.size() > 240) {
        return {false, "插件简介长度不能超过 240"};
    }
    if (manifest.permissions.size() > 16) {
        return {false, "插件权限声明不能超过 16 项"};
    }
    for (const auto& perm : manifest.permissions) {
        if (!isValidPermissionToken(perm)) {
            return {false, "插件权限标识无效: " + perm};
        }
    }
    if (!isValidEntryType(manifest.entryType)) {
        return {false, "插件 entryType 无效（仅支持 ipc / state-file / command / card）"};
    }
    return {true, {}};
}

ValidationResult validateCardPayload(const PluginCardPayload& payload) {
    if (!isValidPluginId(payload.pluginId)) {
        return {false, "卡片所属 pluginId 无效"};
    }
    if (!isValidPluginId(payload.cardId)) {
        return {false, "卡片 cardId 无效"};
    }
    if (payload.title.empty() || payload.title.size() > 80) {
        return {false, "卡片标题不能为空且长度不能超过 80"};
    }
    if (payload.subtitle.size() > 160) {
        return {false, "卡片副标题长度不能超过 160"};
    }
    if (payload.badge.size() > 32) {
        return {false, "卡片徽章长度不能超过 32"};
    }
    if (payload.compactText.size() > 48) {
        return {false, "紧凑胶囊文本长度不能超过 48"};
    }
    if (!isValidHexColor(payload.accentColor)) {
        return {false, "强调色必须为 #RRGGBB 格式"};
    }
    if (payload.progress >= 0.0 && (!std::isfinite(payload.progress) || payload.progress > 1.0)) {
        return {false, "进度值必须在 0.0..1.0 之间"};
    }
    if (payload.actions.size() > kMaxCardActions) {
        return {false, "扩展卡片操作按钮不能超过 4 个"};
    }
    std::vector<std::string> seenIds;
    for (const auto& act : payload.actions) {
        if (!isValidPluginId(act.id)) {
            return {false, "操作按钮 ID 无效"};
        }
        if (act.label.empty() || act.label.size() > 32) {
            return {false, "操作按钮文案不能为空且长度不能超过 32"};
        }
        if (!isValidActionStyle(act.style)) {
            return {false, "操作按钮样式无效"};
        }
        if (std::ranges::find(seenIds, act.id) != seenIds.end()) {
            return {false, "操作按钮 ID 重复: " + act.id};
        }
        seenIds.push_back(act.id);
    }
    return {true, {}};
}

bool parseManifestJson(std::string_view jsonText, PluginManifest& out, std::string* outError) {
    MiniJson root;
    if (!MiniJsonParser(jsonText).parse(root) || root.kind != MiniJson::Kind::Object) {
        if (outError) *outError = "manifest.json 不是有效的 JSON 对象";
        return false;
    }
    PluginManifest m{};
    if (const auto* v = root.get("id"); v && v->kind == MiniJson::Kind::String) m.id = v->s;
    if (const auto* v = root.get("name"); v && v->kind == MiniJson::Kind::String) m.name = cleanText(v->s, 64);
    if (const auto* v = root.get("version"); v && v->kind == MiniJson::Kind::String) m.version = cleanText(v->s, 32);
    if (const auto* v = root.get("author"); v && v->kind == MiniJson::Kind::String) m.author = cleanText(v->s, 64);
    if (const auto* v = root.get("description"); v && v->kind == MiniJson::Kind::String) {
        m.description = cleanText(v->s, 240);
    }
    if (const auto* v = root.get("entryType"); v && v->kind == MiniJson::Kind::String) {
        m.entryType = v->s;
    }
    if (const auto* v = root.get("refreshIntervalMs"); v && v->kind == MiniJson::Kind::Number) {
        const auto ms = static_cast<std::int64_t>(std::llround(v->n));
        m.refreshIntervalMs = static_cast<std::uint32_t>(std::clamp<std::int64_t>(ms, 500, 300000));
    }
    if (const auto* v = root.get("defaultEnabled"); v && v->kind == MiniJson::Kind::Bool) {
        m.defaultEnabled = v->b;
    }
    if (const auto* arr = root.get("permissions"); arr && arr->kind == MiniJson::Kind::Array) {
        for (const auto& item : arr->arr) {
            if (item.kind == MiniJson::Kind::String) {
                m.permissions.push_back(item.s);
            }
        }
    }
    m.enabled = m.defaultEnabled;
    const auto vr = validateManifest(m);
    if (!vr.ok) {
        if (outError) *outError = vr.error;
        return false;
    }
    out = std::move(m);
    return true;
}

bool parseCardPayloadJson(std::string_view jsonText, PluginCardPayload& out, std::string* outError) {
    MiniJson root;
    if (!MiniJsonParser(jsonText).parse(root) || root.kind != MiniJson::Kind::Object) {
        if (outError) *outError = "卡片 JSON 格式无效";
        return false;
    }
    PluginCardPayload p{};
    if (const auto* v = root.get("pluginId"); v && v->kind == MiniJson::Kind::String) p.pluginId = v->s;
    if (const auto* v = root.get("cardId"); v && v->kind == MiniJson::Kind::String) p.cardId = v->s;
    if (p.cardId.empty()) {
        if (const auto* v = root.get("id"); v && v->kind == MiniJson::Kind::String) p.cardId = v->s;
    }
    if (const auto* v = root.get("title"); v && v->kind == MiniJson::Kind::String) p.title = cleanText(v->s, 80);
    if (const auto* v = root.get("subtitle"); v && v->kind == MiniJson::Kind::String) {
        p.subtitle = cleanText(v->s, 160);
    }
    if (const auto* v = root.get("badge"); v && v->kind == MiniJson::Kind::String) p.badge = cleanText(v->s, 32);
    if (const auto* v = root.get("progress"); v && v->kind == MiniJson::Kind::Number) {
        p.progress = std::clamp(v->n, 0.0, 1.0);
    }
    if (const auto* v = root.get("accentColor"); v && v->kind == MiniJson::Kind::String) p.accentColor = v->s;
    if (const auto* v = root.get("compactText"); v && v->kind == MiniJson::Kind::String) {
        p.compactText = cleanText(v->s, 48);
    }
    if (const auto* v = root.get("ttlSeconds"); v && v->kind == MiniJson::Kind::Number) {
        const auto ttl = static_cast<std::int64_t>(std::llround(v->n));
        p.ttlSeconds = static_cast<std::uint32_t>(std::clamp<std::int64_t>(ttl, 1, kMaxCardTtlSeconds));
    }
    if (const auto* arr = root.get("actions"); arr && arr->kind == MiniJson::Kind::Array) {
        for (const auto& entry : arr->arr) {
            if (entry.kind != MiniJson::Kind::Object) continue;
            PluginCardAction act{};
            if (const auto* aId = entry.get("id"); aId && aId->kind == MiniJson::Kind::String) act.id = aId->s;
            if (const auto* aLabel = entry.get("label"); aLabel && aLabel->kind == MiniJson::Kind::String) {
                act.label = cleanText(aLabel->s, 32);
            }
            if (const auto* aStyle = entry.get("style"); aStyle && aStyle->kind == MiniJson::Kind::String) {
                act.style = aStyle->s;
            }
            if (const auto* aEn = entry.get("enabled"); aEn && aEn->kind == MiniJson::Kind::Bool) {
                act.enabled = aEn->b;
            }
            p.actions.push_back(std::move(act));
        }
    }
    const auto vr = validateCardPayload(p);
    if (!vr.ok) {
        if (outError) *outError = vr.error;
        return false;
    }
    out = std::move(p);
    return true;
}

std::string serializeSettingsJson(const PluginSettingsState& settings) {
    std::ostringstream oss;
    oss << "{\"enabled\":{";
    bool first = true;
    for (const auto& [id, en] : settings.enabledOverrides) {
        if (!isValidPluginId(id)) continue;
        if (!first) oss << ',';
        first = false;
        oss << jsonEscape(id) << ':' << (en ? "true" : "false");
    }
    oss << "}}";
    return oss.str();
}

PluginSettingsState parseSettingsJson(std::string_view jsonText, const PluginSettingsState& fallback) {
    MiniJson root;
    if (!MiniJsonParser(jsonText).parse(root) || root.kind != MiniJson::Kind::Object) {
        return fallback;
    }
    PluginSettingsState out = fallback;
    if (const auto* enObj = root.get("enabled"); enObj && enObj->kind == MiniJson::Kind::Object) {
        out.enabledOverrides.clear();
        for (const auto& [id, val] : enObj->obj) {
            if (isValidPluginId(id) && val.kind == MiniJson::Kind::Bool) {
                out.enabledOverrides.emplace(id, val.b);
            }
        }
    }
    return out;
}

std::string PluginCardRegistry::cardKey(std::string_view pluginId, std::string_view cardId) {
    std::string key;
    key.reserve(pluginId.size() + 1 + cardId.size());
    key.append(pluginId);
    key.push_back(':');
    key.append(cardId);
    return key;
}

void PluginCardRegistry::setRateLimit(std::size_t maxPushesPerWindow, std::int64_t windowMs) noexcept {
    rateLimitMaxPushes_ = std::max<std::size_t>(1, maxPushesPerWindow);
    rateLimitWindowMs_ = std::max<std::int64_t>(100, windowMs);
}

void PluginCardRegistry::loadSettings(PluginSettingsState settings) {
    settings_ = std::move(settings);
    for (auto& [id, m] : manifests_) {
        auto it = settings_.enabledOverrides.find(id);
        m.enabled = (it != settings_.enabledOverrides.end()) ? it->second : m.defaultEnabled;
        if (!m.enabled) {
            removeCardsByPlugin(id);
        }
    }
}

std::size_t PluginCardRegistry::discoverFromDirectory(const std::filesystem::path& dataDir) {
    pluginsDir_ = dataDir / "plugins";
    manifests_.clear();

    std::error_code ec;
    if (!std::filesystem::exists(pluginsDir_, ec) || !std::filesystem::is_directory(pluginsDir_, ec)) {
        return 0;
    }

    std::vector<std::filesystem::path> subdirs;
    for (const auto& entry : std::filesystem::directory_iterator(pluginsDir_, ec)) {
        if (ec) break;
        if (!entry.is_directory(ec) || ec) continue;
        subdirs.push_back(entry.path());
    }
    std::ranges::sort(subdirs);

    std::size_t loaded = 0;
    for (const auto& subdir : subdirs) {
        if (manifests_.size() >= kMaxDiscoveredPlugins) break;
        if (!isSafePluginSubdir(pluginsDir_, subdir)) continue;

        const std::string dirId = pathToUtf8(subdir.filename());
        const auto manifestPath = subdir / "manifest.json";
        const auto raw = readBoundedFile(manifestPath, kMaxManifestBytes);
        if (!raw) continue;

        PluginManifest manifest{};
        std::string err;
        if (!parseManifestJson(*raw, manifest, &err)) {
            PluginManifest failed{};
            failed.id = dirId;
            failed.name = dirId;
            failed.directoryPath = pathToUtf8(subdir);
            failed.enabled = false;
            failed.error = err;
            manifests_.insert_or_assign(dirId, std::move(failed));
            continue;
        }
        if (manifest.id != dirId) {
            PluginManifest failed{};
            failed.id = dirId;
            failed.name = manifest.name.empty() ? dirId : manifest.name;
            failed.version = manifest.version;
            failed.directoryPath = pathToUtf8(subdir);
            failed.enabled = false;
            failed.error = "插件目录名与 manifest.id 不一致";
            manifests_.insert_or_assign(dirId, std::move(failed));
            continue;
        }
        manifest.directoryPath = pathToUtf8(subdir);
        auto it = settings_.enabledOverrides.find(manifest.id);
        manifest.enabled = (it != settings_.enabledOverrides.end()) ? it->second : manifest.defaultEnabled;
        manifests_.insert_or_assign(manifest.id, std::move(manifest));
        ++loaded;
    }
    return loaded;
}

bool PluginCardRegistry::registerManifest(PluginManifest manifest, std::string* outError) {
    const auto vr = validateManifest(manifest);
    if (!vr.ok) {
        if (outError) *outError = vr.error;
        return false;
    }
    if (!manifests_.contains(manifest.id) && manifests_.size() >= kMaxDiscoveredPlugins) {
        if (outError) *outError = "已达到最大插件注册上限";
        return false;
    }
    auto it = settings_.enabledOverrides.find(manifest.id);
    manifest.enabled = (it != settings_.enabledOverrides.end()) ? it->second : manifest.defaultEnabled;
    manifests_.insert_or_assign(manifest.id, std::move(manifest));
    return true;
}

bool PluginCardRegistry::setPluginEnabled(std::string_view pluginId, bool enabled, std::string* outError) {
    if (!isValidPluginId(pluginId)) {
        if (outError) *outError = "插件 ID 无效";
        return false;
    }
    const std::string key(pluginId);
    settings_.enabledOverrides.insert_or_assign(key, enabled);
    if (auto it = manifests_.find(key); it != manifests_.end()) {
        it->second.enabled = enabled;
    }
    if (!enabled) {
        removeCardsByPlugin(pluginId);
    }
    return true;
}

bool PluginCardRegistry::isPluginEnabled(std::string_view pluginId) const noexcept {
    const std::string key(pluginId);
    if (auto it = manifests_.find(key); it != manifests_.end()) {
        return it->second.enabled && it->second.error.empty();
    }
    if (auto ov = settings_.enabledOverrides.find(key); ov != settings_.enabledOverrides.end()) {
        return ov->second;
    }
    return true;
}

bool PluginCardRegistry::checkAndRecordRateLimit(const std::string& pluginId, std::int64_t nowMs) {
    auto& history = pushHistory_[pluginId];
    while (!history.empty() && (nowMs - history.front()) >= rateLimitWindowMs_) {
        history.pop_front();
    }
    if (history.size() >= rateLimitMaxPushes_) {
        return false;
    }
    history.push_back(nowMs);
    return true;
}

bool PluginCardRegistry::pushCard(PluginCardPayload payload, std::int64_t nowMs, std::string* outError) {
    if (payload.ttlSeconds == 0) payload.ttlSeconds = kDefaultCardTtlSeconds;
    payload.ttlSeconds = std::clamp<std::uint32_t>(payload.ttlSeconds, 1, kMaxCardTtlSeconds);
    if (payload.progress >= 0.0) {
        payload.progress = std::clamp(payload.progress, 0.0, 1.0);
    }

    const auto vr = validateCardPayload(payload);
    if (!vr.ok) {
        if (outError) *outError = vr.error;
        return false;
    }
    if (!isPluginEnabled(payload.pluginId)) {
        if (outError) *outError = "插件已禁用或存在清单错误，拒绝推送卡片";
        return false;
    }

    expireCards(nowMs);

    if (!checkAndRecordRateLimit(payload.pluginId, nowMs)) {
        if (outError) *outError = "推送频率过高，已触发防刷屏限流";
        return false;
    }

    const std::string key = cardKey(payload.pluginId, payload.cardId);
    auto existing = cards_.find(key);
    if (existing == cards_.end() && cards_.size() >= kMaxActivePluginCards) {
        if (outError) *outError = "活跃扩展卡片数量已达上限";
        return false;
    }

    payload.createdAtMs = (existing != cards_.end()) ? existing->second.createdAtMs : nowMs;
    payload.updatedAtMs = nowMs;
    payload.expiresAtMs = nowMs + static_cast<std::int64_t>(payload.ttlSeconds) * 1000LL;
    cards_.insert_or_assign(key, std::move(payload));
    return true;
}

bool PluginCardRegistry::removeCard(std::string_view pluginId, std::string_view cardId) {
    return cards_.erase(cardKey(pluginId, cardId)) > 0;
}

std::size_t PluginCardRegistry::removeCardsByPlugin(std::string_view pluginId) {
    return std::erase_if(cards_, [&](const auto& kv) { return kv.second.pluginId == pluginId; });
}

std::size_t PluginCardRegistry::expireCards(std::int64_t nowMs) {
    return std::erase_if(cards_, [nowMs](const auto& kv) { return kv.second.expiresAtMs <= nowMs; });
}

std::optional<PluginActionEvent> PluginCardRegistry::triggerAction(std::string_view pluginId, std::string_view cardId,
                                                                   std::string_view actionId, std::int64_t nowMs,
                                                                   std::string payload, std::string* outError) {
    expireCards(nowMs);
    const auto* card = findCard(pluginId, cardId);
    if (!card) {
        if (outError) *outError = "目标扩展卡片不存在或已过期";
        return std::nullopt;
    }
    const PluginCardAction* foundAction = nullptr;
    for (const auto& act : card->actions) {
        if (act.id == actionId) {
            foundAction = &act;
            break;
        }
    }
    if (!foundAction) {
        if (outError) *outError = "扩展卡片操作按钮不存在";
        return std::nullopt;
    }
    if (!foundAction->enabled) {
        if (outError) *outError = "扩展卡片操作按钮当前已禁用";
        return std::nullopt;
    }
    PluginActionEvent evt{};
    evt.sequence = ++actionSequence_;
    evt.pluginId = std::string(pluginId);
    evt.cardId = std::string(cardId);
    evt.actionId = std::string(actionId);
    evt.payload = cleanText(payload, 512);
    evt.timestampMs = nowMs;

    if (actionEvents_.size() >= kMaxActionEventQueue) {
        actionEvents_.pop_front();
    }
    actionEvents_.push_back(evt);
    return evt;
}

std::vector<PluginManifest> PluginCardRegistry::manifests() const {
    std::vector<PluginManifest> out;
    out.reserve(manifests_.size());
    for (const auto& [id, m] : manifests_) {
        out.push_back(m);
    }
    return out;
}

const PluginManifest* PluginCardRegistry::findManifest(std::string_view pluginId) const noexcept {
    auto it = manifests_.find(std::string(pluginId));
    return it == manifests_.end() ? nullptr : &it->second;
}

std::vector<PluginCardPayload> PluginCardRegistry::activeCards() const {
    std::vector<PluginCardPayload> out;
    out.reserve(cards_.size());
    for (const auto& [k, c] : cards_) {
        out.push_back(c);
    }
    return out;
}

const PluginCardPayload* PluginCardRegistry::findCard(std::string_view pluginId,
                                                      std::string_view cardId) const noexcept {
    auto it = cards_.find(cardKey(pluginId, cardId));
    return it == cards_.end() ? nullptr : &it->second;
}

std::size_t PluginCardRegistry::activeCardCountForPlugin(std::string_view pluginId) const noexcept {
    std::size_t count = 0;
    for (const auto& [k, c] : cards_) {
        if (c.pluginId == pluginId) ++count;
    }
    return count;
}

std::vector<PluginActionEvent> PluginCardRegistry::recentActionEvents() const {
    return std::vector<PluginActionEvent>(actionEvents_.begin(), actionEvents_.end());
}

std::vector<PluginActionEvent> PluginCardRegistry::drainActionEvents() {
    std::vector<PluginActionEvent> out(actionEvents_.begin(), actionEvents_.end());
    actionEvents_.clear();
    return out;
}

std::string PluginCardRegistry::serializeSnapshotJson(std::int64_t nowMs) const {
    std::ostringstream oss;
    oss << "{\"pluginsDir\":" << jsonEscape(pathToUtf8(pluginsDir_)) << ",\"plugins\":[";
    bool firstPlugin = true;
    for (const auto& [id, m] : manifests_) {
        if (!firstPlugin) oss << ',';
        firstPlugin = false;
        oss << "{\"id\":" << jsonEscape(m.id) << ",\"name\":" << jsonEscape(m.name)
            << ",\"version\":" << jsonEscape(m.version) << ",\"author\":" << jsonEscape(m.author)
            << ",\"description\":" << jsonEscape(m.description) << ",\"entryType\":" << jsonEscape(m.entryType)
            << ",\"refreshIntervalMs\":" << m.refreshIntervalMs
            << ",\"defaultEnabled\":" << (m.defaultEnabled ? "true" : "false")
            << ",\"enabled\":" << (m.enabled ? "true" : "false") << ",\"error\":" << jsonEscape(m.error)
            << ",\"activeCardCount\":" << activeCardCountForPlugin(m.id) << ",\"permissions\":[";
        for (std::size_t i = 0; i < m.permissions.size(); ++i) {
            if (i > 0) oss << ',';
            oss << jsonEscape(m.permissions[i]);
        }
        oss << "]}";
    }
    oss << "],\"cards\":[";
    bool firstCard = true;
    for (const auto& [key, c] : cards_) {
        if (!firstCard) oss << ',';
        firstCard = false;
        const std::int64_t remMs = c.expiresAtMs > nowMs ? (c.expiresAtMs - nowMs) : 0;
        oss << "{\"cardId\":" << jsonEscape(c.cardId) << ",\"pluginId\":" << jsonEscape(c.pluginId)
            << ",\"title\":" << jsonEscape(c.title) << ",\"subtitle\":" << jsonEscape(c.subtitle)
            << ",\"badge\":" << jsonEscape(c.badge) << ",\"progress\":" << c.progress
            << ",\"accentColor\":" << jsonEscape(c.accentColor) << ",\"compactText\":" << jsonEscape(c.compactText)
            << ",\"expiresInMs\":" << remMs << ",\"actions\":[";
        for (std::size_t i = 0; i < c.actions.size(); ++i) {
            if (i > 0) oss << ',';
            const auto& act = c.actions[i];
            oss << "{\"id\":" << jsonEscape(act.id) << ",\"label\":" << jsonEscape(act.label)
                << ",\"style\":" << jsonEscape(act.style) << ",\"enabled\":" << (act.enabled ? "true" : "false") << '}';
        }
        oss << "]}";
    }
    oss << "],\"actionEvents\":[";
    for (std::size_t i = 0; i < actionEvents_.size(); ++i) {
        if (i > 0) oss << ',';
        const auto& evt = actionEvents_[i];
        oss << "{\"sequence\":" << evt.sequence << ",\"pluginId\":" << jsonEscape(evt.pluginId)
            << ",\"cardId\":" << jsonEscape(evt.cardId) << ",\"actionId\":" << jsonEscape(evt.actionId)
            << ",\"payload\":" << jsonEscape(evt.payload) << ",\"timestampMs\":" << evt.timestampMs << '}';
    }
    oss << "]}";
    return oss.str();
}

} // namespace island::plugin_cards
