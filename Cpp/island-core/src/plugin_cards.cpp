#include "plugin_cards.h"
#include "pe_and_int_guard.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <limits>
#include <map>
#include <variant>

namespace island::plugin_cards {
namespace {

// Minimal strict RFC 8259 UTF-8 JSON parser (portable C++23, zero external deps).
struct JsonNode;
using JsonArray = std::vector<JsonNode>;
using JsonObject = std::map<std::string, JsonNode>;

struct JsonNode {
    std::variant<std::nullptr_t, bool, double, std::string, JsonArray, JsonObject> value = nullptr;

    bool isObject() const { return std::holds_alternative<JsonObject>(value); }
    bool isArray() const { return std::holds_alternative<JsonArray>(value); }
    bool isString() const { return std::holds_alternative<std::string>(value); }
    bool isNumber() const { return std::holds_alternative<double>(value); }
    bool isBool() const { return std::holds_alternative<bool>(value); }

    const JsonObject& asObject() const { return std::get<JsonObject>(value); }
    const JsonArray& asArray() const { return std::get<JsonArray>(value); }
    const std::string& asString() const { return std::get<std::string>(value); }
    double asNumber() const { return std::get<double>(value); }
    bool asBool() const { return std::get<bool>(value); }
};

class JsonParser {
public:
    explicit JsonParser(const std::string& input) : s_(input) {}

    bool parse(JsonNode& out) {
        if (s_.size() >= 3 && static_cast<unsigned char>(s_[0]) == 0xEF &&
            static_cast<unsigned char>(s_[1]) == 0xBB && static_cast<unsigned char>(s_[2]) == 0xBF) {
            pos_ = 3;
        }
        skipWs();
        if (!parseValue(out, 0)) return false;
        skipWs();
        return pos_ == s_.size();
    }

private:
    static constexpr int kMaxDepth = 16;
    const std::string& s_;
    std::size_t pos_ = 0;

    void skipWs() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\r' || s_[pos_] == '\n')) {
            ++pos_;
        }
    }

    bool parseValue(JsonNode& out, int depth) {
        if (depth > kMaxDepth || pos_ >= s_.size()) return false;
        const char ch = s_[pos_];
        if (ch == '{') return parseObject(out, depth + 1);
        if (ch == '[') return parseArray(out, depth + 1);
        if (ch == '"') {
            std::string str;
            if (!parseString(str)) return false;
            out.value = std::move(str);
            return true;
        }
        if (ch == 't') {
            if (s_.compare(pos_, 4, "true") != 0) return false;
            pos_ += 4;
            out.value = true;
            return true;
        }
        if (ch == 'f') {
            if (s_.compare(pos_, 5, "false") != 0) return false;
            pos_ += 5;
            out.value = false;
            return true;
        }
        if (ch == 'n') {
            if (s_.compare(pos_, 4, "null") != 0) return false;
            pos_ += 4;
            out.value = nullptr;
            return true;
        }
        if (ch == '-' || (ch >= '0' && ch <= '9')) return parseNumber(out);
        return false;
    }

    bool parseObject(JsonNode& out, int depth) {
        ++pos_; // '{'
        JsonObject obj;
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            out.value = std::move(obj);
            return true;
        }
        while (pos_ < s_.size()) {
            skipWs();
            if (pos_ >= s_.size() || s_[pos_] != '"') return false;
            std::string key;
            if (!parseString(key)) return false;
            skipWs();
            if (pos_ >= s_.size() || s_[pos_] != ':') return false;
            ++pos_;
            skipWs();
            JsonNode val;
            if (!parseValue(val, depth)) return false;
            obj[std::move(key)] = std::move(val);
            skipWs();
            if (pos_ >= s_.size()) return false;
            if (s_[pos_] == '}') {
                ++pos_;
                out.value = std::move(obj);
                return true;
            }
            if (s_[pos_] != ',') return false;
            ++pos_;
        }
        return false;
    }

    bool parseArray(JsonNode& out, int depth) {
        ++pos_; // '['
        JsonArray arr;
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == ']') {
            ++pos_;
            out.value = std::move(arr);
            return true;
        }
        while (pos_ < s_.size()) {
            skipWs();
            JsonNode val;
            if (!parseValue(val, depth)) return false;
            arr.push_back(std::move(val));
            skipWs();
            if (pos_ >= s_.size()) return false;
            if (s_[pos_] == ']') {
                ++pos_;
                out.value = std::move(arr);
                return true;
            }
            if (s_[pos_] != ',') return false;
            ++pos_;
        }
        return false;
    }

    static void appendUtf8(std::string& dst, std::uint32_t cp) {
        if (cp <= 0x7F) {
            dst.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            dst.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            dst.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0x10FFFF) {
            dst.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            dst.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    bool parseHex4(std::uint32_t& out) {
        if (pos_ + 4 > s_.size()) return false;
        out = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = s_[pos_++];
            out <<= 4;
            if (c >= '0' && c <= '9') out |= static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') out |= static_cast<std::uint32_t>(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') out |= static_cast<std::uint32_t>(10 + c - 'A');
            else return false;
        }
        return true;
    }

    bool parseString(std::string& out) {
        ++pos_; // '"'
        out.clear();
        while (pos_ < s_.size()) {
            const unsigned char ch = static_cast<unsigned char>(s_[pos_++]);
            if (ch == '"') return true;
            if (ch < 0x20) return false;
            if (ch != '\\') {
                out.push_back(static_cast<char>(ch));
                continue;
            }
            if (pos_ >= s_.size()) return false;
            const char esc = s_[pos_++];
            switch (esc) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                std::uint32_t cp = 0;
                if (!parseHex4(cp)) return false;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (pos_ + 2 > s_.size() || s_[pos_] != '\\' || s_[pos_ + 1] != 'u') return false;
                    pos_ += 2;
                    std::uint32_t low = 0;
                    if (!parseHex4(low) || low < 0xDC00 || low > 0xDFFF) return false;
                    cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    return false;
                }
                appendUtf8(out, cp);
                break;
            }
            default: return false;
            }
        }
        return false;
    }

    bool parseNumber(JsonNode& out) {
        const std::size_t start = pos_;
        if (s_[pos_] == '-') ++pos_;
        if (pos_ >= s_.size()) return false;
        if (s_[pos_] == '0') {
            ++pos_;
        } else if (s_[pos_] >= '1' && s_[pos_] <= '9') {
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        } else {
            return false;
        }
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') return false;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') return false;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        try {
            const double val = std::stod(s_.substr(start, pos_ - start));
            if (!std::isfinite(val)) return false;
            out.value = val;
            return true;
        } catch (...) {
            return false;
        }
    }
};

std::string sanitizeText(const std::string& input, std::size_t maxCodePoints) {
    std::string cleaned;
    cleaned.reserve(input.size());
    std::size_t count = 0;
    std::size_t i = 0;
    while (i < input.size() && count < maxCodePoints) {
        const unsigned char c = static_cast<unsigned char>(input[i]);
        if (c < 0x20 || c == 0x7F) {
            ++i;
            continue;
        }
        std::size_t len = 1;
        if ((c & 0x80) == 0) len = 1;
        else if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        else {
            ++i;
            continue;
        }
        if (i + len > input.size()) break;
        cleaned.append(input, i, len);
        i += len;
        ++count;
    }
    while (!cleaned.empty() && cleaned.front() == ' ') cleaned.erase(cleaned.begin());
    while (!cleaned.empty() && cleaned.back() == ' ') cleaned.pop_back();
    return cleaned;
}

bool readBoundedFile(const std::filesystem::path& path, std::size_t maxBytes, std::string& out, bool& tooLarge) {
    tooLarge = false;
    out.clear();
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) return false;
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    // 直接按 maxBytes + 1 读取，避免先 file_size 再 read 的 TOCTOU 竞态
    std::string buf(maxBytes + 1, '\0');
    file.read(buf.data(), static_cast<std::streamsize>(maxBytes + 1));
    if (file.bad()) return false;
    const auto readCount = static_cast<std::size_t>(file.gcount());
    if (readCount > maxBytes) {
        tooLarge = true;
        return false;
    }
    buf.resize(readCount);
    out = std::move(buf);
    return true;
}

const JsonNode* lookup(const JsonObject& obj, const std::string& key) {
    auto it = obj.find(key);
    return it == obj.end() ? nullptr : &it->second;
}

bool isValidVersion(const std::string& v) {
    if (v.empty() || v.size() > kMaxVersionLength) return false;
    for (char ch : v) {
        const bool ok = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') ||
            (ch >= 'A' && ch <= 'Z') || ch == '.' || ch == '-' || ch == '+';
        if (!ok) return false;
    }
    return v.front() >= '0' && v.front() <= '9';
}

} // namespace

bool isValidPluginId(const std::string& id) {
    if (id.empty() || id.size() > kMaxIdLength) return false;
    const char first = id.front();
    if (!((first >= 'a' && first <= 'z') || (first >= '0' && first <= '9'))) return false;
    if (id.back() == '.' || id.find("..") != std::string::npos) return false;
    for (char ch : id) {
        const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
            ch == '.' || ch == '_' || ch == '-';
        if (!ok) return false;
    }
    return true;
}

bool isValidRelativeDataFile(const std::string& filename) {
    if (filename.empty() || filename.size() > 64) return false;
    if (filename.find("..") != std::string::npos) return false;
    if (filename.find('/') != std::string::npos || filename.find('\\') != std::string::npos) return false;
    if (filename.find(':') != std::string::npos || filename.find('\0') != std::string::npos) return false;
    if (!filename.ends_with(".json") || filename.size() <= 5) return false;
    for (char ch : filename) {
        const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == '-';
        if (!ok) return false;
    }
    return true;
}

std::filesystem::path utf8ToPath(const std::string& utf8) {
    if (utf8.empty()) return {};
    std::u8string u8(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size());
    return std::filesystem::path(u8);
}

std::string pathToUtf8(const std::filesystem::path& path) {
    if (path.empty()) return {};
    auto u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

bool isSafeDirectoryPath(const std::string& path) {
    if (path.empty()) return true;
    if (path.size() > kMaxDirectoryLength) return false;
    if (path.find("..") != std::string::npos) return false;
    if (path.starts_with("\\\\") || path.starts_with("//")) return false;
    for (unsigned char ch : path) {
        if (ch < 0x20 || ch == 0x7F) return false;
    }
    // 拦截 NTFS ADS（除驱动器盘符位置 1 的 ':' 之外不允许出现冒号）
    const auto colonPos = path.find(':');
    if (colonPos != std::string::npos) {
        if (colonPos != 1 || !std::isalpha(static_cast<unsigned char>(path[0])) || path.find(':', 2) != std::string::npos) {
            return false;
        }
        if (path.size() < 3 || (path[2] != '\\' && path[2] != '/')) return false;
    }
    // 禁止指向 Windows 核心系统目录
    std::string lower = path;
    for (char& ch : lower) {
        if (ch == '/') ch = '\\';
        else ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    if (lower.find("\\windows\\system32") != std::string::npos ||
        lower.find("\\windows\\syswow64") != std::string::npos ||
        lower == "c:\\windows" || lower == "c:\\windows\\") {
        return false;
    }
    return true;
}

bool isValidHexColor(const std::string& color) {
    if (color.empty()) return true;
    if (color.size() != 7 || color[0] != '#') return false;
    for (std::size_t i = 1; i < 7; ++i) {
        if (!std::isxdigit(static_cast<unsigned char>(color[i]))) return false;
    }
    return true;
}

bool isAllowedIcon(const std::string& icon) {
    if (icon.empty()) return true;
    static const std::vector<std::string> kIcons = {
        "check", "info", "warning", "error", "bell", "star", "heart",
        "timer", "calendar", "weather", "battery", "code", "rocket",
        "sync", "music", "mail", "home", "link", "folder"
    };
    return std::find(kIcons.begin(), kIcons.end(), icon) != kIcons.end();
}

Config sanitizeConfig(const Config& raw) {
    Config out;
    out.enabled = raw.enabled;
    out.directory = isSafeDirectoryPath(raw.directory) ? raw.directory : "";
    out.maxCards = std::clamp(raw.maxCards, 1, static_cast<int>(kMaxCardsLimit));
    out.refreshIntervalMs = std::clamp(raw.refreshIntervalMs, 500, 60000);
    return out;
}

bool parseManifestJson(const std::string& jsonText, const std::string& expectedDirId, Manifest& out, Diagnostic& errorOut) {
    out = {};
    errorOut = {expectedDirId, "", ""};
    if (jsonText.size() > kMaxManifestBytes) {
        errorOut = {expectedDirId, "MANIFEST_TOO_LARGE", "Plugin manifest exceeds 32 KiB limit"};
        return false;
    }

    JsonNode root;
    JsonParser parser(jsonText);
    if (!parser.parse(root) || !root.isObject()) {
        errorOut = {expectedDirId, "MANIFEST_INVALID_JSON", "Plugin manifest is not a valid JSON object"};
        return false;
    }
    const auto& obj = root.asObject();

    const auto* schemaNode = lookup(obj, "schemaVersion");
    if (!schemaNode || !schemaNode->isNumber() || schemaNode->asNumber() != static_cast<double>(kSupportedSchemaVersion)) {
        errorOut = {expectedDirId, "UNSUPPORTED_SCHEMA", "Plugin manifest requires schemaVersion == 1"};
        return false;
    }
    out.schemaVersion = kSupportedSchemaVersion;

    const auto* idNode = lookup(obj, "id");
    if (!idNode || !idNode->isString() || !isValidPluginId(idNode->asString())) {
        errorOut = {expectedDirId, "INVALID_PLUGIN_ID", "Plugin manifest id is missing or invalid"};
        return false;
    }
    out.id = idNode->asString();
    if (!expectedDirId.empty() && out.id != expectedDirId) {
        errorOut = {expectedDirId, "ID_DIRECTORY_MISMATCH", "Plugin manifest id must match directory name"};
        return false;
    }

    const auto* nameNode = lookup(obj, "name");
    if (!nameNode || !nameNode->isString()) {
        errorOut = {out.id, "MISSING_NAME", "Plugin manifest requires a name string"};
        return false;
    }
    out.name = sanitizeText(nameNode->asString(), kMaxNameLength);
    if (out.name.empty()) {
        errorOut = {out.id, "MISSING_NAME", "Plugin manifest name cannot be empty"};
        return false;
    }

    const auto* verNode = lookup(obj, "version");
    if (!verNode || !verNode->isString() || !isValidVersion(verNode->asString())) {
        errorOut = {out.id, "INVALID_VERSION", "Plugin manifest requires a valid version string"};
        return false;
    }
    out.version = verNode->asString();

    if (const auto* descNode = lookup(obj, "description")) {
        if (!descNode->isString()) {
            errorOut = {out.id, "INVALID_DESCRIPTION", "Plugin manifest description must be a string"};
            return false;
        }
        out.description = sanitizeText(descNode->asString(), kMaxSubtitleLength);
    }

    if (const auto* dataFileNode = lookup(obj, "dataFile")) {
        if (!dataFileNode->isString() || !isValidRelativeDataFile(dataFileNode->asString())) {
            errorOut = {out.id, "UNSAFE_DATA_FILE", "Plugin manifest dataFile must be a safe relative .json filename"};
            return false;
        }
        out.dataFile = dataFileNode->asString();
    } else {
        out.dataFile = "state.json";
    }

    const auto* cardNode = lookup(obj, "card");
    if (!cardNode || !cardNode->isObject()) {
        errorOut = {out.id, "MISSING_CARD_SCHEMA", "Plugin manifest requires a card object"};
        return false;
    }
    const auto& cardObj = cardNode->asObject();
    const auto* titleNode = lookup(cardObj, "title");
    if (!titleNode || !titleNode->isString()) {
        errorOut = {out.id, "MISSING_CARD_TITLE", "Plugin card requires a title string"};
        return false;
    }
    out.cardTitle = sanitizeText(titleNode->asString(), kMaxTitleLength);
    if (out.cardTitle.empty()) {
        errorOut = {out.id, "MISSING_CARD_TITLE", "Plugin card title cannot be empty"};
        return false;
    }

    if (const auto* subNode = lookup(cardObj, "subtitle")) {
        if (!subNode->isString()) {
            errorOut = {out.id, "INVALID_CARD_SUBTITLE", "Plugin card subtitle must be a string"};
            return false;
        }
        out.cardSubtitle = sanitizeText(subNode->asString(), kMaxSubtitleLength);
    }

    if (const auto* accentNode = lookup(cardObj, "accent")) {
        if (!accentNode->isString() || !isValidHexColor(accentNode->asString())) {
            errorOut = {out.id, "INVALID_ACCENT_COLOR", "Plugin card accent must be #RRGGBB"};
            return false;
        }
        out.accentColor = accentNode->asString();
    }

    if (const auto* iconNode = lookup(cardObj, "icon")) {
        if (!iconNode->isString() || !isAllowedIcon(iconNode->asString())) {
            errorOut = {out.id, "INVALID_ICON", "Plugin card icon is not in the allowed builtin icon set"};
            return false;
        }
        out.icon = iconNode->asString();
    }

    if (const auto* maxLinesNode = lookup(cardObj, "maxLines")) {
        if (!maxLinesNode->isNumber()) {
            errorOut = {out.id, "INVALID_MAX_LINES", "Plugin card maxLines must be a number"};
            return false;
        }
        const double raw = maxLinesNode->asNumber();
        if (!std::isfinite(raw) ||
            raw < static_cast<double>(std::numeric_limits<int>::min()) ||
            raw > static_cast<double>(std::numeric_limits<int>::max())) {
            errorOut = {out.id, "INVALID_MAX_LINES", "Plugin card maxLines must be a finite 32-bit integer"};
            return false;
        }
        out.maxLines = pe_int_guard::roundDoubleToInt<int>(raw, 1, static_cast<int>(kMaxLinesPerCard), 1);
    } else {
        out.maxLines = 2;
    }

    return true;
}

bool parseStateJson(const std::string& jsonText, const Manifest& manifest, Card& out, Diagnostic& errorOut) {
    out = {};
    errorOut = {manifest.id, "", ""};
    if (jsonText.size() > kMaxStateBytes) {
        errorOut = {manifest.id, "STATE_TOO_LARGE", "Plugin state file exceeds 64 KiB limit"};
        return false;
    }

    JsonNode root;
    JsonParser parser(jsonText);
    if (!parser.parse(root) || !root.isObject()) {
        errorOut = {manifest.id, "STATE_INVALID_JSON", "Plugin state file is not a valid JSON object"};
        return false;
    }
    const auto& obj = root.asObject();

    // Zero fake fallback: card MUST explicitly declare active: true.
    const auto* activeNode = lookup(obj, "active");
    if (!activeNode || !activeNode->isBool() || !activeNode->asBool()) {
        errorOut = {manifest.id, "CARD_INACTIVE", "Plugin card is not active"};
        return false;
    }

    out.pluginId = manifest.id;
    out.pluginName = manifest.name;
    out.version = manifest.version;
    out.title = manifest.cardTitle;
    out.subtitle = manifest.cardSubtitle;
    out.accentColor = manifest.accentColor;
    out.icon = manifest.icon;

    if (const auto* titleNode = lookup(obj, "title"); titleNode && titleNode->isString()) {
        auto t = sanitizeText(titleNode->asString(), kMaxTitleLength);
        if (!t.empty()) out.title = std::move(t);
    }
    if (const auto* subNode = lookup(obj, "subtitle"); subNode && subNode->isString()) {
        out.subtitle = sanitizeText(subNode->asString(), kMaxSubtitleLength);
    }
    if (const auto* valNode = lookup(obj, "value"); valNode && valNode->isString()) {
        out.value = sanitizeText(valNode->asString(), kMaxTitleLength);
    }
    if (const auto* detailNode = lookup(obj, "detail"); detailNode && detailNode->isString()) {
        out.detail = sanitizeText(detailNode->asString(), kMaxSubtitleLength);
    }

    if (const auto* linesNode = lookup(obj, "lines")) {
        if (!linesNode->isArray()) {
            errorOut = {manifest.id, "INVALID_LINES", "Plugin state lines must be an array of strings"};
            return false;
        }
        const std::size_t limit = static_cast<std::size_t>(std::clamp(manifest.maxLines, 1, static_cast<int>(kMaxLinesPerCard)));
        for (const auto& item : linesNode->asArray()) {
            if (out.lines.size() >= limit) break;
            if (!item.isString()) continue;
            auto cleaned = sanitizeText(item.asString(), kMaxLineLength);
            if (!cleaned.empty()) out.lines.push_back(std::move(cleaned));
        }
    }

    if (const auto* progressNode = lookup(obj, "progress")) {
        if (!progressNode->isNumber()) {
            errorOut = {manifest.id, "INVALID_PROGRESS", "Plugin state progress must be a number"};
            return false;
        }
        out.progress = std::clamp(progressNode->asNumber(), 0.0, 1.0);
    }

    // Require real payload content (never render empty placeholder cards).
    const bool hasContent = !out.value.empty() || !out.detail.empty() || !out.lines.empty() || out.progress.has_value();
    if (!hasContent) {
        errorOut = {manifest.id, "EMPTY_PAYLOAD", "Plugin state has no renderable content"};
        return false;
    }

    return true;
}

ScanResult scanPluginDirectory(const std::filesystem::path& rootDir, const Config& rawConfig) {
    ScanResult result;
    const Config config = sanitizeConfig(rawConfig);
    if (!config.enabled || rootDir.empty()) return result;

    std::error_code ec;
    if (!std::filesystem::exists(rootDir, ec) || !std::filesystem::is_directory(rootDir, ec)) {
        return result;
    }

    constexpr std::size_t kMaxScannedDirs = 64;
    constexpr std::size_t kMaxDiagnostics = 32;
    auto pushDiag = [&](Diagnostic d) {
        if (result.diagnostics.size() < kMaxDiagnostics) {
            result.diagnostics.push_back(std::move(d));
        }
    };

    // fail-closed：无法解析沙箱根目录规范路径时直接拒绝扫描，绝不跳过越界检查
    const auto canonicalRoot = std::filesystem::weakly_canonical(rootDir, ec);
    if (ec || canonicalRoot.empty()) {
        return result;
    }

    std::vector<std::filesystem::path> pluginDirs;
    for (const auto& entry : std::filesystem::directory_iterator(rootDir, ec)) {
        if (ec) break;
        if (pluginDirs.size() >= kMaxScannedDirs) break;
        if (entry.is_symlink(ec)) {
            pushDiag({pathToUtf8(entry.path().filename()), "SYMLINK_REJECTED", "Symlink plugin directories are not permitted"});
            ++result.rejectedPlugins;
            continue;
        }
        if (entry.is_directory(ec)) {
            pluginDirs.push_back(entry.path());
        }
    }
    std::sort(pluginDirs.begin(), pluginDirs.end());

    for (const auto& dir : pluginDirs) {
        ++result.discoveredPlugins;
        const std::string dirName = pathToUtf8(dir.filename());
        if (!isValidPluginId(dirName)) {
            pushDiag({dirName, "INVALID_DIR_NAME", "Plugin directory name is not a valid plugin id"});
            ++result.rejectedPlugins;
            continue;
        }

        const auto manifestPath = dir / "manifest.json";
        const auto canonicalManifest = std::filesystem::weakly_canonical(manifestPath, ec);
        if (ec || std::filesystem::is_symlink(manifestPath, ec)) {
            pushDiag({dirName, "SYMLINK_REJECTED", "Symlink manifest.json is not permitted"});
            ++result.rejectedPlugins;
            continue;
        }
        {
            const auto relManifest = canonicalManifest.lexically_relative(canonicalRoot);
            if (relManifest.empty() || pathToUtf8(relManifest).starts_with("..")) {
                pushDiag({dirName, "PATH_TRAVERSAL_BLOCKED", "Plugin manifest.json escapes sandbox root"});
                ++result.rejectedPlugins;
                continue;
            }
        }

        std::string manifestText;
        bool manifestTooLarge = false;
        if (!readBoundedFile(manifestPath, kMaxManifestBytes, manifestText, manifestTooLarge)) {
            pushDiag({
                dirName,
                manifestTooLarge ? "MANIFEST_TOO_LARGE" : "MANIFEST_MISSING",
                manifestTooLarge ? "Plugin manifest exceeds 32 KiB limit" : "Plugin manifest.json is missing or unreadable"
            });
            ++result.rejectedPlugins;
            continue;
        }

        Manifest manifest;
        Diagnostic diag;
        if (!parseManifestJson(manifestText, dirName, manifest, diag)) {
            pushDiag(std::move(diag));
            ++result.rejectedPlugins;
            continue;
        }

        const auto statePath = dir / utf8ToPath(manifest.dataFile);
        const auto canonicalState = std::filesystem::weakly_canonical(statePath, ec);
        if (ec || std::filesystem::is_symlink(statePath, ec)) {
            pushDiag({manifest.id, "UNSAFE_STATE_PATH", "Plugin state file path is unsafe or symlinked"});
            ++result.rejectedPlugins;
            continue;
        }
        {
            const auto rel = canonicalState.lexically_relative(canonicalRoot);
            if (rel.empty() || pathToUtf8(rel).starts_with("..")) {
                pushDiag({manifest.id, "PATH_TRAVERSAL_BLOCKED", "Plugin state file escapes sandbox root"});
                ++result.rejectedPlugins;
                continue;
            }
        }

        ++result.validPlugins;

        // If state file does not exist, treat as inactive (zero fake cards, not a hard manifest error).
        if (!std::filesystem::exists(statePath, ec)) {
            continue;
        }

        std::string stateText;
        bool stateTooLarge = false;
        if (!readBoundedFile(statePath, kMaxStateBytes, stateText, stateTooLarge)) {
            pushDiag({
                manifest.id,
                stateTooLarge ? "STATE_TOO_LARGE" : "STATE_UNREADABLE",
                stateTooLarge ? "Plugin state file exceeds 64 KiB limit" : "Plugin state file could not be read"
            });
            continue;
        }

        Card card;
        Diagnostic stateDiag;
        if (!parseStateJson(stateText, manifest, card, stateDiag)) {
            if (stateDiag.code != "CARD_INACTIVE") {
                pushDiag(std::move(stateDiag));
            }
            continue;
        }

        if (static_cast<int>(result.cards.size()) < config.maxCards) {
            result.cards.push_back(std::move(card));
        }
    }

    return result;
}

void Registry::configure(const std::filesystem::path& defaultRoot, const Config& config) {
    defaultRoot_ = defaultRoot;
    config_ = sanitizeConfig(config);
    if (!config_.directory.empty()) {
        activeRoot_ = utf8ToPath(config_.directory);
    } else {
        activeRoot_ = defaultRoot_;
    }
    nextRefreshMs_ = 0;
}

bool Registry::refresh(std::uint64_t nowMs, bool force) {
    if (!force && nowMs < nextRefreshMs_) return false;
    nextRefreshMs_ = nowMs + static_cast<std::uint64_t>(config_.refreshIntervalMs);
    auto next = scanPluginDirectory(activeRoot_, config_);
    const bool changed = (next.cards != lastResult_.cards) ||
        (next.diagnostics != lastResult_.diagnostics) ||
        (next.validPlugins != lastResult_.validPlugins) ||
        (next.rejectedPlugins != lastResult_.rejectedPlugins);
    lastResult_ = std::move(next);
    return changed;
}

} // namespace island::plugin_cards
