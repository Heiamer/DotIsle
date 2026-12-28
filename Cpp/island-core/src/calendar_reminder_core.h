#pragma once

// 纯 C++23 日历会前主动提醒与去重状态机（零 Win32/WinRT 依赖，支持 Linux ASan/UBSan 与 Windows MSVC 双端单测）。
// 职责：
// 1. 依据会前提醒窗口 leadMinutes（1..180 分钟）筛选即将开始的非全天、未取消日程；
// 2. 基于稳定实例键（sourceId|uid|startSec）执行内存 + 可选磁盘持久化去重，绝不重复刷屏；
// 3. 自动裁剪超过 24 小时已结束的历史去重记录，避免内存/磁盘无限增长；
// 4. 磁盘文件损坏时原样保留（绝不静默覆盖）并降级为内存去重。

#include "calendar_sync.h"
#include "config_backup.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace island::calendar_reminder {

inline constexpr std::string_view kReminderStateFileName = "calendar_reminders.json";
inline constexpr int64_t kRetentionAfterStartSec = 86400; // 会议开始 24 小时后自动清理去重记录
inline constexpr size_t kMaxPersistedEntries = 512;

struct DueMeetingReminder {
    std::string dedupeKey;
    std::string uid;
    std::string sourceId;
    std::string sourceName;
    std::string summary;
    std::string location;
    std::string meetingUrl;
    int64_t startSec = 0;
    int64_t endSec = 0;
    int64_t remainingSec = 0;
};

inline std::string makeReminderKey(std::string_view sourceId, std::string_view uid, int64_t startSec) {
    std::string key;
    key.reserve(sourceId.size() + uid.size() + 24);
    key.append(sourceId);
    key.push_back('|');
    key.append(uid);
    key.push_back('|');
    key.append(std::to_string(startSec));
    return key;
}

class CalendarReminderEngine {
public:
    /// 从 dataDir/calendar_reminders.json 加载历史已提醒键（损坏文件原样保留，不阻断内存去重）。
    bool load(const std::filesystem::path& dataDir, int64_t nowSec) {
        dataDir_ = dataDir;
        reminded_.clear();
        diskCorrupted_ = false;
        loadError_.clear();

        if (dataDir_.empty()) return true;
        const auto filePath = stateFilePath();
        std::error_code ec;
        if (!std::filesystem::exists(filePath, ec) || ec) {
            return true;
        }
        const auto st = std::filesystem::symlink_status(filePath, ec);
        if (ec || std::filesystem::is_symlink(st) || !std::filesystem::is_regular_file(st)) {
            diskCorrupted_ = true;
            loadError_ = "calendar_reminders.json 不是普通文件或为符号链接，已保留原文件";
            return false;
        }

        std::ifstream ifs(filePath, std::ios::binary);
        if (!ifs) {
            diskCorrupted_ = true;
            loadError_ = "无法打开 calendar_reminders.json，已保留原文件";
            return false;
        }
        std::string raw(256 * 1024 + 1, '\0');
        ifs.read(raw.data(), static_cast<std::streamsize>(raw.size()));
        const auto got = static_cast<size_t>(ifs.gcount());
        if (got == 0 || got > 256 * 1024) {
            diskCorrupted_ = true;
            loadError_ = "calendar_reminders.json 大小异常，已保留原文件";
            return false;
        }
        raw.resize(got);

        island::backup::JsonValue root;
        std::string parseErr;
        if (!island::backup::parseJsonStrict(raw, root, &parseErr) || !root.isObject()) {
            diskCorrupted_ = true;
            loadError_ = "calendar_reminders.json 格式损坏，已保留原文件";
            return false;
        }
        const auto& obj = root.asObject();
        const auto entriesIt = obj.find("reminded");
        if (entriesIt == obj.end() || !entriesIt->second.isObject()) {
            diskCorrupted_ = true;
            loadError_ = "calendar_reminders.json 缺少 reminded 对象，已保留原文件";
            return false;
        }
        for (const auto& [k, v] : entriesIt->second.asObject()) {
            if (!v.isNumber()) continue;
            const int64_t startSec = static_cast<int64_t>(v.asNumber());
            if (startSec > 0 && (nowSec <= 0 || startSec + kRetentionAfterStartSec >= nowSec)) {
                reminded_[k] = startSec;
            }
        }
        return true;
    }

    /// 评估当前日程列表，返回首次进入会前提醒窗口的会议列表（按 startSec 升序），并记录去重。
    std::vector<DueMeetingReminder> evaluate(
        const std::vector<island::calendar::CalendarEvent>& events,
        int64_t nowSec,
        int leadMinutes) {
        std::vector<DueMeetingReminder> due;
        if (nowSec <= 0) return due;

        const int clampedLead = std::clamp(
            leadMinutes,
            island::calendar::kMinLeadMinutes,
            island::calendar::kMaxLeadMinutes);
        const int64_t windowSec = static_cast<int64_t>(clampedLead) * 60LL;

        bool stateChanged = pruneExpired(nowSec);

        for (const auto& ev : events) {
            if (ev.cancelled || ev.allDay) continue;
            if (ev.startSec <= nowSec) continue; // 已经开始或已过期，不再触发会前提醒
            const int64_t remaining = ev.startSec - nowSec;
            if (remaining > windowSec) continue;

            const std::string key = makeReminderKey(ev.sourceId, ev.uid, ev.startSec);
            if (reminded_.contains(key)) continue;

            reminded_.emplace(key, ev.startSec);
            stateChanged = true;

            DueMeetingReminder item;
            item.dedupeKey = key;
            item.uid = ev.uid;
            item.sourceId = ev.sourceId;
            item.sourceName = ev.sourceName;
            item.summary = ev.summary;
            item.location = ev.location;
            item.meetingUrl = ev.meetingUrl;
            item.startSec = ev.startSec;
            item.endSec = ev.endSec;
            item.remainingSec = remaining;
            due.push_back(std::move(item));
        }

        std::sort(due.begin(), due.end(), [](const DueMeetingReminder& a, const DueMeetingReminder& b) {
            if (a.startSec != b.startSec) return a.startSec < b.startSec;
            return a.dedupeKey < b.dedupeKey;
        });

        if (stateChanged) {
            enforceCapacity();
            persistIfAllowed();
        }
        return due;
    }

    bool hasReminded(std::string_view sourceId, std::string_view uid, int64_t startSec) const {
        return reminded_.contains(makeReminderKey(sourceId, uid, startSec));
    }

    size_t trackedCount() const noexcept { return reminded_.size(); }
    bool isDiskCorrupted() const noexcept { return diskCorrupted_; }
    const std::string& loadError() const noexcept { return loadError_; }

    void clearMemory() noexcept { reminded_.clear(); }

private:
    std::filesystem::path stateFilePath() const {
        return dataDir_ / std::filesystem::path(std::string(kReminderStateFileName));
    }

    bool pruneExpired(int64_t nowSec) {
        bool removed = false;
        for (auto it = reminded_.begin(); it != reminded_.end();) {
            if (it->second + kRetentionAfterStartSec < nowSec) {
                it = reminded_.erase(it);
                removed = true;
            } else {
                ++it;
            }
        }
        return removed;
    }

    void enforceCapacity() {
        while (reminded_.size() > kMaxPersistedEntries) {
            auto oldest = reminded_.begin();
            for (auto it = reminded_.begin(); it != reminded_.end(); ++it) {
                if (it->second < oldest->second) oldest = it;
            }
            reminded_.erase(oldest);
        }
    }

    void persistIfAllowed() {
        if (dataDir_.empty() || diskCorrupted_) return;
        island::backup::JsonValue::Object entries;
        for (const auto& [k, ts] : reminded_) {
            entries[k] = island::backup::JsonValue(static_cast<double>(ts));
        }
        island::backup::JsonValue::Object root;
        root["schemaVersion"] = island::backup::JsonValue(1);
        root["reminded"] = island::backup::JsonValue(std::move(entries));
        island::backup::BackupError err;
        (void)island::backup::atomicWriteFile(
            stateFilePath(),
            island::backup::serializePrettyJson(island::backup::JsonValue(std::move(root))),
            err);
    }

    std::filesystem::path dataDir_;
    std::unordered_map<std::string, int64_t> reminded_;
    bool diskCorrupted_ = false;
    std::string loadError_;
};

} // namespace island::calendar_reminder
