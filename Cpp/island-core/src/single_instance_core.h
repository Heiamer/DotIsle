#pragma once
// 跨平台纯 C++23 单实例重复启动唤醒与激活核心逻辑。
// 负责命名内核事件名称规范化以及重复启动时“信号唤醒 + 管道回退”的状态机编排。

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace island::single_instance {

enum class DuplicateAction {
    PrimaryAcquired,
    ActivatedExisting,
    ActivationFailed,
};

struct DuplicateOps {
    /// 通过命名事件唤醒已有实例并等待确认（返回 true 表示已有实例已确认收到激活）。
    std::function<bool()> signalNamedEventAndAwait;
    /// 回退路径：通过本地控制命名管道发送 settings 激活指令（返回 true 表示已有实例受理）。
    std::function<bool()> signalPipeFallback;
};

namespace detail {

inline std::string sanitizeKernelSuffix(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (char ch : raw) {
        const auto code = static_cast<uint32_t>(static_cast<unsigned char>(ch));
        const bool isAlphaNum =
            (code >= static_cast<uint32_t>('a') && code <= static_cast<uint32_t>('z')) ||
            (code >= static_cast<uint32_t>('A') && code <= static_cast<uint32_t>('Z')) ||
            (code >= static_cast<uint32_t>('0') && code <= static_cast<uint32_t>('9'));
        if (isAlphaNum || ch == '.' || ch == '_' || ch == '-') {
            out.push_back(ch);
        } else {
            out.push_back('_');
        }
    }
    if (out.empty()) out = "default";
    return out;
}

} // namespace detail

/// 为当前控制管道名生成隔离的“激活已有实例”命名事件名称。
inline std::string buildActivateEventName(std::string_view pipeName) {
    return "Local\\DotIsle.Activate." + detail::sanitizeKernelSuffix(pipeName);
}

/// 为当前控制管道名生成隔离的“激活确认（Ack）”命名事件名称。
inline std::string buildActivateAckEventName(std::string_view pipeName) {
    return "Local\\DotIsle.Activated." + detail::sanitizeKernelSuffix(pipeName);
}

/// 决定重复启动时的处理动作：
/// - 若当前进程成功持有单实例互斥锁，返回 PrimaryAcquired。
/// - 若已有实例运行，先尝试命名事件唤醒并等待确认；未获确认时尝试管道 IPC 回退。
/// - 任一激活路径成功即返回 ActivatedExisting，由调用方静默退出而不弹通用报错框。
inline DuplicateAction resolveDuplicateInstance(bool mutexAlreadyExists, const DuplicateOps& ops) {
    if (!mutexAlreadyExists) {
        return DuplicateAction::PrimaryAcquired;
    }
    if (ops.signalNamedEventAndAwait && ops.signalNamedEventAndAwait()) {
        return DuplicateAction::ActivatedExisting;
    }
    if (ops.signalPipeFallback && ops.signalPipeFallback()) {
        return DuplicateAction::ActivatedExisting;
    }
    return DuplicateAction::ActivationFailed;
}

} // namespace island::single_instance
