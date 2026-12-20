#pragma once
#include "ai_session.h"
#include <windows.h>
#undef GetObject
#include <winhttp.h>
#include "handles.h"
#include <winrt/Windows.Data.Json.h>
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace island {

/// 原版 AI 额度扩展引擎（1:1 复刻 Rust/crates/lyric-native/src/ai_quota*.rs）。
/// 支持 Codex / Claude / Antigravity / Cursor 本机实时额度读取、DPAPI 解密凭证、
/// 以及 DeepSeek / OpenRouter / Kimi / GLM / New API / Sub2API 等外部来源查询。
/// 采用常驻后台线程 + 有界并发探测 + 共享 WinHTTP 会话 + 增量发布，triggerRefresh 永不阻塞 Named Pipe IPC 线程。
class AiQuotaMonitor {
public:
    using Object = winrt::Windows::Data::Json::JsonObject;
    using Array = winrt::Windows::Data::Json::JsonArray;
    using HttpHook =
        std::function<std::optional<std::string>(HINTERNET session, const std::wstring& url, const std::wstring& method,
                                                 const std::vector<std::pair<std::wstring, std::wstring>>& headers,
                                                 const std::string& body, bool ignoreSelfSigned, int timeoutMs)>;

    AiQuotaMonitor() = default;
    ~AiQuotaMonitor();

    /// 返回全部 41 个原版来源目录（catalog）。
    static Array catalog();

    /// 构建发给 Go 控制中心的完整 state["aiQuota"] 对象（含 settings / readings / pending / nativeSources / catalog / profiles）。
    Object snapshot(const Object& settingsObj, const Array& profilesArr, const std::filesystem::path& dataDir);

    /// 当配置或来源变化时触发一次后台异步刷新（微秒级返回，绝对不阻塞调用线程）。
    void triggerRefresh(const Object& settingsObj, const Array& profilesArr, const std::filesystem::path& dataDir,
                        bool force = false);

    /// 校验来源 ID 是否为 32 位小写十六进制字符串。
    static bool isValidProfileId(std::wstring_view id);

    /// 校验待添加的来源配置（对应原版 Profile::valid）。
    static bool validateProfile(const Object& profile, std::wstring* errorOut = nullptr);

    /// 删除指定来源的 DPAPI 凭证文件并清理缓存读数。
    void removeSource(const std::wstring& id, const std::filesystem::path& dataDir);

    /// 停止后台线程并释放共享 WinHTTP 会话（仅在进程退出析构或测试清理时调用）。
    void stop();

    /// 仅供单元测试注入 HTTP 传输钩子（传空恢复真实 WinHTTP 请求）。
    void setHttpHookForTest(HttpHook hook);

    /// 任务栏/侧边空闲态轻量配额主摘要（供空闲三级回退链使用）。
    struct PrimarySummary {
        bool configured = false;     // 用户已启用且至少配置了一个来源
        bool available = false;      // 当前是否满足“连续失败 < tolerance 且有可读数据”
        std::wstring provider;       // 来源标识（codex/claude/antigravity/cursor/external）
        std::wstring name;           // 主力模型或来源展示名称
        int remainingPct = -1;       // 0..100，-1 表示未知
        std::wstring resetLabel;     // 重置倒计时短文案（如 "3h 12m"）
        int consecutiveFailures = 0; // 最近连续失败次数
    };

    PrimarySummary primarySummary(int failureTolerance = 2) const;

    /// 返回当前各来源的轻量额度读数列表，供实时 AI 会话追踪层与 Token 用量联动。
    std::vector<ai_session::QuotaSummaryInput> quotaInputs() const;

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

    struct Job {
        uint64_t gen = 0;
        bool enabled = false;
        bool codex = false;
        bool claude = false;
        bool antigravity = false;
        bool cursor = false;
        std::vector<std::tuple<std::wstring, std::wstring, std::wstring, std::wstring>> profiles;
        std::filesystem::path dataDir;
    };

    mutable std::mutex mutex;
    std::mutex sessionMutex;
    std::condition_variable cv;
    UniqueWinHttp httpSession;
    std::vector<Reading> readings;
    std::unordered_map<std::wstring, uint64_t> removedAtGen;
    PrimarySummary lastValidSummary{};
    bool lastConfigured = false;
    int consecutiveFailures = 0;
    Job nextJob{};
    uint64_t latestGen = 0;
    std::atomic<uint64_t> latestGenAtomic{0};
    bool stopping = false;
    std::atomic<bool> pending{false};
    int64_t lastPollSec = 0;
    HttpHook httpHook;
    std::jthread worker;

    HINTERNET ensureHttpSession();
    static Object readingToJson(const Reading& r);
    static PrimarySummary computePrimarySummary(const std::vector<Reading>& list, bool configured, int64_t nowSec);
    void workerLoop(std::stop_token stop);
};

} // namespace island
