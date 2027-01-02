#pragma once
#include "calendar_winhttp_guard.h"
#include <winrt/Windows.Data.Json.h>
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace island {

/// 原版 AI 额度扩展引擎（1:1 复刻 Rust/crates/lyric-native/src/ai_quota*.rs）。
/// 支持 Codex / Claude / Antigravity / Cursor 本机实时额度读取、DPAPI 解密凭证、
/// 以及 DeepSeek / OpenRouter / Kimi / GLM / New API / Sub2API 等外部来源查询。
/// 采用常驻后台线程 + 条件变量唤醒，triggerRefresh 永不阻塞 Named Pipe IPC 线程。
class AiQuotaMonitor {
public:
    using Object = winrt::Windows::Data::Json::JsonObject;
    using Array = winrt::Windows::Data::Json::JsonArray;

    AiQuotaMonitor() = default;
    ~AiQuotaMonitor();

    /// 返回全部 41 个来源目录（catalog），包含 authKind / requiresDpapi / supportsLocalToggle / localSettingKey / samplerImplemented 能力元数据。
    static Array catalog();

    /// 构建发给 Go 控制中心的完整 state["aiQuota"] 对象（含 settings / readings / pending / nativeSources / catalog / profiles）。
    Object snapshot(const Object& settingsObj, const Array& profilesArr, const std::filesystem::path& dataDir);

    /// 当配置或来源变化时触发一次后台异步刷新（微秒级返回，绝对不阻塞调用线程）。
    void triggerRefresh(const Object& settingsObj, const Array& profilesArr, const std::filesystem::path& dataDir, bool force = false);

    /// 校验待添加的外部来源配置（委托给纯 C++23 ai_quota_catalog.h，拒绝本机开关源与未实现采样器源）。
    static bool validateProfile(const Object& profile, std::wstring* errorOut = nullptr);

    /// 删除指定来源的 DPAPI 凭证文件并清理缓存读数。
    void removeSource(const std::wstring& id, const std::filesystem::path& dataDir);

    /// 停止后台线程（仅在进程退出析构时调用）。
    void stop();

    /// 接收通过本机 HTTP Hook（POST /quota）或外部聚合工具推送的多平台额度 JSON，
    /// 解析后与原生采样结果去重合并（保留 15 分钟有效窗口），返回成功写入的来源数量。
    size_t ingestBridgePayload(std::string_view rawJson, int64_t nowSec);

    /// 返回单调递增的快照版本号（每次 readings / pending 变更递增）。
    uint64_t snapshotRevision() const noexcept { return stateRev.load(std::memory_order_acquire); }

    /// 任务栏/侧边空闲态轻量配额主摘要（供空闲三级回退链使用）。
    struct PrimarySummary {
        bool configured = false;         // 用户已启用且至少配置了一个来源
        bool available = false;          // 当前是否满足“连续失败 < tolerance 且有可读数据”
        std::wstring provider;           // 来源标识（codex/claude/antigravity/cursor/external）
        std::wstring name;               // 主力模型或来源展示名称
        int remainingPct = -1;           // 0..100，-1 表示未知
        std::wstring resetLabel;         // 重置倒计时短文案（如 "3h 12m"）
        int consecutiveFailures = 0;     // 最近连续失败次数
    };

    PrimarySummary primarySummary(int failureTolerance = 2) const;

private:
    struct Metric {
        std::wstring label;
        std::wstring value;
        int64_t resetAt = 0;
        uint64_t window = 0;
        double remaining = -1.0;
    };

    struct Reading {
        std::wstring id;
        std::wstring provider;
        std::wstring name;
        std::wstring status;
        std::wstring plan;
        double fiveHour = -1.0;
        double weekly = -1.0;
        int64_t sampledAt = 0;
        std::vector<Metric> metrics;
    };

    struct ProfileJob {
        std::wstring id;
        std::wstring provider;
        std::wstring site;
        std::wstring name;
        std::wstring legacyPlaintextToken; // 仅用于检测旧明文配置并迁移至 DPAPI（或安全拒绝），绝不回退明文持久化
    };

    struct Job {
        uint64_t gen = 0;
        bool enabled = false;
        bool codex = false;
        bool claude = false;
        bool antigravity = false;
        bool cursor = false;
        bool gemini = false;
        bool copilot = false;
        bool localBridge = false;
        std::wstring localBridgeUrl;
        std::vector<ProfileJob> profiles;
        std::filesystem::path dataDir;
    };

    struct HistoryPoint {
        int64_t at = 0;
        std::wstring provider;
        std::wstring label;
        double remaining = -1.0;
        int64_t resetAt = 0;
    };

    mutable std::mutex mutex;
    std::condition_variable cv;
    std::vector<Reading> readings;
    std::vector<Reading> pushedReadings;
    std::vector<HistoryPoint> history;
    PrimarySummary lastValidSummary{};
    bool lastConfigured = false;
    int consecutiveFailures = 0;
    Job nextJob{};
    uint64_t latestGen = 0;
    bool stopping = false;
    std::atomic<bool> pending{false};
    std::atomic<uint64_t> stateRev{1};
    int64_t lastPollSec = 0;
    Array cachedCatalog{nullptr};
    calendar::CancelGroup cancelGroup;
    std::jthread worker;

    static Object readingToJson(const Reading& r);
    static Object detectLocalToolsJson();
    void workerLoop(std::stop_token stop);
};

} // namespace island
