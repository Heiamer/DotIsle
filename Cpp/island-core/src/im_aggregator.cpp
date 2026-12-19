#include "im_aggregator.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>

namespace island::im_aggregator {

namespace {

std::string toLowerAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

std::string trimWhitespace(std::string_view sv) {
    size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start])))
        ++start;
    size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1])))
        --end;
    return std::string(sv.substr(start, end - start));
}

bool containsCI(std::string_view hay, std::string_view needle) {
    if (hay.empty() || needle.empty() || hay.size() < needle.size()) return false;
    const std::string lowHay = toLowerAscii(hay);
    const std::string lowNeedle = toLowerAscii(needle);
    return lowHay.find(lowNeedle) != std::string::npos;
}

bool containsExactUtf8(std::string_view hay, std::string_view needle) {
    return !hay.empty() && !needle.empty() && hay.find(needle) != std::string_view::npos;
}

std::string stripExeSuffix(std::string_view token) {
    std::string s = toLowerAscii(trimWhitespace(token));
    const auto slash = s.find_last_of("\\/");
    if (slash != std::string::npos) s = s.substr(slash + 1);
    if (s.size() > 4 && s.ends_with(".exe")) s.resize(s.size() - 4);
    return s;
}

bool isExcludedNonImApp(std::string_view token) {
    if (token.empty()) return false;
    // 排除企业微信（WXWork）与 QQ 音乐 / QQ 浏览器 / QQ 输入法等非 IM 应用
    return containsCI(token, "wxwork") || containsCI(token, "wecom") || containsExactUtf8(token, "企业微信") ||
           containsCI(token, "qqmusic") || containsExactUtf8(token, "QQ音乐") || containsCI(token, "qqbrowser") ||
           containsExactUtf8(token, "QQ浏览器") || containsCI(token, "qqpinyin") || containsCI(token, "qqgame") ||
           containsCI(token, "qqpcmgr") || containsCI(token, "qqplayer");
}

ImSource classifySingleToken(std::string_view raw) noexcept {
    if (raw.empty()) return ImSource::Unknown;
    if (isExcludedNonImApp(raw)) return ImSource::Unknown;

    const std::string low = toLowerAscii(trimWhitespace(raw));
    const std::string stem = stripExeSuffix(raw);

    // 微信（WeChat / Weixin）
    if (stem == "wechat" || stem == "weixin" || containsCI(low, "wechat") || containsCI(low, "weixin") ||
        containsExactUtf8(raw, "微信")) {
        return ImSource::WeChat;
    }

    // Discord（含 PTB / Canary / Squirrel AppUserModelId）
    if (stem == "discord" || stem == "discordptb" || stem == "discordcanary" || containsCI(low, "discord")) {
        return ImSource::Discord;
    }

    // Telegram（含 Telegram Desktop / UWP / AyuGram / Kotatogram）
    if (stem == "telegram" || stem == "telegramdesktop" || stem == "ayugram" || stem == "kotatogram" ||
        containsCI(low, "telegram") || containsExactUtf8(raw, "电报")) {
        return ImSource::Telegram;
    }

    // 钉钉（DingTalk / com.alibaba.dingtalk）
    if (stem == "dingtalk" || containsCI(low, "dingtalk") || containsCI(low, "com.alibaba.dingtalk") ||
        containsExactUtf8(raw, "钉钉")) {
        return ImSource::DingTalk;
    }

    // 飞书（Feishu / Lark / com.bytedance.feishu）
    if (stem == "feishu" || stem == "lark" || low == "lark" || containsCI(low, "feishu") ||
        containsCI(low, "com.bytedance.feishu") || containsCI(low, "larksuite") || containsExactUtf8(raw, "飞书")) {
        return ImSource::Feishu;
    }

    // QQ（含 QQNT / TIM / Tencent.QQ AppUserModelId）
    if (stem == "qq" || stem == "qqnt" || stem == "tim" || low == "qq" || low == "qqnt" || low == "tim" ||
        containsCI(low, "tencent.qq") || containsCI(low, "com.tencent.qq") || containsCI(low, "qqnt") ||
        containsCI(low, "tencent.tim")) {
        return ImSource::QQ;
    }

    return ImSource::Unknown;
}

std::string makeConversationId(ImSource source, std::string_view conversation) {
    std::string key(sourceToString(source));
    key.push_back(':');
    std::string norm = trimWhitespace(conversation);
    if (norm.empty()) norm = std::string(sourceDisplayName(source));
    // 折叠连续空白，ASCII 字母转小写，保持中文 UTF-8 原样
    bool prevSpace = false;
    for (unsigned char ch : norm) {
        if (std::isspace(ch)) {
            if (!prevSpace) {
                key.push_back(' ');
                prevSpace = true;
            }
        } else {
            key.push_back(ch < 128 ? static_cast<char>(std::tolower(ch)) : static_cast<char>(ch));
            prevSpace = false;
        }
    }
    return key;
}

std::string truncateUtf8(std::string_view text, size_t maxBytes) {
    if (text.size() <= maxBytes) return std::string(text);
    size_t cut = maxBytes;
    // 避免截断 UTF-8 多字节字符中间
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0u) == 0x80u) {
        --cut;
    }
    std::string out(text.substr(0, cut));
    out += "...";
    return out;
}

// ---------- 轻量级无损 JSON 读写（不依赖 WinRT / 第三方库，保留所有未知键） ----------

struct MiniJson {
    enum class Kind { Null, Bool, Number, String, Array, Object };
    Kind kind = Kind::Null;
    bool boolVal = false;
    double numVal = 0.0;
    std::string strVal;
    std::vector<MiniJson> arrVal;
    std::vector<std::pair<std::string, MiniJson>> objVal;

    static MiniJson makeObject() {
        MiniJson j;
        j.kind = Kind::Object;
        return j;
    }
    static MiniJson makeBool(bool b) {
        MiniJson j;
        j.kind = Kind::Bool;
        j.boolVal = b;
        return j;
    }
    static MiniJson makeNumber(double n) {
        MiniJson j;
        j.kind = Kind::Number;
        j.numVal = n;
        return j;
    }

    const MiniJson* find(std::string_view key) const {
        if (kind != Kind::Object) return nullptr;
        for (const auto& [k, v] : objVal) {
            if (k == key) return &v;
        }
        return nullptr;
    }

    MiniJson* findMutable(std::string_view key) {
        if (kind != Kind::Object) return nullptr;
        for (auto& [k, v] : objVal) {
            if (k == key) return &v;
        }
        return nullptr;
    }

    void set(std::string key, MiniJson val) {
        if (kind != Kind::Object) {
            kind = Kind::Object;
            objVal.clear();
        }
        for (auto& [k, v] : objVal) {
            if (k == key) {
                v = std::move(val);
                return;
            }
        }
        objVal.emplace_back(std::move(key), std::move(val));
    }
};

class MiniJsonParser {
public:
    explicit MiniJsonParser(std::string src) : src_(std::move(src)) {
        if (src_.size() >= 3 && static_cast<unsigned char>(src_[0]) == 0xEF &&
            static_cast<unsigned char>(src_[1]) == 0xBB && static_cast<unsigned char>(src_[2]) == 0xBF) {
            pos_ = 3;
        }
    }

    std::optional<MiniJson> parse() {
        skipWs();
        auto val = parseValue(0);
        if (!val) return std::nullopt;
        skipWs();
        if (pos_ != src_.size()) return std::nullopt;
        return val;
    }

private:
    std::string src_;
    size_t pos_ = 0;

    void skipWs() {
        while (pos_ < src_.size() && std::isspace(static_cast<unsigned char>(src_[pos_])))
            ++pos_;
    }

    std::optional<MiniJson> parseValue(int depth) {
        if (depth > 64) return std::nullopt;
        skipWs();
        if (pos_ >= src_.size()) return std::nullopt;
        const char ch = src_[pos_];
        if (ch == '{') return parseObject(depth + 1);
        if (ch == '[') return parseArray(depth + 1);
        if (ch == '"') {
            auto s = parseString();
            if (!s) return std::nullopt;
            MiniJson j;
            j.kind = MiniJson::Kind::String;
            j.strVal = std::move(*s);
            return j;
        }
        if (ch == 't' && src_.substr(pos_, 4) == "true") {
            pos_ += 4;
            return MiniJson::makeBool(true);
        }
        if (ch == 'f' && src_.substr(pos_, 5) == "false") {
            pos_ += 5;
            return MiniJson::makeBool(false);
        }
        if (ch == 'n' && src_.substr(pos_, 4) == "null") {
            pos_ += 4;
            return MiniJson{};
        }
        if (ch == '-' || std::isdigit(static_cast<unsigned char>(ch))) {
            return parseNumber();
        }
        return std::nullopt;
    }

    std::optional<std::string> parseString() {
        if (pos_ >= src_.size() || src_[pos_] != '"') return std::nullopt;
        ++pos_;
        std::string out;
        while (pos_ < src_.size()) {
            const char ch = src_[pos_++];
            if (ch == '"') return out;
            if (ch == '\\') {
                if (pos_ >= src_.size()) return std::nullopt;
                const char esc = src_[pos_++];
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
                    if (pos_ + 4 > src_.size()) return std::nullopt;
                    uint32_t cp = 0;
                    for (int i = 0; i < 4; ++i) {
                        const char hc = src_[pos_++];
                        cp <<= 4;
                        if (hc >= '0' && hc <= '9')
                            cp |= static_cast<uint32_t>(hc - '0');
                        else if (hc >= 'a' && hc <= 'f')
                            cp |= static_cast<uint32_t>(hc - 'a' + 10);
                        else if (hc >= 'A' && hc <= 'F')
                            cp |= static_cast<uint32_t>(hc - 'A' + 10);
                        else
                            return std::nullopt;
                    }
                    if (cp <= 0x7Fu) {
                        out.push_back(static_cast<char>(cp));
                    } else if (cp <= 0x7FFu) {
                        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
                        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
                    } else {
                        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
                        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
                    }
                    break;
                }
                default:
                    return std::nullopt;
                }
            } else {
                out.push_back(ch);
            }
        }
        return std::nullopt;
    }

    std::optional<MiniJson> parseNumber() {
        const size_t start = pos_;
        if (src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) return std::nullopt;
        while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_])))
            ++pos_;
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) return std::nullopt;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_])))
                ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || !std::isdigit(static_cast<unsigned char>(src_[pos_]))) return std::nullopt;
            while (pos_ < src_.size() && std::isdigit(static_cast<unsigned char>(src_[pos_])))
                ++pos_;
        }
        try {
            const double num = std::stod(std::string(src_.substr(start, pos_ - start)));
            return MiniJson::makeNumber(num);
        } catch (...) {
            return std::nullopt;
        }
    }

    std::optional<MiniJson> parseArray(int depth) {
        ++pos_; // '['
        MiniJson arr;
        arr.kind = MiniJson::Kind::Array;
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            return arr;
        }
        while (pos_ < src_.size()) {
            auto elem = parseValue(depth);
            if (!elem) return std::nullopt;
            arr.arrVal.push_back(std::move(*elem));
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < src_.size() && src_[pos_] == ']') {
                ++pos_;
                return arr;
            }
            return std::nullopt;
        }
        return std::nullopt;
    }

    std::optional<MiniJson> parseObject(int depth) {
        ++pos_; // '{'
        MiniJson obj = MiniJson::makeObject();
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return obj;
        }
        while (pos_ < src_.size()) {
            skipWs();
            auto key = parseString();
            if (!key) return std::nullopt;
            skipWs();
            if (pos_ >= src_.size() || src_[pos_] != ':') return std::nullopt;
            ++pos_;
            auto val = parseValue(depth);
            if (!val) return std::nullopt;
            obj.set(std::move(*key), std::move(*val));
            skipWs();
            if (pos_ < src_.size() && src_[pos_] == ',') {
                ++pos_;
                continue;
            }
            if (pos_ < src_.size() && src_[pos_] == '}') {
                ++pos_;
                return obj;
            }
            return std::nullopt;
        }
        return std::nullopt;
    }
};

void escapeJsonString(std::string_view s, std::string& out) {
    out.push_back('"');
    for (unsigned char ch : s) {
        switch (ch) {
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
            if (ch < 0x20u) {
                char buf[7];
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(ch));
                out += buf;
            } else {
                out.push_back(static_cast<char>(ch));
            }
            break;
        }
    }
    out.push_back('"');
}

void writeMiniJson(const MiniJson& j, std::string& out, int indent) {
    const auto pad = [&](int lvl) { out.append(static_cast<size_t>(lvl * 2), ' '); };
    switch (j.kind) {
    case MiniJson::Kind::Null:
        out += "null";
        break;
    case MiniJson::Kind::Bool:
        out += j.boolVal ? "true" : "false";
        break;
    case MiniJson::Kind::Number: {
        if (std::isfinite(j.numVal) && std::floor(j.numVal) == j.numVal &&
            std::fabs(j.numVal) < static_cast<double>(std::numeric_limits<int64_t>::max() / 2)) {
            out += std::to_string(static_cast<int64_t>(j.numVal));
        } else {
            std::ostringstream oss;
            oss << j.numVal;
            out += oss.str();
        }
        break;
    }
    case MiniJson::Kind::String:
        escapeJsonString(j.strVal, out);
        break;
    case MiniJson::Kind::Array:
        if (j.arrVal.empty()) {
            out += "[]";
            break;
        }
        out += "[\n";
        for (size_t i = 0; i < j.arrVal.size(); ++i) {
            pad(indent + 1);
            writeMiniJson(j.arrVal[i], out, indent + 1);
            if (i + 1 < j.arrVal.size()) out.push_back(',');
            out.push_back('\n');
        }
        pad(indent);
        out.push_back(']');
        break;
    case MiniJson::Kind::Object:
        if (j.objVal.empty()) {
            out += "{}";
            break;
        }
        out += "{\n";
        for (size_t i = 0; i < j.objVal.size(); ++i) {
            pad(indent + 1);
            escapeJsonString(j.objVal[i].first, out);
            out += ": ";
            writeMiniJson(j.objVal[i].second, out, indent + 1);
            if (i + 1 < j.objVal.size()) out.push_back(',');
            out.push_back('\n');
        }
        pad(indent);
        out.push_back('}');
        break;
    }
}

} // namespace

void ImAggregatorConfig::clamp() noexcept {
    mergeWindowSeconds = std::clamp(mergeWindowSeconds, 0, 300);
}

bool ImAggregatorConfig::isSourceEnabled(ImSource source) const noexcept {
    if (!enabled) return false;
    switch (source) {
    case ImSource::WeChat:
        return wechat;
    case ImSource::QQ:
        return qq;
    case ImSource::DingTalk:
        return dingTalkEnabled;
    case ImSource::Feishu:
        return feishuEnabled;
    case ImSource::Discord:
        return discord;
    case ImSource::Telegram:
        return telegram;
    case ImSource::Unknown:
        return false;
    }
    return false;
}

std::string_view sourceToString(ImSource source) noexcept {
    switch (source) {
    case ImSource::WeChat:
        return "wechat";
    case ImSource::QQ:
        return "qq";
    case ImSource::DingTalk:
        return "dingtalk";
    case ImSource::Feishu:
        return "feishu";
    case ImSource::Discord:
        return "discord";
    case ImSource::Telegram:
        return "telegram";
    case ImSource::Unknown:
        return "unknown";
    }
    return "unknown";
}

ImSource sourceFromString(std::string_view text) noexcept {
    return classifySingleToken(text);
}

std::string_view sourceDisplayName(ImSource source) noexcept {
    switch (source) {
    case ImSource::WeChat:
        return "微信";
    case ImSource::QQ:
        return "QQ";
    case ImSource::DingTalk:
        return "钉钉";
    case ImSource::Feishu:
        return "飞书";
    case ImSource::Discord:
        return "Discord";
    case ImSource::Telegram:
        return "Telegram";
    case ImSource::Unknown:
        return "未知";
    }
    return "未知";
}

std::vector<std::string> sourceProcessHints(ImSource source) {
    switch (source) {
    case ImSource::WeChat:
        return {"WeChat", "Weixin"};
    case ImSource::QQ:
        return {"QQ", "QQNT", "TIM"};
    case ImSource::DingTalk:
        return {"DingTalk"};
    case ImSource::Feishu:
        return {"Feishu", "Lark"};
    case ImSource::Discord:
        return {"Discord", "DiscordPTB", "DiscordCanary"};
    case ImSource::Telegram:
        return {"Telegram", "TelegramDesktop", "AyuGram", "Kotatogram"};
    case ImSource::Unknown:
        return {};
    }
    return {};
}

std::vector<std::string> sourceTitleHints(ImSource source) {
    switch (source) {
    case ImSource::WeChat:
        return {"微信", "WeChat", "Weixin"};
    case ImSource::QQ:
        return {"QQ", "TIM"};
    case ImSource::DingTalk:
        return {"钉钉", "DingTalk"};
    case ImSource::Feishu:
        return {"飞书", "Feishu", "Lark"};
    case ImSource::Discord:
        return {"Discord"};
    case ImSource::Telegram:
        return {"Telegram"};
    case ImSource::Unknown:
        return {};
    }
    return {};
}

ImSource identifySource(std::string_view appId, std::string_view appName, std::string_view processName) noexcept {
    if (isExcludedNonImApp(appId) || isExcludedNonImApp(appName) || isExcludedNonImApp(processName)) {
        return ImSource::Unknown;
    }
    if (const auto s = classifySingleToken(processName); s != ImSource::Unknown) return s;
    if (const auto s = classifySingleToken(appId); s != ImSource::Unknown) return s;
    if (const auto s = classifySingleToken(appName); s != ImSource::Unknown) return s;
    return ImSource::Unknown;
}

std::pair<std::string, std::string> splitConversationAndBody(std::string_view rawTitle, std::string_view rawBody,
                                                             ImSource source) {
    std::string title = trimWhitespace(rawTitle);
    std::string body = trimWhitespace(rawBody);

    // 若通知文本已按 "会话名 · 正文" 拼接（例如 Windows Toast binding），拆出首段作为会话/发送者
    constexpr std::string_view kMiddleDot = " · ";
    if (!body.empty()) {
        if (const auto pos = body.find(kMiddleDot); pos != std::string::npos) {
            std::string head = trimWhitespace(std::string_view(body).substr(0, pos));
            std::string tail = trimWhitespace(std::string_view(body).substr(pos + kMiddleDot.size()));
            if (!head.empty() && !tail.empty()) {
                return {std::move(head), std::move(tail)};
            }
        }
    }

    const std::string_view srcName = sourceDisplayName(source);
    if (!title.empty() && !containsCI(title, sourceToString(source)) && title != srcName) {
        return {std::move(title), body.empty() ? "收到一条新消息" : std::move(body)};
    }
    return {std::string(srcName), body.empty() ? "收到一条新消息" : std::move(body)};
}

std::string formatDisplayPreview(const ImConversation& conv, bool privacyMode) {
    if (privacyMode) {
        if (conv.unreadCount > 0) {
            return std::to_string(conv.unreadCount) + " 条未读消息（隐私保护）";
        }
        return "新消息（隐私保护）";
    }
    if (conv.latestPreview.empty()) {
        return "收到一条新消息";
    }
    return truncateUtf8(conv.latestPreview, 120);
}

bool loadConfigFromSettingsJson(const std::filesystem::path& settingsPath, ImAggregatorConfig& outConfig) {
    std::ifstream in(settingsPath, std::ios::binary);
    if (!in.is_open()) return false;
    std::ostringstream ss;
    ss << in.rdbuf();
    MiniJsonParser parser(ss.str());
    auto root = parser.parse();
    if (!root || root->kind != MiniJson::Kind::Object) return false;
    const MiniJson* obj = root->find("ImAggregator");
    if (!obj || obj->kind != MiniJson::Kind::Object) return true;

    auto readBool = [&](std::string_view key, bool& dst) {
        if (const auto* v = obj->find(key); v && v->kind == MiniJson::Kind::Bool) {
            dst = v->boolVal;
        }
    };
    readBool("enabled", outConfig.enabled);
    readBool("wechat", outConfig.wechat);
    readBool("qq", outConfig.qq);
    readBool("dingtalk", outConfig.dingTalkEnabled);
    readBool("dingTalkEnabled", outConfig.dingTalkEnabled);
    readBool("feishu", outConfig.feishuEnabled);
    readBool("feishuEnabled", outConfig.feishuEnabled);
    readBool("discord", outConfig.discord);
    readBool("telegram", outConfig.telegram);
    readBool("privacyMode", outConfig.privacyMode);
    readBool("uiaBodyCapture", outConfig.uiaBodyCapture);
    if (const auto* v = obj->find("mergeWindowSeconds"); v && v->kind == MiniJson::Kind::Number) {
        outConfig.mergeWindowSeconds = static_cast<int>(std::lround(v->numVal));
    }
    outConfig.clamp();
    return true;
}

bool saveConfigToSettingsJson(const std::filesystem::path& settingsPath, const ImAggregatorConfig& config) {
    ImAggregatorConfig clamped = config;
    clamped.clamp();

    MiniJson root = MiniJson::makeObject();
    if (std::filesystem::exists(settingsPath)) {
        std::ifstream in(settingsPath, std::ios::binary);
        if (in.is_open()) {
            std::ostringstream ss;
            ss << in.rdbuf();
            MiniJsonParser parser(ss.str());
            if (auto parsed = parser.parse(); parsed && parsed->kind == MiniJson::Kind::Object) {
                root = std::move(*parsed);
            }
        }
    }

    MiniJson imObj = MiniJson::makeObject();
    if (const MiniJson* existing = root.find("ImAggregator"); existing && existing->kind == MiniJson::Kind::Object) {
        imObj = *existing;
    }
    imObj.set("enabled", MiniJson::makeBool(clamped.enabled));
    imObj.set("wechat", MiniJson::makeBool(clamped.wechat));
    imObj.set("qq", MiniJson::makeBool(clamped.qq));
    imObj.set("dingTalkEnabled", MiniJson::makeBool(clamped.dingTalkEnabled));
    imObj.set("feishuEnabled", MiniJson::makeBool(clamped.feishuEnabled));
    imObj.set("discord", MiniJson::makeBool(clamped.discord));
    imObj.set("telegram", MiniJson::makeBool(clamped.telegram));
    imObj.set("mergeWindowSeconds", MiniJson::makeNumber(static_cast<double>(clamped.mergeWindowSeconds)));
    imObj.set("privacyMode", MiniJson::makeBool(clamped.privacyMode));
    imObj.set("uiaBodyCapture", MiniJson::makeBool(clamped.uiaBodyCapture));
    root.set("ImAggregator", std::move(imObj));

    std::error_code ec;
    if (settingsPath.has_parent_path()) {
        std::filesystem::create_directories(settingsPath.parent_path(), ec);
    }
    std::string serialized;
    writeMiniJson(root, serialized, 0);
    serialized.push_back('\n');

    auto tmpPath = settingsPath;
    tmpPath += ".tmp";
    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (!out.is_open()) return false;
        out.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));
        out.flush();
        if (!out.good()) return false;
    }
    std::filesystem::rename(tmpPath, settingsPath, ec);
    if (ec) {
        std::error_code rmEc;
        std::filesystem::remove(settingsPath, rmEc);
        ec.clear();
        std::filesystem::rename(tmpPath, settingsPath, ec);
        if (ec) {
            std::filesystem::remove(tmpPath, rmEc);
            return false;
        }
    }
    return true;
}

void ImAggregator::setConfig(const ImAggregatorConfig& config) {
    ImAggregatorConfig next = config;
    next.clamp();
    if (next == config_) return;
    config_ = next;
    ++revision_;
}

void ImAggregator::setWindowFocusAdapter(std::shared_ptr<ai_session::IWindowFocusAdapter> adapter) {
    windowFocusAdapter_ = std::move(adapter);
}

IngestResult ImAggregator::ingest(const ImMessageInput& input) {
    IngestResult res{};
    ImSource src = input.source;
    if (src == ImSource::Unknown) {
        src = identifySource(input.appId, input.appName, input.processName);
    }
    res.source = src;
    if (!config_.isSourceEnabled(src)) {
        res.accepted = false;
        return res;
    }

    std::string convName = trimWhitespace(input.conversation);
    std::string preview = trimWhitespace(input.body);
    if (convName.empty()) {
        auto [parsedConv, parsedBody] = splitConversationAndBody(input.title, input.body, src);
        convName = std::move(parsedConv);
        if (preview.empty() || preview == input.body) {
            preview = std::move(parsedBody);
        }
    }
    if (convName.empty()) convName = std::string(sourceDisplayName(src));
    if (preview.empty()) preview = "收到一条新消息";

    const std::string convId = makeConversationId(src, convName);
    auto& conv = conversations_[convId];
    const bool isNew = conv.id.empty();
    if (isNew) {
        conv.id = convId;
        conv.source = src;
        conv.sourceKey = std::string(sourceToString(src));
        conv.sourceLabel = std::string(sourceDisplayName(src));
        conv.conversation = convName;
    } else if (!convName.empty()) {
        conv.conversation = convName;
    }

    conv.unreadCount += 1;
    conv.latestPreview = preview;
    if (input.timestampSec > 0) {
        conv.latestTimestampSec = std::max(conv.latestTimestampSec, input.timestampSec);
    }
    if (input.pid != 0) conv.pid = input.pid;
    if (input.hwnd != 0) conv.hwnd = input.hwnd;

    const int windowSec = config_.mergeWindowSeconds;
    const bool inBurstWindow = !isNew && windowSec > 0 && conv.lastPopupTimestampSec > 0 &&
                               input.timestampSec >= conv.lastPopupTimestampSec &&
                               (input.timestampSec - conv.lastPopupTimestampSec) < windowSec;
    if (inBurstWindow) {
        conv.burstMergedCount += 1;
        res.mergedInBurst = true;
        res.shouldPopup = false;
    } else {
        conv.burstMergedCount = 0;
        conv.lastPopupTimestampSec = input.timestampSec;
        res.mergedInBurst = false;
        res.shouldPopup = true;
    }

    conv.displayPreview = formatDisplayPreview(conv, config_.privacyMode);
    pruneIfNeeded();
    ++revision_;

    res.accepted = true;
    res.conversationId = convId;
    res.conversationUnread = conv.unreadCount;
    res.totalUnread = totalUnread();
    res.displayPreview = conv.displayPreview;
    return res;
}

bool ImAggregator::markConversationRead(std::string_view conversationId) {
    auto it = conversations_.find(conversationId);
    if (it == conversations_.end() || it->second.unreadCount == 0) return false;
    it->second.unreadCount = 0;
    it->second.burstMergedCount = 0;
    it->second.displayPreview = formatDisplayPreview(it->second, config_.privacyMode);
    ++revision_;
    return true;
}

bool ImAggregator::markAllRead() {
    bool changed = false;
    for (auto& [_, conv] : conversations_) {
        if (conv.unreadCount > 0) {
            conv.unreadCount = 0;
            conv.burstMergedCount = 0;
            conv.displayPreview = formatDisplayPreview(conv, config_.privacyMode);
            changed = true;
        }
    }
    if (changed) ++revision_;
    return changed;
}

bool ImAggregator::removeConversation(std::string_view conversationId) {
    auto it = conversations_.find(conversationId);
    if (it == conversations_.end()) return false;
    conversations_.erase(it);
    ++revision_;
    return true;
}

size_t ImAggregator::clearRead() {
    size_t removed = 0;
    for (auto it = conversations_.begin(); it != conversations_.end();) {
        if (it->second.unreadCount == 0) {
            it = conversations_.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    if (removed > 0) ++revision_;
    return removed;
}

bool ImAggregator::clearAll() {
    if (conversations_.empty()) return false;
    conversations_.clear();
    ++revision_;
    return true;
}

ai_session::WindowFocusResult ImAggregator::focusConversation(std::string_view conversationId) const {
    auto it = conversations_.find(conversationId);
    if (it == conversations_.end()) {
        // 兼容直接传入来源名（如 "wechat" / "qq" / "discord" / "telegram"）
        if (const auto src = sourceFromString(conversationId); src != ImSource::Unknown) {
            return focusSource(src);
        }
        ai_session::WindowFocusResult res{};
        res.error = "未找到对应的 IM 会话";
        return res;
    }

    if (!windowFocusAdapter_) {
        ai_session::WindowFocusResult res{};
        res.error = "窗口回跳适配器未初始化（当前环境不支持激活窗口）";
        return res;
    }

    const auto& conv = it->second;
    ai_session::WindowFocusRequest req{};
    req.sessionId = conv.id;
    req.pid = conv.pid;
    req.hwnd = conv.hwnd;
    req.source = conv.sourceKey;
    req.title = conv.conversation;
    req.workspace = conv.sourceLabel;
    req.processNames = sourceProcessHints(conv.source);

    auto result = windowFocusAdapter_->focusWindow(req);
    if (!result.success && result.error.empty()) {
        result.error = "未找到运行中的 " + conv.sourceLabel + " 窗口";
    }
    return result;
}

ai_session::WindowFocusResult ImAggregator::focusSource(ImSource source, std::string_view conversationHint) const {
    ai_session::WindowFocusResult res{};
    if (source == ImSource::Unknown) {
        res.error = "未知的 IM 来源，无法回跳窗口";
        return res;
    }
    if (!windowFocusAdapter_) {
        res.error = "窗口回跳适配器未初始化（当前环境不支持激活窗口）";
        return res;
    }

    ai_session::WindowFocusRequest req{};
    req.source = std::string(sourceToString(source));
    req.workspace = std::string(sourceDisplayName(source));
    req.title = conversationHint.empty() ? std::string(sourceDisplayName(source)) : std::string(conversationHint);
    req.processNames = sourceProcessHints(source);

    auto result = windowFocusAdapter_->focusWindow(req);
    if (!result.success && result.error.empty()) {
        result.error = "未找到运行中的 " + std::string(sourceDisplayName(source)) + " 窗口";
    }
    return result;
}

ImSnapshot ImAggregator::buildSnapshot() const {
    ImSnapshot snap{};
    snap.config = config_;
    snap.privacyMode = config_.privacyMode;
    snap.conversations.reserve(conversations_.size());

    for (const auto& [_, conv] : conversations_) {
        ImConversation copy = conv;
        copy.displayPreview = formatDisplayPreview(copy, config_.privacyMode);
        if (copy.unreadCount > 0) {
            snap.totalUnread += copy.unreadCount;
            snap.unreadConversationCount += 1;
            switch (copy.source) {
            case ImSource::WeChat:
                snap.wechatUnread += copy.unreadCount;
                break;
            case ImSource::QQ:
                snap.qqUnread += copy.unreadCount;
                break;
            case ImSource::DingTalk:
                snap.dingTalkUnread += copy.unreadCount;
                break;
            case ImSource::Feishu:
                snap.feishuUnread += copy.unreadCount;
                break;
            case ImSource::Discord:
                snap.discordUnread += copy.unreadCount;
                break;
            case ImSource::Telegram:
                snap.telegramUnread += copy.unreadCount;
                break;
            case ImSource::Unknown:
                break;
            }
        }
        snap.conversations.push_back(std::move(copy));
    }

    std::sort(snap.conversations.begin(), snap.conversations.end(),
              [](const ImConversation& a, const ImConversation& b) {
                  const bool aUnread = a.unreadCount > 0;
                  const bool bUnread = b.unreadCount > 0;
                  if (aUnread != bUnread) return aUnread;
                  if (a.latestTimestampSec != b.latestTimestampSec) {
                      return a.latestTimestampSec > b.latestTimestampSec;
                  }
                  return a.id < b.id;
              });

    return snap;
}

std::optional<ImConversation> ImAggregator::findConversation(std::string_view conversationId) const {
    auto it = conversations_.find(conversationId);
    if (it == conversations_.end()) return std::nullopt;
    ImConversation copy = it->second;
    copy.displayPreview = formatDisplayPreview(copy, config_.privacyMode);
    return copy;
}

uint32_t ImAggregator::totalUnread() const noexcept {
    uint32_t sum = 0;
    for (const auto& [_, conv] : conversations_) {
        sum += conv.unreadCount;
    }
    return sum;
}

void ImAggregator::pruneIfNeeded() {
    while (conversations_.size() > kMaxConversations) {
        // 优先淘汰最早的已读会话；若全未读则淘汰最早的会话
        auto victim = conversations_.end();
        for (auto it = conversations_.begin(); it != conversations_.end(); ++it) {
            if (victim == conversations_.end()) {
                victim = it;
                continue;
            }
            const bool curRead = it->second.unreadCount == 0;
            const bool vicRead = victim->second.unreadCount == 0;
            if (curRead != vicRead) {
                if (curRead) victim = it;
            } else if (it->second.latestTimestampSec < victim->second.latestTimestampSec) {
                victim = it;
            }
        }
        if (victim == conversations_.end()) break;
        conversations_.erase(victim);
    }
}

} // namespace island::im_aggregator
