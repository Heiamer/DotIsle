#include "cc/system_model.h"
#include "cc/string_util.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace dotisle::cc {

namespace {

std::string toUpperAscii(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        out.push_back(static_cast<char>(std::toupper(ch)));
    }
    return out;
}

std::string formatMegabytes(std::uint64_t bytes) {
    std::ostringstream ss;
    ss << std::fixed << std::setprecision(1) << (static_cast<double>(bytes) / 1048576.0);
    return ss.str();
}

std::optional<std::string> normalizeMainKey(std::string_view token) {
    const std::string lower = toLowerAscii(token);
    if (lower.empty()) return std::nullopt;
    if (lower.size() == 1) {
        const unsigned char ch = static_cast<unsigned char>(lower[0]);
        if (std::isalnum(ch)) {
            return toUpperAscii(lower);
        }
        return std::nullopt;
    }
    if (lower[0] == 'f' && lower.size() >= 2 && lower.size() <= 3) {
        bool allDigits = true;
        for (std::size_t i = 1; i < lower.size(); ++i) {
            if (!std::isdigit(static_cast<unsigned char>(lower[i]))) {
                allDigits = false;
                break;
            }
        }
        if (allDigits) {
            const int fn = std::stoi(lower.substr(1));
            if (fn >= 1 && fn <= 24) {
                return "F" + std::to_string(fn);
            }
        }
    }
    // Strictly align with Cpp/island-core/src/quick.cpp::Shortcut::parse (A-Z, 0-9, F1-F24)
    return std::nullopt;
}

} // namespace

SoftwareUpdateState SoftwareUpdateState::fromJson(const JsonValue& obj) {
    return fromJson(obj, SoftwareUpdateState{});
}

SoftwareUpdateState SoftwareUpdateState::fromJson(const JsonValue& obj, const SoftwareUpdateState& fallback) {
    SoftwareUpdateState out = fallback;
    if (!obj.isObject()) return out;
    if (const auto* v = obj.find("phase"); v && v->isString() && !v->asString().empty()) {
        out.phase = v->asString();
    }
    if (const auto* v = obj.find("version"); v && v->isString()) {
        out.version = v->asString();
    }
    if (const auto* v = obj.find("message"); v && v->isString()) {
        out.message = v->asString();
    }
    if (const auto* v = obj.find("releaseNotes"); v && v->isString() && !v->asString().empty()) {
        out.releaseNotes = v->asString();
    }
    if (const auto* v = obj.find("receivedBytes"); v && v->isNumber()) {
        out.receivedBytes = static_cast<std::uint64_t>(std::max(0.0, v->asNumber()));
    }
    if (const auto* v = obj.find("totalBytes"); v && v->isNumber()) {
        out.totalBytes = static_cast<std::uint64_t>(std::max(0.0, v->asNumber()));
    }
    return out;
}

const std::vector<HotkeySlotSpec>& hotkeyCatalog() {
    static const std::vector<HotkeySlotSpec> kCatalog = {
        {
            "QuickReminderHotkey",
            "快速提醒",
            "全局唤起一句话创建提醒输入条",
            "",
            "Ctrl+Alt+R",
        },
        {
            "IslandExpandHotkey",
            "展开 / 收起灵动岛",
            "随时展开或折叠当前灵动岛卡片",
            "",
            "Ctrl+Alt+E",
        },
        {
            "IslandToggleVisibleHotkey",
            "显示 / 隐藏灵动岛",
            "快速切换灵动岛悬浮显示状态",
            "",
            "Ctrl+Alt+W",
        },
        {
            "IslandCycleHotkey",
            "切换岛面活动",
            "在音乐、计时、通知与待办活动间轮换",
            "",
            "Ctrl+Alt+N",
        },
        {
            "ClipboardHotkey",
            "唤起剪贴板历史",
            "全局打开灵动岛剪贴板搜索与快速粘贴",
            "Ctrl+Shift+V",
            "Ctrl+Shift+V",
        },
    };
    return kCatalog;
}

const HotkeySlotSpec* findHotkeySpec(std::string_view key) {
    for (const auto& spec : hotkeyCatalog()) {
        if (spec.key == key) return &spec;
    }
    return nullptr;
}

std::optional<std::string> normalizeHotkeyCombo(std::string_view raw) {
    const std::string trimmed = trimAscii(raw);
    if (trimmed.empty()) return std::string{};

    bool hasCtrl = false;
    bool hasAlt = false;
    bool hasShift = false;
    bool hasWin = false;
    std::string mainKey;

    std::size_t pos = 0;
    while (pos <= trimmed.size()) {
        const std::size_t plus = trimmed.find('+', pos);
        const std::string part =
            trimAscii(plus == std::string::npos ? std::string_view(trimmed).substr(pos)
                                                : std::string_view(trimmed).substr(pos, plus - pos));
        if (part.empty()) return std::nullopt;

        const std::string lower = toLowerAscii(part);
        if (lower == "ctrl" || lower == "control") {
            hasCtrl = true;
        } else if (lower == "alt") {
            hasAlt = true;
        } else if (lower == "shift") {
            hasShift = true;
        } else if (lower == "win" || lower == "meta" || lower == "super") {
            hasWin = true;
        } else {
            if (!mainKey.empty()) return std::nullopt; // multiple main keys
            auto normalized = normalizeMainKey(part);
            if (!normalized) return std::nullopt;
            mainKey = std::move(*normalized);
        }

        if (plus == std::string::npos) break;
        pos = plus + 1;
    }

    if (mainKey.empty()) return std::nullopt;
    if (!hasCtrl && !hasAlt && !hasShift && !hasWin) return std::nullopt;

    std::string result;
    auto append = [&](std::string_view seg) {
        if (!result.empty()) result.push_back('+');
        result.append(seg);
    };
    if (hasCtrl) append("Ctrl");
    if (hasAlt) append("Alt");
    if (hasShift) append("Shift");
    if (hasWin) append("Win");
    append(mainKey);
    return result;
}

HotkeyConflictResult checkHotkeyConflict(const HotkeyConfig& config, std::string_view targetKey,
                                         std::string_view normalizedCombo) {
    if (normalizedCombo.empty()) return {};
    const auto canonical = normalizeHotkeyCombo(normalizedCombo);
    const std::string targetCombo = canonical ? *canonical : std::string(normalizedCombo);
    if (targetCombo.empty()) return {};

    struct Entry {
        std::string_view key;
        const std::string* value;
    };
    const std::array<Entry, 5> entries = {{
        {"QuickReminderHotkey", &config.quickReminder},
        {"IslandExpandHotkey", &config.islandExpand},
        {"IslandToggleVisibleHotkey", &config.islandToggleVisible},
        {"IslandCycleHotkey", &config.islandCycle},
        {"ClipboardHotkey", &config.clipboard},
    }};

    for (const auto& entry : entries) {
        if (entry.key == targetKey) continue;
        if (entry.value->empty()) continue;
        const auto existing = normalizeHotkeyCombo(*entry.value);
        if (existing && *existing == targetCombo) {
            const auto* spec = findHotkeySpec(entry.key);
            const std::string title = spec ? std::string(spec->title) : std::string(entry.key);
            return {
                true,
                std::string(entry.key),
                title,
                "快捷键 " + targetCombo + " 已被「" + title + "」占用，请更换组合",
            };
        }
    }
    return {};
}

std::string formatHotkeyStatusBadge(std::string_view combo, bool active, bool knownActiveState,
                                    std::string_view errorText) {
    if (!errorText.empty()) {
        return "冲突";
    }
    if (combo.empty()) {
        return "未设置";
    }
    if (knownActiveState) {
        return active ? "已生效" : "未生效";
    }
    return "已配置";
}

std::string defaultHotkeyForKey(std::string_view key) {
    if (const auto* spec = findHotkeySpec(key)) {
        return std::string(spec->defaultCombo);
    }
    return {};
}

std::string nextPresetHotkeyForKey(std::string_view key, std::string_view currentCombo) {
    std::vector<std::string> presets;
    if (key == "QuickReminderHotkey") {
        presets = {"Ctrl+Alt+R", "Ctrl+Shift+R", "Alt+Shift+R"};
    } else if (key == "IslandExpandHotkey") {
        presets = {"Ctrl+Alt+E", "Ctrl+Shift+E", "Alt+Shift+E"};
    } else if (key == "IslandToggleVisibleHotkey") {
        presets = {"Ctrl+Alt+W", "Ctrl+Shift+W", "Ctrl+Alt+H"};
    } else if (key == "IslandCycleHotkey") {
        presets = {"Ctrl+Alt+N", "Ctrl+Shift+N", "Alt+Shift+N"};
    } else if (key == "ClipboardHotkey") {
        presets = {"Ctrl+Shift+V", "Ctrl+Alt+V", "Alt+Shift+V"};
    } else {
        return {};
    }

    for (std::size_t i = 0; i < presets.size(); ++i) {
        if (presets[i] == currentCombo) {
            return presets[(i + 1) % presets.size()];
        }
    }
    return presets.front();
}

bool isUpdateChannelLocked(std::string_view phase) noexcept {
    return phase == "checking" || phase == "downloading" || phase == "switching" || phase == "verifying" ||
           phase == "ready" || phase == "applying" || phase == "restarting";
}

std::string updateStatusTitle(std::string_view phase, std::string_view version) {
    std::string title;
    if (phase == "checking")
        title = "正在检查更新…";
    else if (phase == "available")
        title = "发现新版本";
    else if (phase == "downloading")
        title = "正在下载更新";
    else if (phase == "switching")
        title = "正在切换更新源";
    else if (phase == "verifying")
        title = "正在校验更新包";
    else if (phase == "ready")
        title = "更新已就绪";
    else if (phase == "applying")
        title = "正在安装更新";
    else if (phase == "restarting")
        title = "正在重启点屿";
    else if (phase == "completed")
        title = "更新已完成";
    else if (phase == "failed")
        title = "更新未完成";
    else if (phase == "cancelled")
        title = "已取消更新";
    else if (phase == "skipped")
        title = "已跳过此次更新";
    else
        title = "已是最新版本";

    if (!version.empty() && phase != "idle") {
        title += " · v";
        title += version;
    }
    return title;
}

std::string updateStatusDetail(const SoftwareUpdateState& state) {
    if (state.phase == "downloading") {
        std::string msg = "已下载 " + formatMegabytes(state.receivedBytes) + " MB";
        if (state.totalBytes > 0) {
            msg += " / " + formatMegabytes(state.totalBytes) + " MB";
        }
        return msg;
    }
    if (!state.message.empty()) {
        return state.message;
    }
    if (state.phase == "ready") {
        return "更新包 SHA-256 校验通过，点击重启即可由 DotIsle.Updater.exe 完成原子替换";
    }
    if (state.phase == "available") {
        return "检测到可用新版本，可立即通过原生更新器下载并校验安装";
    }
    return "通过 DotIsle.Updater.exe 检查 GitCode / GitHub 双源签名更新包";
}

UpdateActionSpec updatePrimaryAction(std::string_view phase) {
    if (phase == "available") return {"下载更新", "updateDownload", true};
    if (phase == "ready") return {"重启并安装", "updateInstall", true};
    if (phase == "downloading" || phase == "switching" || phase == "verifying") {
        return {"取消下载", "updateCancel", true};
    }
    if (phase == "checking" || phase == "applying" || phase == "restarting") {
        return {"处理中…", "", false};
    }
    return {"检查更新", "updateCheck", true};
}

float updateProgressFraction(const SoftwareUpdateState& state) noexcept {
    if (state.phase == "ready" || state.phase == "completed") return 1.0f;
    if (state.phase == "verifying") return 0.92f;
    if (state.phase == "downloading" && state.totalBytes > 0) {
        return std::clamp(
            static_cast<float>(static_cast<double>(state.receivedBytes) / static_cast<double>(state.totalBytes)), 0.0f,
            1.0f);
    }
    if (state.phase == "checking") return 0.25f;
    return 0.0f;
}

std::string normalizeStartPage(std::string_view raw) {
    const std::string low = toLowerAscii(trimAscii(raw));
    if (low == "island" || low == "island_core") return "island";
    if (low == "focus_clipboard") return "focus_clipboard";
    if (low == "widgets") return "widgets";
    if (low == "music_lyrics" || low == "music" || low == "lyrics") return "music_lyrics";
    if (low == "notifications_devices" || low == "notifications") return "notifications_devices";
    if (low == "ai_quota" || low == "ai" || low == "quota") return "ai_quota";
    if (low == "mail_verify" || low == "mailbox" || low == "mail") return "mail_verify";
    if (low == "health_reminders" || low == "health" || low == "reminders") return "health_reminders";
    if (low == "system") return "system";
    // Losslessly preserve legacy start-page values so settings.json round-trips
    // without losing intent while still mapping cleanly to the 9 active pages.
    if (low == "overview" || low == "appearance" || low == "integrations" || low == "timers" || low == "todos" ||
        low == "focus" || low == "settings") {
        return low;
    }
    return "island";
}

int startPageIndex(std::string_view page) noexcept {
    const std::string norm = normalizeStartPage(page);
    if (norm == "island" || norm == "overview" || norm == "appearance") return 0;
    if (norm == "focus_clipboard" || norm == "timers" || norm == "todos" || norm == "focus") return 1;
    if (norm == "widgets") return 2;
    if (norm == "music_lyrics") return 3;
    if (norm == "notifications_devices" || norm == "integrations") return 4;
    if (norm == "ai_quota") return 5;
    if (norm == "mail_verify") return 6;
    if (norm == "health_reminders") return 7;
    if (norm == "system" || norm == "settings") return 8;
    return 0;
}

std::string startPageByIndex(int index) {
    switch (std::clamp(index, 0, 8)) {
    case 0:
        return "island";
    case 1:
        return "focus_clipboard";
    case 2:
        return "widgets";
    case 3:
        return "music_lyrics";
    case 4:
        return "notifications_devices";
    case 5:
        return "ai_quota";
    case 6:
        return "mail_verify";
    case 7:
        return "health_reminders";
    case 8:
        return "system";
    default:
        return "island";
    }
}

std::string normalizeUpdateChannel(std::string_view raw) {
    const std::string low = toLowerAscii(trimAscii(raw));
    if (low == "beta") return "beta";
    return "stable";
}

std::string normalizeUpdateSource(std::string_view raw) {
    const std::string low = toLowerAscii(trimAscii(raw));
    if (low == "github") return "github";
    if (low == "gitee") return "gitee";
    return "gitcode";
}

} // namespace dotisle::cc
