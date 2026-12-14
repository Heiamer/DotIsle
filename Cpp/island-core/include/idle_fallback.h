#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace island::idle {

/// 媒体 -> 空闲 4 阶段状态机（任务栏模式与侧边模式全局共享）。
enum class Phase {
    Playing,      // 活跃播放中
    PausedGrace,  // 暂停宽限期（保留曲目但停止波形/波浪动画）
    Debounce,     // 会话消失/切歌防抖空窗（保持上一帧 1.5-2.0s）
    Idle          // 确认进入空闲态，启用三级回退链
};

/// 空闲显示模式（对应 PRD §6.2 idleFallback.mode）。
enum class IdleMode {
    FallbackChain, // 智能回退链（推荐）
    AutoHide,      // 自动隐藏
    WakeIconOnly   // 仅留唤醒图标
};

/// 三级瀑布回退源标识。
enum class Source {
    None,
    AiQuota,         // 优先级 1：AI 配额
    WirelessBattery, // 优先级 2：真实在线无线外设电量
    SystemMetrics    // 优先级 3：系统性能兜底
};

/// 空闲回退策略配置（对齐 PRD §6.2 JSON Schema）。
struct Config {
    IdleMode mode = IdleMode::FallbackChain;
    int pauseGraceSeconds = 15;      // 0 / 15 / 30 / 60
    int sessionDebounceMs = 1800;    // 1500..2000ms
    int aiFailureTolerance = 2;      // 连续失败 >= 2 次才降级
    int batteryDisconnectGraceMs = 2000; // 外设全断开后延迟 2s 降级
    bool allowWheelSwitch = true;    // 悬停滚轮临时切换可用空闲项

    bool operator==(const Config&) const = default;
};

/// 实时输入的媒体与三大空闲数据源快照。
struct Inputs {
    uint64_t nowMs = 0;

    // 媒体状态
    bool hasMediaSession = false;
    bool mediaPlaying = false;

    // 优先级 1：AI 配额
    bool aiConfigured = false;
    bool aiAvailable = false;
    int aiConsecutiveFailures = 0;
    std::wstring aiName;
    int aiRemainingPct = -1;
    std::wstring aiResetLabel;

    // 优先级 2：无线外设电量（需为已连接且 0..100 的真实电量）
    struct BatteryItem {
        std::wstring name;
        int percent = -1;
    };
    std::vector<BatteryItem> wirelessBatteries;

    // 优先级 3：系统性能
    int cpuPercent = -1;
    int memPercent = -1;
    int gpuPercent = -1;
    double netRxKbps = -1.0;
    double netTxKbps = -1.0;
};

/// 单次裁决输出（供任务栏微条、侧边竖胶囊与控制中心实时状态预览共用）。
struct Decision {
    Phase phase = Phase::Idle;
    Source activeSource = Source::None;
    bool stopMediaAnimation = false; // PausedGrace/Idle 时立即停掉频谱与波浪时钟
    bool hideCapsule = false;        // AutoHide 模式下进入 Idle 时隐藏
    bool wakeIconOnly = false;       // WakeIconOnly 模式下仅留唤醒图标

    // 展示文案与数值
    std::wstring title;       // 主行（如 "Codex · 78%" / "WH-1000XM5 · 18%" / "CPU 22% · RAM 54%"）
    std::wstring subtitle;    // 副行（如 "3h 12m 后重置" / 另一台设备 / 实时网速或 GPU）
    int percent = -1;         // 0..100（供侧边竖胶囊进度微条与底部紧凑数字使用）
    bool lowAlert = false;    // 低电量 <20% 或低额度 <15% 琥珀/红提醒

    // 各源可用性（供设置页可视化预览 1. AI -> 2. 电量 -> 3. 性能）
    bool aiReady = false;
    bool batteryReady = false;
    bool systemReady = true;
    bool wheelOverridden = false;
    int availableCount = 0;

    bool operator==(const Decision&) const = default;
};

/// 有状态的空闲裁决引擎（同时追踪暂停宽限、离场防抖、外设断开 2s 宽限与滚轮临时覆盖）。
class Engine {
public:
    Decision evaluate(const Config& cfg, const Inputs& in);

    /// 鼠标悬停空闲胶囊滚轮切换（delta > 0 下一个，delta < 0 上一个）。
    void wheelStep(int delta);

    /// 切歌或恢复播放时清除临时滚轮覆盖，恢复默认优先级。
    void resetWheelOverride() noexcept { wheelOverride_ = Source::None; }

    /// 重置全部状态机计时器（用于模式重建或单测复位）。
    void reset() noexcept;

private:
    Phase phase_ = Phase::Idle;
    bool hadMedia_ = false;
    uint64_t pausedSinceMs_ = 0;
    uint64_t lostSessionSinceMs_ = 0;

    bool hadBattery_ = false;
    uint64_t batteryLostSinceMs_ = 0;
    Inputs::BatteryItem lastBattery_{};

    Source wheelOverride_ = Source::None;
    std::vector<Source> lastAvailable_;
};

/// 配置枚举与字符串互转工具（对齐 PRD §6.2 JSON 值）。
std::wstring modeToString(IdleMode m);
IdleMode modeFromString(std::wstring_view s);

} // namespace island::idle
