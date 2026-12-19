#include "idle_fallback.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace island::idle {

namespace {

std::wstring formatNetCompact(double rxKbps, double txKbps) {
    auto fmt = [](double kbps) -> std::wstring {
        if (kbps < 0.0) return L"0K";
        wchar_t buf[32]{};
        if (kbps >= 1024.0) {
            swprintf_s(buf, L"%.1fM", kbps / 1024.0);
        } else {
            swprintf_s(buf, L"%.0fK", kbps);
        }
        return buf;
    };
    return L"↓" + fmt(rxKbps) + L" ↑" + fmt(txKbps);
}

} // namespace

void Engine::reset() noexcept {
    phase_ = Phase::Idle;
    hadMedia_ = false;
    pausedSinceMs_ = 0;
    lostSessionSinceMs_ = 0;
    hadBattery_ = false;
    batteryLostSinceMs_ = 0;
    lastBattery_ = {};
    wheelOverride_ = Source::None;
    lastAvailable_.clear();
}

void Engine::wheelStep(int delta) {
    if (delta == 0 || lastAvailable_.size() <= 1) return;
    auto it = std::find(lastAvailable_.begin(), lastAvailable_.end(), wheelOverride_);
    size_t idx = (it == lastAvailable_.end()) ? 0 : static_cast<size_t>(std::distance(lastAvailable_.begin(), it));
    const size_t n = lastAvailable_.size();
    if (delta > 0) {
        idx = (idx + 1) % n;
    } else {
        idx = (idx + n - 1) % n;
    }
    wheelOverride_ = lastAvailable_[idx];
}

Decision Engine::evaluate(const Config& cfg, const Inputs& in) {
    Decision out{};

    // 1. 媒体 -> 空闲状态流转（Playing -> PausedGrace -> Debounce -> Idle）
    const uint64_t graceMs = static_cast<uint64_t>(std::clamp(cfg.pauseGraceSeconds, 0, 300)) * 1000ULL;
    const uint64_t debounceMs = static_cast<uint64_t>(std::clamp(cfg.sessionDebounceMs, 0, 5000));

    if (in.hasMediaSession && in.mediaPlaying) {
        phase_ = Phase::Playing;
        hadMedia_ = true;
        pausedSinceMs_ = 0;
        lostSessionSinceMs_ = 0;
        wheelOverride_ = Source::None;
    } else if (in.hasMediaSession && !in.mediaPlaying) {
        hadMedia_ = true;
        lostSessionSinceMs_ = 0;
        if (graceMs == 0) {
            phase_ = Phase::Idle;
        } else {
            if (pausedSinceMs_ == 0) pausedSinceMs_ = in.nowMs;
            if (in.nowMs >= pausedSinceMs_ && (in.nowMs - pausedSinceMs_) >= graceMs) {
                phase_ = Phase::Idle;
            } else {
                phase_ = Phase::PausedGrace;
            }
        }
    } else {
        // 无活跃会话：若此前有媒体则先走离场防抖（过滤切歌/浏览器切页空窗）
        pausedSinceMs_ = 0;
        if (!hadMedia_ || debounceMs == 0) {
            phase_ = Phase::Idle;
            lostSessionSinceMs_ = 0;
        } else {
            if (lostSessionSinceMs_ == 0) lostSessionSinceMs_ = in.nowMs;
            if (in.nowMs >= lostSessionSinceMs_ && (in.nowMs - lostSessionSinceMs_) >= debounceMs) {
                phase_ = Phase::Idle;
                hadMedia_ = false;
            } else {
                phase_ = Phase::Debounce;
            }
        }
    }

    out.phase = phase_;
    out.stopMediaAnimation = (phase_ != Phase::Playing);

    // 2. 评估三大空闲数据源实时可用性（无论当前是否在 Idle，控制中心预览都需要）
    const int aiTol = std::clamp(cfg.aiFailureTolerance, 1, 10);
    out.aiReady = in.aiConfigured && in.aiAvailable && in.aiRemainingPct >= 0 && in.aiConsecutiveFailures < aiTol;

    // 筛选有效无线外设电量（0..100），按最低电量优先排序
    std::vector<Inputs::BatteryItem> validBats;
    validBats.reserve(in.wirelessBatteries.size());
    for (const auto& b : in.wirelessBatteries) {
        if (b.percent >= 0 && b.percent <= 100 && !b.name.empty()) {
            validBats.push_back(b);
        }
    }
    std::sort(validBats.begin(), validBats.end(), [](const auto& a, const auto& b) {
        if (a.percent != b.percent) return a.percent < b.percent;
        return a.name < b.name;
    });

    const uint64_t batGraceMs = static_cast<uint64_t>(std::clamp(cfg.batteryDisconnectGraceMs, 0, 10000));
    Inputs::BatteryItem activeBat{};
    bool batFromGrace = false;
    if (!validBats.empty()) {
        hadBattery_ = true;
        batteryLostSinceMs_ = 0;
        lastBattery_ = validBats.front();
        activeBat = lastBattery_;
        out.batteryReady = true;
    } else if (hadBattery_ && batGraceMs > 0) {
        if (batteryLostSinceMs_ == 0) batteryLostSinceMs_ = in.nowMs;
        if (in.nowMs >= batteryLostSinceMs_ && (in.nowMs - batteryLostSinceMs_) < batGraceMs) {
            activeBat = lastBattery_;
            out.batteryReady = true;
            batFromGrace = true;
        } else {
            hadBattery_ = false;
            batteryLostSinceMs_ = 0;
            out.batteryReady = false;
        }
    } else {
        out.batteryReady = false;
    }

    out.systemReady = true; // 系统性能作为最终兜底恒可用

    // 构建可用源列表（用于滚轮临时切换）
    lastAvailable_.clear();
    if (out.aiReady) lastAvailable_.push_back(Source::AiQuota);
    if (out.batteryReady) lastAvailable_.push_back(Source::WirelessBattery);
    lastAvailable_.push_back(Source::SystemMetrics);
    out.availableCount = static_cast<int>(lastAvailable_.size());

    if (phase_ != Phase::Idle) {
        out.activeSource = Source::None;
        return out;
    }

    // 3. 空闲模式策略分支
    if (cfg.mode == IdleMode::AutoHide) {
        out.hideCapsule = true;
        out.activeSource = Source::None;
        return out;
    }
    if (cfg.mode == IdleMode::WakeIconOnly) {
        out.wakeIconOnly = true;
        out.activeSource = Source::None;
        out.title = L"DotIsle";
        return out;
    }

    // 4. 三级回退优先级裁决（支持滚轮临时覆盖）
    Source picked = lastAvailable_.front();
    if (cfg.allowWheelSwitch && wheelOverride_ != Source::None) {
        if (std::find(lastAvailable_.begin(), lastAvailable_.end(), wheelOverride_) != lastAvailable_.end()) {
            picked = wheelOverride_;
            out.wheelOverridden = (picked != lastAvailable_.front());
        } else {
            wheelOverride_ = Source::None;
        }
    }
    out.activeSource = picked;

    switch (picked) {
    case Source::AiQuota: {
        int pct = std::clamp(in.aiRemainingPct, 0, 100);
        std::wstring label = in.aiName.empty() ? L"AI 配额" : in.aiName;
        out.title = label + L" · 剩余 " + std::to_wstring(pct) + L"%";
        out.subtitle = in.aiResetLabel.empty() ? L"AI 配额健康" : in.aiResetLabel;
        out.percent = pct;
        out.lowAlert = (pct < 15);
        break;
    }
    case Source::WirelessBattery: {
        int pct = std::clamp(activeBat.percent, 0, 100);
        out.title = activeBat.name + L" · " + std::to_wstring(pct) + L"%";
        if (!batFromGrace && validBats.size() >= 2) {
            out.subtitle = validBats[1].name + L" · " + std::to_wstring(validBats[1].percent) + L"%";
        } else {
            out.subtitle = pct < 20 ? L"电量偏低" : L"无线外设在线";
        }
        out.percent = pct;
        out.lowAlert = (pct < 20);
        break;
    }
    case Source::SystemMetrics:
    default: {
        int cpu = std::clamp(in.cpuPercent >= 0 ? in.cpuPercent : 0, 0, 100);
        int mem = std::clamp(in.memPercent >= 0 ? in.memPercent : 0, 0, 100);
        out.title = L"CPU " + std::to_wstring(cpu) + L"% · RAM " + std::to_wstring(mem) + L"%";
        if (in.netRxKbps >= 0.0 || in.netTxKbps >= 0.0) {
            out.subtitle = formatNetCompact(std::max(0.0, in.netRxKbps), std::max(0.0, in.netTxKbps));
        } else if (in.gpuPercent >= 0) {
            out.subtitle = L"GPU " + std::to_wstring(std::clamp(in.gpuPercent, 0, 100)) + L"%";
        } else {
            out.subtitle = L"系统性能";
        }
        out.percent = cpu;
        out.lowAlert = (cpu >= 90 || mem >= 90);
        break;
    }
    }
    return out;
}

std::wstring modeToString(IdleMode m) {
    switch (m) {
    case IdleMode::AutoHide:
        return L"AutoHide";
    case IdleMode::WakeIconOnly:
        return L"WakeIconOnly";
    case IdleMode::FallbackChain:
    default:
        return L"FallbackChain";
    }
}

IdleMode modeFromString(std::wstring_view s) {
    if (s == L"AutoHide") return IdleMode::AutoHide;
    if (s == L"WakeIconOnly") return IdleMode::WakeIconOnly;
    return IdleMode::FallbackChain;
}

} // namespace island::idle
