#include "unread_inbox.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>

namespace island::unread_inbox {
namespace {

std::string asciiLower(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

std::string trimCopy(std::string_view s) {
    size_t a = 0;
    size_t b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n'))
        ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n'))
        --b;
    return std::string(s.substr(a, b - a));
}

void appendJsonString(std::string& out, std::string_view s) {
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
                static constexpr char kHex[] = "0123456789abcdef";
                out += "\\u00";
                out.push_back(kHex[(c >> 4) & 0xF]);
                out.push_back(kHex[c & 0xF]);
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    out.push_back('"');
}

// Lightweight lossless JSON cursor for extracting/replacing "UnreadInbox" in settings.json.
struct JsonScan {
    std::string_view src;
    size_t pos = 0;

    void skipWs() {
        while (pos < src.size() && (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\r' || src[pos] == '\n'))
            ++pos;
    }

    bool consume(char ch) {
        skipWs();
        if (pos < src.size() && src[pos] == ch) {
            ++pos;
            return true;
        }
        return false;
    }

    bool parseString(std::string& out) {
        skipWs();
        if (pos >= src.size() || src[pos] != '"') return false;
        ++pos;
        out.clear();
        while (pos < src.size()) {
            char c = src[pos++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos >= src.size()) return false;
                char esc = src[pos++];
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
                    if (pos + 4 > src.size()) return false;
                    uint32_t cp = 0;
                    for (int k = 0; k < 4; ++k) {
                        char h = src[pos++];
                        cp <<= 4;
                        if (h >= '0' && h <= '9')
                            cp |= static_cast<uint32_t>(h - '0');
                        else if (h >= 'a' && h <= 'f')
                            cp |= static_cast<uint32_t>(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F')
                            cp |= static_cast<uint32_t>(h - 'A' + 10);
                        else
                            return false;
                    }
                    if (cp < 0x80) {
                        out.push_back(static_cast<char>(cp));
                    } else if (cp < 0x800) {
                        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
                        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
                    } else {
                        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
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

    bool parseBool(bool& out) {
        skipWs();
        if (src.substr(pos).starts_with("true")) {
            pos += 4;
            out = true;
            return true;
        }
        if (src.substr(pos).starts_with("false")) {
            pos += 5;
            out = false;
            return true;
        }
        return false;
    }

    bool parseInt64(int64_t& out) {
        skipWs();
        if (pos >= src.size()) return false;
        bool neg = false;
        if (src[pos] == '-') {
            neg = true;
            ++pos;
        }
        if (pos >= src.size() || src[pos] < '0' || src[pos] > '9') return false;
        int64_t val = 0;
        while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9') {
            val = val * 10 + static_cast<int64_t>(src[pos] - '0');
            ++pos;
        }
        // Skip optional fraction/exponent.
        if (pos < src.size() && src[pos] == '.') {
            ++pos;
            while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9')
                ++pos;
        }
        out = neg ? -val : val;
        return true;
    }

    bool skipValue(int depth = 0) {
        if (depth > 64) return false;
        skipWs();
        if (pos >= src.size()) return false;
        char c = src[pos];
        if (c == '"') {
            std::string tmp;
            return parseString(tmp);
        }
        if (c == '{') {
            ++pos;
            if (consume('}')) return true;
            for (;;) {
                std::string k;
                if (!parseString(k) || !consume(':')) return false;
                if (!skipValue(depth + 1)) return false;
                if (consume('}')) return true;
                if (!consume(',')) return false;
            }
        }
        if (c == '[') {
            ++pos;
            if (consume(']')) return true;
            for (;;) {
                if (!skipValue(depth + 1)) return false;
                if (consume(']')) return true;
                if (!consume(',')) return false;
            }
        }
        if (src.substr(pos).starts_with("true")) {
            pos += 4;
            return true;
        }
        if (src.substr(pos).starts_with("false")) {
            pos += 5;
            return true;
        }
        if (src.substr(pos).starts_with("null")) {
            pos += 4;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            if (c == '-') ++pos;
            if (pos >= src.size() || src[pos] < '0' || src[pos] > '9') return false;
            while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9')
                ++pos;
            if (pos < src.size() && src[pos] == '.') {
                ++pos;
                while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9')
                    ++pos;
            }
            if (pos < src.size() && (src[pos] == 'e' || src[pos] == 'E')) {
                ++pos;
                if (pos < src.size() && (src[pos] == '+' || src[pos] == '-')) ++pos;
                while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9')
                    ++pos;
            }
            return true;
        }
        return false;
    }
};

std::string serializeConfigJson(const UnreadInboxConfig& cfg) {
    UnreadInboxConfig c = cfg;
    c.clamp();
    std::string out = "{";
    out += "\"enabled\":";
    out += c.enabled ? "true" : "false";
    out += ",\"maxItems\":" + std::to_string(c.maxItems);
    out += ",\"includeIm\":";
    out += c.includeIm ? "true" : "false";
    out += ",\"includeSystem\":";
    out += c.includeSystem ? "true" : "false";
    out += ",\"includeMail\":";
    out += c.includeMail ? "true" : "false";
    out += ",\"includePlugin\":";
    out += c.includePlugin ? "true" : "false";
    out += ",\"collectDuringDnd\":";
    out += c.collectDuringDnd ? "true" : "false";
    out += ",\"mutedSources\":[";
    for (size_t i = 0; i < c.mutedSources.size(); ++i) {
        if (i > 0) out.push_back(',');
        appendJsonString(out, c.mutedSources[i]);
    }
    out += "]}";
    return out;
}

bool parseConfigObject(std::string_view objJson, UnreadInboxConfig& cfg) {
    JsonScan scan{objJson, 0};
    if (!scan.consume('{')) return false;
    if (scan.consume('}')) return true;
    for (;;) {
        std::string key;
        if (!scan.parseString(key) || !scan.consume(':')) return false;
        if (key == "enabled") {
            bool v = true;
            if (!scan.parseBool(v)) return false;
            cfg.enabled = v;
        } else if (key == "maxItems") {
            int64_t v = 100;
            if (!scan.parseInt64(v)) return false;
            cfg.maxItems = v < 0 ? 0 : static_cast<size_t>(v);
        } else if (key == "includeIm") {
            bool v = true;
            if (!scan.parseBool(v)) return false;
            cfg.includeIm = v;
        } else if (key == "includeSystem") {
            bool v = true;
            if (!scan.parseBool(v)) return false;
            cfg.includeSystem = v;
        } else if (key == "includeMail") {
            bool v = true;
            if (!scan.parseBool(v)) return false;
            cfg.includeMail = v;
        } else if (key == "includePlugin") {
            bool v = true;
            if (!scan.parseBool(v)) return false;
            cfg.includePlugin = v;
        } else if (key == "collectDuringDnd") {
            bool v = true;
            if (!scan.parseBool(v)) return false;
            cfg.collectDuringDnd = v;
        } else if (key == "mutedSources") {
            if (!scan.consume('[')) return false;
            cfg.mutedSources.clear();
            if (!scan.consume(']')) {
                for (;;) {
                    std::string s;
                    if (!scan.parseString(s)) return false;
                    s = trimCopy(s);
                    if (!s.empty()) cfg.mutedSources.push_back(std::move(s));
                    if (scan.consume(']')) break;
                    if (!scan.consume(',')) return false;
                }
            }
        } else {
            if (!scan.skipValue()) return false;
        }
        if (scan.consume('}')) break;
        if (!scan.consume(',')) return false;
    }
    cfg.clamp();
    return true;
}

} // namespace

void UnreadInboxConfig::clamp() noexcept {
    if (maxItems < kMinMaxItems) maxItems = kMinMaxItems;
    if (maxItems > kMaxMaxItems) maxItems = kMaxMaxItems;
}

bool UnreadInboxConfig::isSourceEnabled(InboxSource source) const noexcept {
    switch (source) {
    case InboxSource::All:
        return true;
    case InboxSource::Im:
        return includeIm;
    case InboxSource::System:
        return includeSystem;
    case InboxSource::Mail:
        return includeMail;
    case InboxSource::Plugin:
        return includePlugin;
    }
    return false;
}

bool UnreadInboxConfig::isAppMuted(std::string_view appOrSender) const noexcept {
    if (appOrSender.empty() || mutedSources.empty()) return false;
    const std::string needle = asciiLower(trimCopy(appOrSender));
    if (needle.empty()) return false;
    for (const auto& muted : mutedSources) {
        if (asciiLower(trimCopy(muted)) == needle) return true;
    }
    return false;
}

std::string_view sourceToString(InboxSource source) noexcept {
    switch (source) {
    case InboxSource::All:
        return "all";
    case InboxSource::Im:
        return "im";
    case InboxSource::System:
        return "system";
    case InboxSource::Mail:
        return "mail";
    case InboxSource::Plugin:
        return "plugin";
    }
    return "all";
}

InboxSource sourceFromString(std::string_view text) noexcept {
    const std::string lower = asciiLower(trimCopy(text));
    if (lower == "im") return InboxSource::Im;
    if (lower == "system" || lower == "notice" || lower == "notification") return InboxSource::System;
    if (lower == "mail" || lower == "email") return InboxSource::Mail;
    if (lower == "plugin" || lower == "extension") return InboxSource::Plugin;
    return InboxSource::All;
}

std::string_view sourceDisplayName(InboxSource source) noexcept {
    switch (source) {
    case InboxSource::All:
        return "全部";
    case InboxSource::Im:
        return "IM 消息";
    case InboxSource::System:
        return "系统通知";
    case InboxSource::Mail:
        return "邮件提醒";
    case InboxSource::Plugin:
        return "插件卡片";
    }
    return "全部";
}

bool loadConfigFromSettingsJson(const std::filesystem::path& settingsPath, UnreadInboxConfig& outConfig) {
    std::ifstream ifs(settingsPath, std::ios::binary);
    if (!ifs) return false;
    std::ostringstream ss;
    ss << ifs.rdbuf();
    const std::string raw = ss.str();

    JsonScan scan{raw, 0};
    if (!scan.consume('{')) return false;
    if (scan.consume('}')) return true;
    for (;;) {
        std::string key;
        if (!scan.parseString(key) || !scan.consume(':')) return false;
        scan.skipWs();
        const size_t valStart = scan.pos;
        if (!scan.skipValue()) return false;
        const size_t valEnd = scan.pos;
        if (key == "UnreadInbox") {
            return parseConfigObject(std::string_view(raw).substr(valStart, valEnd - valStart), outConfig);
        }
        if (scan.consume('}')) break;
        if (!scan.consume(',')) return false;
    }
    return true;
}

bool saveConfigToSettingsJson(const std::filesystem::path& settingsPath, const UnreadInboxConfig& config) {
    std::string raw;
    {
        std::ifstream ifs(settingsPath, std::ios::binary);
        if (ifs) {
            std::ostringstream ss;
            ss << ifs.rdbuf();
            raw = ss.str();
        }
    }

    const std::string serialized = serializeConfigJson(config);
    std::string updated;
    bool replaced = false;
    bool parsedExisting = false;

    if (!raw.empty()) {
        JsonScan scan{raw, 0};
        if (scan.consume('{')) {
            parsedExisting = true;
            if (scan.consume('}')) {
                updated = "{\"UnreadInbox\":" + serialized + "}\n";
                replaced = true;
            } else {
                size_t closePos = std::string::npos;
                for (;;) {
                    std::string key;
                    if (!scan.parseString(key) || !scan.consume(':')) {
                        parsedExisting = false;
                        break;
                    }
                    scan.skipWs();
                    const size_t valStart = scan.pos;
                    if (!scan.skipValue()) {
                        parsedExisting = false;
                        break;
                    }
                    const size_t valEnd = scan.pos;
                    if (key == "UnreadInbox") {
                        updated = raw.substr(0, valStart) + serialized + raw.substr(valEnd);
                        replaced = true;
                        break;
                    }
                    scan.skipWs();
                    if (scan.pos < raw.size() && raw[scan.pos] == '}') {
                        closePos = scan.pos;
                        break;
                    }
                    if (!scan.consume(',')) {
                        parsedExisting = false;
                        break;
                    }
                }
                if (parsedExisting && !replaced && closePos != std::string::npos) {
                    updated = raw.substr(0, closePos) + ",\"UnreadInbox\":" + serialized + raw.substr(closePos);
                    replaced = true;
                }
            }
        }
    }

    if (!replaced) {
        if (parsedExisting) return false;
        updated = "{\"UnreadInbox\":" + serialized + "}\n";
    }

    std::error_code ec;
    if (settingsPath.has_parent_path()) {
        std::filesystem::create_directories(settingsPath.parent_path(), ec);
    }
    const auto tmpPath = settingsPath.string() + ".tmp";
    {
        std::ofstream ofs(tmpPath, std::ios::binary | std::ios::trunc);
        if (!ofs) return false;
        ofs.write(updated.data(), static_cast<std::streamsize>(updated.size()));
        if (!ofs.good()) return false;
    }
    std::filesystem::rename(tmpPath, settingsPath, ec);
    if (ec) {
        std::filesystem::remove(settingsPath, ec);
        ec.clear();
        std::filesystem::rename(tmpPath, settingsPath, ec);
        if (ec) {
            std::filesystem::remove(tmpPath, ec);
            return false;
        }
    }
    return true;
}

void UnreadInbox::setConfig(const UnreadInboxConfig& config) {
    UnreadInboxConfig clamped = config;
    clamped.clamp();
    if (config_ == clamped && items_.size() <= clamped.maxItems) return;
    config_ = std::move(clamped);
    enforceLimit();
    ++revision_;
}

std::optional<std::string> UnreadInbox::ingest(const InboxItemInput& input, bool dndActive) {
    if (!config_.enabled) return std::nullopt;
    const InboxSource src = (input.source == InboxSource::All) ? InboxSource::System : input.source;
    if (!config_.isSourceEnabled(src)) return std::nullopt;
    if (dndActive && !config_.collectDuringDnd) return std::nullopt;
    if (config_.isAppMuted(input.appName) || config_.isAppMuted(sourceToString(src))) return std::nullopt;

    const std::string title = trimCopy(input.title);
    const std::string body = trimCopy(input.body);
    if (title.empty() && body.empty()) return std::nullopt;

    std::string dedupe = trimCopy(input.dedupeKey);
    if (dedupe.empty() && !input.imConversationId.empty()) {
        dedupe = "im:" + input.imConversationId;
    }
    if (!dedupe.empty()) {
        auto it = std::find_if(items_.begin(), items_.end(), [&](const InboxItem& existing) {
            return existing.source == src && existing.dedupeKey == dedupe;
        });
        if (it != items_.end()) {
            if (!input.appName.empty()) it->appName = input.appName;
            if (!title.empty()) it->title = title;
            if (!body.empty()) it->body = body;
            if (!input.imConversationId.empty()) it->imConversationId = input.imConversationId;
            if (input.timestampSec >= it->timestampSec) it->timestampSec = input.timestampSec;
            it->duplicateCount += 1;
            if (input.unread) it->unread = true;
            if (dndActive) it->collectedSilently = true;
            const std::string id = it->id;
            sortReverseChronological();
            ++revision_;
            return id;
        }
    }

    InboxItem item;
    item.id = "inbox-" + std::to_string(nextSeq_++);
    item.source = src;
    item.sourceKey = std::string(sourceToString(src));
    item.appName = input.appName.empty() ? std::string(sourceDisplayName(src)) : input.appName;
    item.title = title.empty() ? item.appName : title;
    item.body = body;
    item.dedupeKey = std::move(dedupe);
    item.imConversationId = input.imConversationId;
    item.timestampSec = input.timestampSec;
    item.duplicateCount = 1;
    item.unread = input.unread;
    item.collectedSilently = dndActive;

    const std::string id = item.id;
    items_.push_back(std::move(item));
    sortReverseChronological();
    enforceLimit();
    ++revision_;
    return id;
}

void UnreadInbox::syncFromImAggregator(const im_aggregator::ImAggregator& im) {
    const auto snap = im.buildSnapshot();
    bool changed = false;

    for (const auto& conv : snap.conversations) {
        const std::string dedupe = "im:" + conv.id;
        auto it = std::find_if(items_.begin(), items_.end(), [&](const InboxItem& item) {
            return item.source == InboxSource::Im && (item.imConversationId == conv.id || item.dedupeKey == dedupe);
        });
        const bool isUnread = conv.unreadCount > 0;
        if (it != items_.end()) {
            const uint32_t dupCount = std::max<uint32_t>(1u, conv.unreadCount);
            if (it->title != conv.conversation || it->body != conv.displayPreview || it->unread != isUnread ||
                it->timestampSec != conv.latestTimestampSec || it->duplicateCount != dupCount) {
                it->appName = conv.sourceLabel;
                it->title = conv.conversation;
                it->body = conv.displayPreview;
                it->imConversationId = conv.id;
                it->timestampSec = conv.latestTimestampSec;
                it->duplicateCount = dupCount;
                it->unread = isUnread;
                changed = true;
            }
        } else if (config_.enabled && config_.includeIm && !config_.isAppMuted(conv.sourceLabel) &&
                   !config_.isAppMuted(conv.sourceKey) && !config_.isAppMuted("im")) {
            InboxItem item;
            item.id = "inbox-" + std::to_string(nextSeq_++);
            item.source = InboxSource::Im;
            item.sourceKey = "im";
            item.appName = conv.sourceLabel;
            item.title = conv.conversation;
            item.body = conv.displayPreview;
            item.dedupeKey = dedupe;
            item.imConversationId = conv.id;
            item.timestampSec = conv.latestTimestampSec;
            item.duplicateCount = std::max<uint32_t>(1u, conv.unreadCount);
            item.unread = isUnread;
            items_.push_back(std::move(item));
            changed = true;
        }
    }

    if (changed) {
        sortReverseChronological();
        enforceLimit();
        ++revision_;
    }
}

bool UnreadInbox::markRead(std::string_view id, im_aggregator::ImAggregator* im) {
    auto it = std::find_if(items_.begin(), items_.end(), [&](const InboxItem& item) { return item.id == id; });
    if (it == items_.end()) return false;
    bool changed = false;
    if (it->unread) {
        it->unread = false;
        changed = true;
    }
    if (im && !it->imConversationId.empty()) {
        if (im->markConversationRead(it->imConversationId)) changed = true;
    }
    if (changed) ++revision_;
    return changed;
}

size_t UnreadInbox::markSourceRead(InboxSource source, im_aggregator::ImAggregator* im) {
    size_t count = 0;
    for (auto& item : items_) {
        if (source == InboxSource::All || item.source == source) {
            if (item.unread) {
                item.unread = false;
                ++count;
            }
        }
    }
    if (im && (source == InboxSource::All || source == InboxSource::Im)) {
        if (im->markAllRead() && count == 0) {
            ++revision_;
        }
    }
    if (count > 0) ++revision_;
    return count;
}

size_t UnreadInbox::markAllRead(im_aggregator::ImAggregator* im) {
    return markSourceRead(InboxSource::All, im);
}

size_t UnreadInbox::clearRead() {
    const size_t before = items_.size();
    std::erase_if(items_, [](const InboxItem& item) { return !item.unread; });
    const size_t removed = before - items_.size();
    if (removed > 0) ++revision_;
    return removed;
}

size_t UnreadInbox::clearAll(im_aggregator::ImAggregator* im) {
    const size_t removed = items_.size();
    items_.clear();
    if (im) {
        im->clearAll();
    }
    if (removed > 0) ++revision_;
    return removed;
}

ai_session::WindowFocusResult UnreadInbox::focusItem(std::string_view id, const im_aggregator::ImAggregator& im) const {
    auto found = find(id);
    if (!found.has_value()) {
        ai_session::WindowFocusResult res{};
        res.success = false;
        res.error = "inbox item not found";
        return res;
    }
    if (!found->imConversationId.empty()) {
        return im.focusConversation(found->imConversationId);
    }
    ai_session::WindowFocusResult res{};
    res.success = false;
    res.error = "item has no linked IM conversation";
    return res;
}

InboxSnapshot UnreadInbox::buildSnapshot(InboxSource filter) const {
    InboxSnapshot snap;
    snap.config = config_;
    snap.items.reserve(items_.size());
    for (const auto& item : items_) {
        if (item.unread) {
            snap.totalUnread += 1;
            switch (item.source) {
            case InboxSource::Im:
                snap.imUnread += 1;
                break;
            case InboxSource::System:
                snap.systemUnread += 1;
                break;
            case InboxSource::Mail:
                snap.mailUnread += 1;
                break;
            case InboxSource::Plugin:
                snap.pluginUnread += 1;
                break;
            case InboxSource::All:
                break;
            }
        }
        if (filter == InboxSource::All || item.source == filter) {
            snap.items.push_back(item);
        }
    }
    return snap;
}

std::optional<InboxItem> UnreadInbox::find(std::string_view id) const {
    for (const auto& item : items_) {
        if (item.id == id) return item;
    }
    return std::nullopt;
}

uint32_t UnreadInbox::totalUnread() const noexcept {
    uint32_t total = 0;
    for (const auto& item : items_) {
        if (item.unread) ++total;
    }
    return total;
}

uint32_t UnreadInbox::unreadCountFor(InboxSource source) const noexcept {
    if (source == InboxSource::All) return totalUnread();
    uint32_t count = 0;
    for (const auto& item : items_) {
        if (item.unread && item.source == source) ++count;
    }
    return count;
}

void UnreadInbox::sortReverseChronological() {
    std::stable_sort(items_.begin(), items_.end(), [](const InboxItem& a, const InboxItem& b) {
        if (a.timestampSec != b.timestampSec) return a.timestampSec > b.timestampSec;
        return a.id > b.id;
    });
}

void UnreadInbox::enforceLimit() {
    while (items_.size() > config_.maxItems) {
        // Prefer evicting the oldest read item first; otherwise evict the oldest item overall.
        auto readIt = std::find_if(items_.rbegin(), items_.rend(), [](const InboxItem& item) { return !item.unread; });
        if (readIt != items_.rend()) {
            items_.erase(std::next(readIt).base());
        } else {
            items_.pop_back();
        }
    }
}

} // namespace island::unread_inbox
