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
        const char* targetCardId;
        const char* keywords;
    };

    static constexpr CatalogEntry kEntries[] = {
        // 1. 灵动岛
        {"island_dock", PageId::Island, "cc.nav.island", "灵动岛", "cc.card.dock_interaction.title", "停靠模式与交互",
         "cc.card.dock_interaction.sub", "控制岛体吸附位置、置顶行为与展开方式", "card_dock_interaction",
         "overview 概览 island 灵动岛 dock 停靠 top side taskbar 任务栏 置顶 全屏 悬停 点击 展开 动画"},
        {"island_dimensions", PageId::Island, "cc.nav.island", "灵动岛", "cc.card.dimensions.title", "尺寸与圆角",
         "cc.card.dimensions.sub", "调节透明度、紧凑宽度与胶囊圆角", "card_dimensions",
         "opacity 透明度 width 宽度 radius 圆角 compact 尺寸"},
        {"island_appearance", PageId::Island, "cc.nav.island", "灵动岛", "cc.card.theme_monet.title",
         "外观材质与莫奈取色", "cc.card.theme_monet.sub", "切换动态取色、烟熏水晶、光场玻璃与磨砂参数",
         "card_theme_monet",
         "appearance 外观 theme 主题 monet 莫奈 color 颜色 material 材质 烟熏水晶 光场玻璃 亚克力 frost 磨砂"},
        {"island_multimonitor", PageId::Island, "cc.nav.island", "灵动岛", "cc.card.multi_monitor.title",
         "多显示器独立灵动岛", "cc.card.multi_monitor.sub", "配置多屏策略、副屏独立显示与插件卡片",
         "card_multi_monitor", "monitor display 多屏 显示器 副屏 主屏 screen plugin 插件 卡片"},
        // 2. 专注与剪贴板
        {"focus_pomodoro", PageId::FocusClipboard, "cc.nav.focus_clipboard", "专注与剪贴板",
         "cc.card.focus_timer.title", "番茄钟与专注计时", "cc.card.focus_timer.sub",
         "圆环进度计时、专注/休息切换与等宽数字显示", "card_focus_timer",
         "focus 专注 pomodoro 番茄钟 timer 计时 倒计时 rest 休息 mono 等宽"},
        {"focus_clipboard", PageId::FocusClipboard, "cc.nav.focus_clipboard", "专注与剪贴板", "cc.card.clipboard.title",
         "剪贴板历史", "cc.card.clipboard.sub", "管理剪贴板历史记录、敏感内容忽略与快捷键", "card_clipboard_history",
         "clipboard 剪贴板 history 历史 sensitive 敏感 密码"},
        {"focus_shelf", PageId::FocusClipboard, "cc.nav.focus_clipboard", "专注与剪贴板", "cc.card.file_shelf.title",
         "文件暂存架", "cc.card.file_shelf.sub", "拖放暂存文件、拖拽自动展开与退出清理", "card_file_shelf",
         "shelf 文件 暂存架 中转架 drag 拖拽"},
        {"focus_calendar", PageId::FocusClipboard, "cc.nav.focus_clipboard", "专注与剪贴板", "cc.card.calendar.title",
         "日历与 ICS 订阅", "cc.card.calendar.sub", "管理外部 ICS/CalDAV 日历源、会议倒计时与待办同步",
         "card_calendar_sync", "calendar 日历 ics caldav meeting 会议 todo 待办 订阅"},
        // 3. 桌面组件
        {"widgets_gallery", PageId::Widgets, "cc.nav.widgets", "桌面组件", "cc.page.widgets.title", "桌面小组件",
         "cc.page.widgets.sub", "管理、添加并实时编辑桌面小组件主题与尺寸", "card_active_widgets",
         "widget 组件 时钟 音乐 电池 番茄钟 天气 clock music battery timer weather layout 布局"},
        // 4. 音乐与歌词
        {"music_playback", PageId::MusicLyrics, "cc.nav.music_lyrics", "音乐与歌词", "cc.card.music_now_playing.title",
         "正在播放与媒体控制", "cc.card.music_now_playing.sub", "实时同步播放状态、切歌与暂停自动隐藏",
         "card_music_now_playing", "music 音乐 play 播放 pause 暂停 next prev 切歌 cover 封面"},
        {"music_lyrics", PageId::MusicLyrics, "cc.nav.music_lyrics", "音乐与歌词", "cc.card.lyrics_display.title",
         "桌面歌词外观与字体", "cc.card.lyrics_display.sub", "调节双语翻译、逐字高亮、光晕特效与歌词字体字号",
         "card_lyrics_display", "lyrics 歌词 translation 翻译 highlight 逐字 glow 光晕 font 字体 字号 typography 排版"},
        // 5. 通知与设备
        {"notif_rules", PageId::NotificationsDevices, "cc.nav.notifications_devices", "通知与设备",
         "cc.card.notif_rules.title", "通知转发与过滤规则", "cc.card.notif_rules.sub",
         "控制接管开关、免打扰、保留时长及应用黑白名单", "card_notif_rules",
         "notification 通知 白名单 黑名单 whitelist blacklist filter 过滤 应用 app 进程 dnd 免打扰"},
        {"notif_im_inbox", PageId::NotificationsDevices, "cc.nav.notifications_devices", "通知与设备",
         "cc.card.im_aggregator.title", "IM 聚合与统一收件箱", "cc.card.im_aggregator.sub",
         "聚合微信、QQ、飞书、钉钉等未读消息与历史通知", "card_im_aggregator",
         "inbox 收件箱 im 微信 qq 飞书 钉钉 discord telegram unread 未读"},
        {"notif_devices", PageId::NotificationsDevices, "cc.nav.notifications_devices", "通知与设备",
         "cc.card.devices_reminders.title", "蓝牙与设备电量提醒", "cc.card.devices_reminders.sub",
         "外设连接弹窗、耳机/键鼠电量低提醒与系统状态提示", "card_devices_reminders",
         "bluetooth 蓝牙 device 设备 battery 电量 airpods 外设 weather 天气"},
        // 6. AI 额度
        {"ai_quota", PageId::AiQuota, "cc.nav.ai_quota", "AI 额度", "cc.card.ai_quota.title",
         "AI 额度监控与 28 家服务商", "cc.card.ai_quota.sub",
         "管理全部 28 家 AI 服务商开关、低额预警阈值与自定义 API 来源", "card_ai_quota",
         "ai quota 额度 api endpoint key claude codex cursor antigravity openai gemini deepseek openrouter relay "
         "自定义来源 session 会话"},
        // 7. 邮箱验证
        {"mail_verify", PageId::MailVerify, "cc.nav.mail_verify", "邮箱验证", "cc.card.mail_otp.title",
         "邮箱验证码与 IMAP 配置", "cc.card.mail_otp.sub", "自动提取邮件 OTP 验证码与 DPAPI 加密 IMAP 账户管理",
         "card_mail_otp", "imap mail mailbox 邮箱 验证码 otp password 密码 授权码 verify"},
        // 8. 健康提醒
        {"health_reminders", PageId::HealthReminders, "cc.nav.health_reminders", "健康提醒",
         "cc.card.health_hydration.title", "喝水与久坐健康提醒", "cc.card.health_hydration.sub",
         "配置喝水目标与打卡进度、久坐起身间隔提醒", "card_health_hydration",
         "health 健康 喝水 hydration water 久坐 sedentary 护眼 rest 休息 reminder 提醒"},
        // 9. 系统与更新
        {"system_language", PageId::System, "cc.nav.system", "系统与更新", "cc.sys.language.title", "界面语言与主题",
         "cc.sys.language.sub", "切换语言、浅色/深色主题、高对比度与开机自启", "card_system_behavior",
         "language 语言 i18n locale english 中文 简体中文 auto 自动 theme 主题 dark light contrast 高对比度 autostart "
         "开机自启"},
        {"system_hotkeys", PageId::System, "cc.nav.system", "系统与更新", "cc.card.hotkeys.title", "全局快捷键",
         "cc.card.hotkeys.sub", "自定义灵动岛展开、显隐、切换与剪贴板快捷键", "card_system_hotkeys",
         "hotkey shortcut 快捷键 ctrl alt shift win"},
        {"system_updates", PageId::System, "cc.nav.system", "系统与更新", "cc.card.updates.title",
         "版本更新、备份与诊断", "cc.card.updates.sub", "管理 OTA 更新通道/下载源、配置导入导出与恢复默认",
         "card_system_updates",
         "update ota 更新 stable beta github gitcode backup 备份 重置 diagnostics 诊断 about 关于"},
    };

    std::vector<SettingsSearchResult> results;
    for (const auto& entry : kEntries) {
        const std::string title = i18n::trFor(locale, entry.titleKey, entry.titleZh);
        const std::string sub = i18n::trFor(locale, entry.subKey, entry.subZh);
        const std::string pageLabel = i18n::trFor(locale, entry.pageKey, entry.pageZh);

        const std::string haystack = toLowerAscii(title) + " " + toLowerAscii(sub) + " " + toLowerAscii(pageLabel) +
                                     " " + toLowerAscii(entry.titleZh) + " " + toLowerAscii(entry.subZh) + " " +
                                     toLowerAscii(entry.keywords);
        if (haystack.contains(q)) {
            results.push_back(SettingsSearchResult{
                .id = entry.id,
                .page = entry.page,
                .title = title,
                .subtitle = sub,
                .pageLabel = pageLabel,
                .targetCardId = entry.targetCardId,
            });
            if (results.size() >= maxResults) break;
        }
    }
    return results;
}

} // namespace dotisle::cc
