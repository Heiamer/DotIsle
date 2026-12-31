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

/// 单实例命名管道回退的标准 v1 请求载荷（与服务端 reply() 的 version == 1 契约严格对齐）。
inline constexpr std::string_view kPipeFallbackSettingsPayload =
    "{\"version\":1,\"command\":\"settings\"}\n";

inline constexpr std::string_view buildPipeFallbackSettingsPayload() noexcept {
    return kPipeFallbackSettingsPayload;
}

namespace detail {

class StrictJsonResponseScanner {
public:
    explicit StrictJsonResponseScanner(std::string_view input) noexcept : s_(input) {}

    bool parseRootObjectForSuccess(bool& outSuccess) noexcept {
        outSuccess = false;
        skipWs();
        if (pos_ >= s_.size() || s_[pos_] != '{') return false;
        ++pos_;
        skipWs();
        if (pos_ < s_.size() && s_[pos_] == '}') {
            ++pos_;
            skipWs();
            return pos_ == s_.size();
        }
        while (pos_ < s_.size()) {
            std::string key;
            if (!parseString(key)) return false;
            skipWs();
            if (pos_ >= s_.size() || s_[pos_] != ':') return false;
            ++pos_;
            skipWs();
            bool boolVal = false;
            bool isBool = false;
            if (!parseValue(0, &isBool, &boolVal)) return false;
            if (key == "success") {
                outSuccess = isBool && boolVal;
            }
            skipWs();
            if (pos_ < s_.size() && s_[pos_] == ',') {
                ++pos_;
                skipWs();
                continue;
            }
            if (pos_ < s_.size() && s_[pos_] == '}') {
                ++pos_;
                skipWs();
                return pos_ == s_.size();
            }
            return false;
        }
        return false;
    }

private:
    std::string_view s_;
    std::size_t pos_ = 0;

    void skipWs() noexcept {
        while (pos_ < s_.size()) {
            const char c = s_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool parseString(std::string& out) noexcept {
        if (pos_ >= s_.size() || s_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < s_.size()) {
            const char c = s_[pos_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20u) return false;
            if (c == '\\') {
                if (pos_ >= s_.size()) return false;
                const char esc = s_[pos_++];
                switch (esc) {
                case '"': case '\\': case '/': out.push_back(esc); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    if (pos_ + 4 > s_.size()) return false;
                    for (std::size_t i = 0; i < 4; ++i) {
                        const char h = s_[pos_ + i];
                        const bool hex = (h >= '0' && h <= '9') || (h >= 'a' && h <= 'f') || (h >= 'A' && h <= 'F');
                        if (!hex) return false;
                    }
                    pos_ += 4;
                    out.push_back('?');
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

    bool parseNumber() noexcept {
        if (pos_ < s_.size() && s_[pos_] == '-') ++pos_;
        if (pos_ >= s_.size()) return false;
        if (s_[pos_] == '0') {
            ++pos_;
        } else if (s_[pos_] >= '1' && s_[pos_] <= '9') {
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        } else {
            return false;
        }
        if (pos_ < s_.size() && s_[pos_] == '.') {
            ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') return false;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        if (pos_ < s_.size() && (s_[pos_] == 'e' || s_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < s_.size() && (s_[pos_] == '+' || s_[pos_] == '-')) ++pos_;
            if (pos_ >= s_.size() || s_[pos_] < '0' || s_[pos_] > '9') return false;
            while (pos_ < s_.size() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        return true;
    }

    bool parseValue(int depth, bool* outIsBool, bool* outBoolVal) noexcept {
        if (depth > 16) return false;
        skipWs();
        if (pos_ >= s_.size()) return false;
        const char c = s_[pos_];
        if (c == '"') {
            std::string tmp;
            return parseString(tmp);
        }
        if (c == '{') {
            ++pos_;
            skipWs();
            if (pos_ < s_.size() && s_[pos_] == '}') {
                ++pos_;
                return true;
            }
            while (pos_ < s_.size()) {
                std::string k;
                if (!parseString(k)) return false;
                skipWs();
                if (pos_ >= s_.size() || s_[pos_] != ':') return false;
                ++pos_;
                if (!parseValue(depth + 1, nullptr, nullptr)) return false;
                skipWs();
                if (pos_ < s_.size() && s_[pos_] == ',') {
                    ++pos_;
                    skipWs();
                    continue;
                }
                if (pos_ < s_.size() && s_[pos_] == '}') {
                    ++pos_;
                    return true;
                }
                return false;
            }
            return false;
        }
        if (c == '[') {
            ++pos_;
            skipWs();
            if (pos_ < s_.size() && s_[pos_] == ']') {
                ++pos_;
                return true;
            }
            while (pos_ < s_.size()) {
                if (!parseValue(depth + 1, nullptr, nullptr)) return false;
                skipWs();
                if (pos_ < s_.size() && s_[pos_] == ',') {
                    ++pos_;
                    continue;
                }
                if (pos_ < s_.size() && s_[pos_] == ']') {
                    ++pos_;
                    return true;
                }
                return false;
            }
            return false;
        }
        if (s_.substr(pos_, 4) == "true") {
            pos_ += 4;
            if (outIsBool) *outIsBool = true;
            if (outBoolVal) *outBoolVal = true;
            return true;
        }
        if (s_.substr(pos_, 5) == "false") {
            pos_ += 5;
            if (outIsBool) *outIsBool = true;
            if (outBoolVal) *outBoolVal = false;
            return true;
        }
        if (s_.substr(pos_, 4) == "null") {
            pos_ += 4;
            return true;
        }
        return parseNumber();
    }
};

} // namespace detail

/// 严格校验单实例命名管道回退回包：仅当按行读取的 JSON 对象完整合法且显式包含 `"success": true` 时返回 true。
[[nodiscard]] inline bool isPipeFallbackSuccessResponse(std::string_view rawLine) noexcept {
    if (rawLine.empty()) return false;
    detail::StrictJsonResponseScanner scanner(rawLine);
    bool ok = false;
    return scanner.parseRootObjectForSuccess(ok) && ok;
}

} // namespace island::single_instance
