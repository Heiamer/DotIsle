#include "cc/text_input.h"
#include "cc/i18n.h"
#include "cc/state.h"

#include <algorithm>
#include <cctype>

namespace dotisle::cc {

namespace {

constexpr bool isUtf8Continuation(unsigned char c) noexcept {
    return (c & 0xC0u) == 0x80u;
}

std::string toLowerAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

std::string trimAscii(std::string_view sv) {
    std::size_t start = 0;
    while (start < sv.size() && std::isspace(static_cast<unsigned char>(sv[start])))
        ++start;
    std::size_t end = sv.size();
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1])))
        --end;
    return std::string(sv.substr(start, end - start));
}

// Filters out single-line control chars (< 0x20, 0x7F) while preserving all valid UTF-8 sequences.
std::string sanitizeSingleLineUtf8(std::string_view utf8) {
    std::string out;
    out.reserve(utf8.size());
    for (std::size_t i = 0; i < utf8.size(); ++i) {
        const auto c = static_cast<unsigned char>(utf8[i]);
        if (c < 0x20u || c == 0x7Fu) {
            continue;
        }
        out.push_back(static_cast<char>(c));
    }
    return out;
}

} // namespace

void appendCodePointUtf8(std::string& out, std::uint32_t cp) {
    if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
        return;
    }
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

std::string Utf16SurrogateDecoder::feedCodeUnit(std::uint16_t codeUnit) {
    // High surrogate (0xD800..0xDBFF): store and wait for trailing low surrogate.
    if (codeUnit >= 0xD800u && codeUnit <= 0xDBFFu) {
        pendingHigh_ = codeUnit;
        return {};
    }
    // Low surrogate (0xDC00..0xDFFF): combine with pending high surrogate if present.
    if (codeUnit >= 0xDC00u && codeUnit <= 0xDFFFu) {
        if (pendingHigh_ == 0) {
            return {};
        }
        const std::uint32_t hi = static_cast<std::uint32_t>(pendingHigh_ - 0xD800u);
        const std::uint32_t lo = static_cast<std::uint32_t>(codeUnit - 0xDC00u);
        pendingHigh_ = 0;
        const std::uint32_t cp = 0x10000u + ((hi << 10) | lo);
        std::string out;
        appendCodePointUtf8(out, cp);
        return out;
    }

    // Any non-surrogate clears a stale unpaired high surrogate.
    pendingHigh_ = 0;
    if (codeUnit < 0x20u || codeUnit == 0x7Fu) {
        return {};
    }
    std::string out;
    appendCodePointUtf8(out, static_cast<std::uint32_t>(codeUnit));
    return out;
}

std::size_t utf8PrevCharStart(std::string_view text, std::size_t bytePos) noexcept {
    if (bytePos == 0 || text.empty()) return 0;
    std::size_t pos = std::min(bytePos, text.size());
    --pos;
    while (pos > 0 && isUtf8Continuation(static_cast<unsigned char>(text[pos]))) {
        --pos;
    }
    return pos;
}

std::size_t utf8NextCharEnd(std::string_view text, std::size_t bytePos) noexcept {
    if (bytePos >= text.size()) return text.size();
    std::size_t pos = bytePos + 1;
    while (pos < text.size() && isUtf8Continuation(static_cast<unsigned char>(text[pos]))) {
        ++pos;
    }
    return pos;
}

std::size_t utf8CodePointCount(std::string_view text) noexcept {
    std::size_t count = 0;
    for (unsigned char c : text) {
        if (!isUtf8Continuation(c)) {
            ++count;
        }
    }
    return count;
}

void TextInputState::clampCursor() noexcept {
    if (cursorByte > value.size()) {
        cursorByte = value.size();
    }
    while (cursorByte > 0 && cursorByte < value.size() &&
           isUtf8Continuation(static_cast<unsigned char>(value[cursorByte]))) {
        --cursorByte;
    }
}

bool TextInputState::setText(std::string_view utf8) {
    std::string clean = sanitizeSingleLineUtf8(utf8);
    if (clean.size() > maxBytes) {
        std::size_t cut = maxBytes;
        while (cut > 0 && isUtf8Continuation(static_cast<unsigned char>(clean[cut]))) {
            --cut;
        }
        clean.resize(cut);
    }
    const bool changed = (value != clean || cursorByte != clean.size() || selectAll);
    value = std::move(clean);
    cursorByte = value.size();
    selectAll = false;
    return changed;
}

bool TextInputState::insertUtf8(std::string_view utf8) {
    const std::string clean = sanitizeSingleLineUtf8(utf8);
    if (clean.empty()) return false;

    if (selectAll) {
        value.clear();
        cursorByte = 0;
        selectAll = false;
    }
    clampCursor();

    if (value.size() >= maxBytes) return false;
    const std::size_t room = maxBytes - value.size();
    std::size_t insertLen = clean.size();
    if (insertLen > room) {
        insertLen = room;
        while (insertLen > 0 && isUtf8Continuation(static_cast<unsigned char>(clean[insertLen]))) {
            --insertLen;
        }
    }
    if (insertLen == 0) return false;

    value.insert(cursorByte, clean.data(), insertLen);
    cursorByte += insertLen;
    return true;
}

bool TextInputState::backspace() {
    if (value.empty()) {
        selectAll = false;
        cursorByte = 0;
        return false;
    }
    if (selectAll) {
        value.clear();
        cursorByte = 0;
        selectAll = false;
        return true;
    }
    clampCursor();
    if (cursorByte == 0) return false;
    const std::size_t prev = utf8PrevCharStart(value, cursorByte);
    value.erase(prev, cursorByte - prev);
    cursorByte = prev;
    return true;
}

bool TextInputState::deleteForward() {
    if (value.empty()) {
        selectAll = false;
        cursorByte = 0;
        return false;
    }
    if (selectAll) {
        value.clear();
        cursorByte = 0;
        selectAll = false;
        return true;
    }
    clampCursor();
    if (cursorByte >= value.size()) return false;
    const std::size_t next = utf8NextCharEnd(value, cursorByte);
    value.erase(cursorByte, next - cursorByte);
    return true;
}

bool TextInputState::moveLeft() {
    clampCursor();
    if (selectAll) {
        selectAll = false;
        cursorByte = 0;
        return true;
    }
    if (cursorByte == 0) return false;
    cursorByte = utf8PrevCharStart(value, cursorByte);
    return true;
}

bool TextInputState::moveRight() {
    clampCursor();
    if (selectAll) {
        selectAll = false;
        cursorByte = value.size();
        return true;
    }
    if (cursorByte >= value.size()) return false;
    cursorByte = utf8NextCharEnd(value, cursorByte);
    return true;
}

bool TextInputState::moveHome() {
    const bool changed = (cursorByte != 0 || selectAll);
    cursorByte = 0;
    selectAll = false;
    return changed;
}

bool TextInputState::moveEnd() {
    const bool changed = (cursorByte != value.size() || selectAll);
    cursorByte = value.size();
    selectAll = false;
    return changed;
}

bool TextInputState::selectAllText() {
    if (value.empty()) return false;
    const bool changed = (!selectAll || cursorByte != value.size());
    selectAll = true;
    cursorByte = value.size();
    return changed;
}

bool TextInputState::clear() {
    if (value.empty() && cursorByte == 0 && !selectAll) return false;
    value.clear();
    cursorByte = 0;
    selectAll = false;
    return true;
}

std::string TextInputState::maskedDisplay() const {
    const std::size_t n = utf8CodePointCount(value);
    std::string out;
    out.reserve(n * 3);
    for (std::size_t i = 0; i < n; ++i) {
        out += "\xE2\x80\xA2"; // U+2022 BULLET '•'
    }
    return out;
}

std::vector<SettingsSearchResult> searchSettingsCatalog(std::string_view query, std::string_view locale,
                                                        std::size_t maxResults) {
    const std::string q = toLowerAscii(trimAscii(query));
    if (q.empty() || maxResults == 0) return {};

    struct CatalogEntry {
        const char* id;
        PageId page;
        const char* pageKey;
        const char* pageZh;
        const char* titleKey;
        const char* titleZh;
        const char* subKey;
        const char* subZh;
        const char* keywords;
    };

    static constexpr CatalogEntry kEntries[] = {
        {"overview_quick", PageId::Overview, "cc.nav.overview", "概览", "cc.page.overview.title", "控制中心概览",
         "cc.card.quick_toggles.title", "快捷控制", "overview 概览 快捷 置顶 全屏 动画 opacity 透明度 width 宽度"},
        {"island_dock", PageId::IslandCore, "cc.nav.island", "灵动岛", "cc.card.dock_interaction.title",
         "停靠模式与交互", "cc.card.dock_interaction.sub", "控制岛体吸附位置、置顶行为与展开方式",
         "dock 停靠 top side taskbar 任务栏 悬停 点击 展开 尺寸 宽度 圆角 歌词 material 材质"},
        {"island_lyrics", PageId::IslandCore, "cc.nav.island", "灵动岛", "cc.card.lyrics_material.title",
         "歌词显示与岛体材质", "cc.card.lyrics_material.sub", "调节歌词翻译、逐字高亮与物理玻璃材质",
         "lyrics 歌词 translation 翻译 highlight 逐字 烟熏水晶 光场玻璃 亚克力 smoked lightfield acrylic"},
        {"island_multimonitor", PageId::IslandCore, "cc.nav.island", "灵动岛", "cc.card.multi_monitor.title",
         "多显示器独立灵动岛", "cc.card.multi_monitor.sub", "配置多屏策略与副屏独立显示",
         "monitor display 多屏 显示器 副屏 主屏 screen"},
        {"widgets_gallery", PageId::Widgets, "cc.nav.widgets", "桌面组件", "cc.page.widgets.title", "桌面小组件",
         "cc.page.widgets.sub", "管理、添加并实时编辑桌面小组件",
         "widget 组件 时钟 音乐 电池 番茄钟 天气 clock music battery timer weather"},
        {"appearance_theme", PageId::Appearance, "cc.nav.appearance", "外观主题", "cc.card.theme_monet.title",
         "主题模式与动态取色", "cc.card.theme_monet.sub", "切换浅色/深色主题与莫奈取色方案",
         "theme 主题 dark light 深色 浅色 monet 莫奈 颜色 accent color frost 磨砂 font 字体"},
        {"integrations_notif", PageId::Integrations, "cc.nav.integrations", "集成与邮箱", "cc.card.notif_rules.title",
         "通知转发与过滤规则", "cc.card.notif_rules.sub", "控制接管开关、免打扰、保留时长及应用黑白名单",
         "notification 通知 白名单 黑名单 whitelist blacklist filter 过滤 应用 app 进程"},
        {"integrations_quota", PageId::Integrations, "cc.nav.integrations", "集成与邮箱", "cc.card.ai_quota.title",
         "AI 额度监控与来源", "cc.card.ai_quota.sub", "配置本地 Agent 与自定义 AI API 额度来源",
         "ai quota 额度 api endpoint key claude codex cursor antigravity relay 自定义来源"},
        {"integrations_imap", PageId::Integrations, "cc.nav.integrations", "集成与邮箱", "cc.card.reminders_ext.title",
         "提醒插件与邮箱扩展", "cc.card.reminders_ext.sub", "喝水打卡、久坐提醒、IMAP 邮箱验证码与待办联动",
         "imap mail mailbox 邮箱 验证码 otp password 密码 授权码 喝水 hydration 久坐 sedentary"},
        {"integrations_clipboard", PageId::Integrations, "cc.nav.integrations", "集成与邮箱", "cc.card.clipboard.title",
         "剪贴板历史", "cc.card.clipboard.sub", "管理剪贴板历史记录、敏感内容忽略与快捷键",
         "clipboard 剪贴板 shelf 中转架 inbox 收件箱 im 微信 qq"},
        {"system_language", PageId::System, "cc.nav.system", "系统与更新", "cc.sys.language.title", "界面语言",
         "cc.sys.language.sub", "切换控制中心与灵动岛的显示语言（自动 / 简体中文 / English）",
         "language 语言 i18n locale english 中文 简体中文 auto 自动"},
        {"system_hotkeys", PageId::System, "cc.nav.system", "系统与更新", "cc.card.hotkeys.title", "全局快捷键",
         "cc.card.hotkeys.sub", "自定义灵动岛展开、显隐、切换与剪贴板快捷键",
         "hotkey shortcut 快捷键 ctrl alt shift win"},
        {"system_updates", PageId::System, "cc.nav.system", "系统与更新", "cc.card.updates.title", "版本更新与 OTA",
         "cc.card.updates.sub", "管理更新通道、下载源与自动检查更新",
         "update ota 更新 stable beta github gitcode autostart 开机自启 backup 备份 重置"},
    };

    std::vector<SettingsSearchResult> results;
    for (const auto& entry : kEntries) {
        const std::string title = i18n::trFor(locale, entry.titleKey, entry.titleZh);
        const std::string sub = i18n::trFor(locale, entry.subKey, entry.subZh);
        const std::string pageLabel = i18n::trFor(locale, entry.pageKey, entry.pageZh);

        const std::string haystack = toLowerAscii(title) + " " + toLowerAscii(sub) + " " + toLowerAscii(pageLabel) +
                                     " " + toLowerAscii(entry.titleZh) + " " + toLowerAscii(entry.subZh) + " " +
                                     toLowerAscii(entry.keywords);
        if (haystack.find(q) != std::string::npos) {
            results.push_back(SettingsSearchResult{
                .id = entry.id,
                .page = entry.page,
                .title = title,
                .subtitle = sub,
                .pageLabel = pageLabel,
            });
            if (results.size() >= maxResults) break;
        }
    }
    return results;
}

} // namespace dotisle::cc
