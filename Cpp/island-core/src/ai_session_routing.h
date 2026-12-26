#pragma once

// 纯 C++23 AI 会话问答/审批动作路由与校验核心模块（零 Win32/WinRT 依赖，支持 Linux ASan/UBSan 与 Windows MSVC 双端测试）。
// 职责：
// 1. 为 AskUserQuestion 与权限审批生成唯一、无截断折叠的卡片控制动作 ID；
// 2. 严格解析灵动岛卡片动作载荷（<sessionId>/<action>[@<pendingToken>]），拒绝非法索引与畸形 payload；
// 3. 严格区分问答提示（PromptKind::Question）与权限审批（PromptKind::Permission），杜绝空回复/取消/交还被误报为“已批准”。

#include "ai_session.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace island::ai_session::routing {

inline constexpr size_t kMaxInlineQuestionOptions = 6;
inline constexpr size_t kMaxExtensionControlSlots = 8;

struct CardButtonSpec {
    std::string id;
    std::string label;
    bool enabled = true;
    bool operator==(const CardButtonSpec&) const = default;
};

struct ParsedActionRoute {
    enum class Kind {
        Invalid,
        Focus,
        Respond,
    };

    Kind kind = Kind::Invalid;
    std::string sessionId;
    std::string action;
    std::string reply;
    std::string pendingToken;
    std::string errorMessage;
};

struct RespondValidation {
    bool ok = false;
    std::string normalizedAction;
    std::string feedback;
    std::string errorMessage;
};

inline std::string trimAsciiCopy(std::string_view sv) {
    size_t b = 0;
    while (b < sv.size() && std::isspace(static_cast<unsigned char>(sv[b]))) ++b;
    size_t e = sv.size();
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1]))) --e;
    return std::string(sv.substr(b, e - b));
}

inline std::string toLowerAsciiCopy(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char c : sv) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

inline bool containsControlChars(std::string_view sv) noexcept {
    for (unsigned char c : sv) {
        if (c < 0x20 || c == 0x7F) return true;
    }
    return false;
}

inline bool isHandoffOrCancelVerb(std::string_view action) {
    const std::string lower = toLowerAsciiCopy(trimAsciiCopy(action));
    return lower == "handoff" || lower == "terminal" || lower == "cancel" ||
           lower == "dismiss" || lower == "return_to_terminal";
}

/// 严格解析非负十进制选项索引，拒绝空串、符号、前导/尾随空白、非数字字符与溢出。
inline std::optional<size_t> parseStrictOptionIndex(std::string_view digits) noexcept {
    if (digits.empty() || digits.size() > 18) return std::nullopt;
    size_t value = 0;
    constexpr size_t kMaxBeforeMul = (std::numeric_limits<size_t>::max)() / 10;
    for (unsigned char c : digits) {
        if (c < '0' || c > '9') return std::nullopt;
        const size_t digit = static_cast<size_t>(c - '0');
        if (value > kMaxBeforeMul || (value == kMaxBeforeMul && digit > (std::numeric_limits<size_t>::max)() % 10)) {
            return std::nullopt;
        }
        value = value * 10 + digit;
    }
    return value;
}

/// 按 UTF-8 码点截断显示文本（不切碎多字节 UTF-8 序列），用于卡片按钮标签构造。
inline std::string clipUtf8Display(std::string_view raw, size_t maxCodePoints) {
    const std::string trimmed = trimAsciiCopy(raw);
    if (maxCodePoints == 0 || trimmed.empty()) return {};
    size_t count = 0;
    size_t bytePos = 0;
    size_t cutAtMinusOne = 0;
    while (bytePos < trimmed.size()) {
        const unsigned char lead = static_cast<unsigned char>(trimmed[bytePos]);
        size_t charLen = 1;
        if ((lead & 0xE0) == 0xC0) charLen = 2;
        else if ((lead & 0xF0) == 0xE0) charLen = 3;
        else if ((lead & 0xF8) == 0xF0) charLen = 4;
        if (bytePos + charLen > trimmed.size()) charLen = trimmed.size() - bytePos;
        if (count + 1 == maxCodePoints) {
            cutAtMinusOne = bytePos;
        }
        bytePos += charLen;
        ++count;
        if (count > maxCodePoints) {
            if (maxCodePoints <= 1) return trimmed.substr(0, charLen);
            return trimmed.substr(0, cutAtMinusOne) + "\xE2\x80\xA6"; // "…"
        }
    }
    return trimmed;
}

/// 为 AI 会话灵动岛卡片生成确定且唯一的控制按钮列表：
/// - 单题单选且选项数在 1..6 时：生成 opt:0..opt:(n-1) + cancel（最多 7 个按钮，严格 <= 8 个控制槽位）；
/// - 0 个选项、超过 6 个选项、多题或多选问答：安全降级为 cancel（交还终端）+ 可选 jump，绝不截断/折叠选项；
/// - 权限审批：生成 approve / reject / handoff + 可选 jump；
/// - 非等待状态：仅在开启 jumpToWindow 时生成 jump。
inline std::vector<CardButtonSpec> buildAiSessionCardButtons(const AiSession& session,
                                                             bool allowApproval,
                                                             bool jumpToWindow) {
    std::vector<CardButtonSpec> buttons;
    const bool waiting = session.status == SessionStatus::WaitingApproval;
    const bool isQuestion = waiting && session.promptKind == PromptKind::Question;
    const bool multiQuestionOrMultiSelect =
        (session.questions.size() > 1) || (session.questions.size() == 1 && session.questions[0].multiSelect);
    const std::string tokenSuffix = session.pendingToken.empty() ? std::string{} : ("@" + session.pendingToken);

    if (isQuestion && allowApproval && !multiQuestionOrMultiSelect &&
        !session.options.empty() && session.options.size() <= kMaxInlineQuestionOptions) {
        buttons.reserve(session.options.size() + 1);
        for (size_t i = 0; i < session.options.size(); ++i) {
            const std::string lbl = clipUtf8Display(session.options[i].label, 8);
            buttons.push_back(CardButtonSpec{
                "opt:" + std::to_string(i) + tokenSuffix,
                std::to_string(i + 1) + ". " + lbl,
                true,
            });
        }
        buttons.push_back(CardButtonSpec{"cancel" + tokenSuffix, "\xE4\xBA\xA4\xE8\xBF\x98\xE7\xBB\x88\xE7\xAB\xAF", true}); // 交还终端
    } else if (isQuestion && allowApproval) {
        buttons.push_back(CardButtonSpec{"cancel" + tokenSuffix, "\xE4\xBA\xA4\xE8\xBF\x98\xE7\xBB\x88\xE7\xAB\xAF", true});
        if (jumpToWindow) {
            buttons.push_back(CardButtonSpec{"jump", "\xE8\xB7\xB3\xE5\x9B\x9E\xE7\xAA\x97\xE5\x8F\xA3", true}); // 跳回窗口
        }
    } else if (waiting && allowApproval) {
        buttons.push_back(CardButtonSpec{"approve" + tokenSuffix, "\xE6\x89\xB9\xE5\x87\x86", true}); // 批准
        buttons.push_back(CardButtonSpec{"reject" + tokenSuffix, "\xE6\x8B\x92\xE7\xBB\x9D", true}); // 拒绝
        buttons.push_back(CardButtonSpec{"handoff" + tokenSuffix, "\xE4\xBA\xA4\xE8\xBF\x98\xE7\xBB\x88\xE7\xAB\xAF", true}); // 交还终端
        if (jumpToWindow) {
            buttons.push_back(CardButtonSpec{"jump", "\xE8\xB7\xB3\xE5\x9B\x9E\xE7\xAA\x97\xE5\x8F\xA3", true});
        }
    } else if (jumpToWindow) {
        buttons.push_back(CardButtonSpec{"jump", "\xE8\xB7\xB3\xE5\x9B\x9E\xE7\xAA\x97\xE5\x8F\xA3", true});
    }
    return buttons;
}

/// 严格解析灵动岛动作载荷（格式：<sessionId>/<action>[@<pendingToken>]）：
/// - 拒绝缺失分隔符、空 sessionId、空 action、控制字符、未知动作；
/// - 对 opt:<index> 严格解析索引并校验会话类型、pendingToken 与选项边界，绝不静默回退到 Option 1 或提交原始 "opt:..." 文本；
/// - handoff / cancel / dismiss / terminal / return_to_terminal 明确映射为 action="handoff"。
inline ParsedActionRoute parseAiSessionActionPayload(std::string_view payload, const AiSession* session) {
    ParsedActionRoute out;
    if (payload.empty() || containsControlChars(payload)) {
        out.errorMessage = "无效的会话动作载荷";
        return out;
    }

    const size_t sep = payload.rfind('/');
    if (sep == std::string_view::npos || sep == 0 || sep + 1 >= payload.size()) {
        out.errorMessage = "会话动作格式无效";
        return out;
    }

    const std::string_view sid = payload.substr(0, sep);
    const std::string_view rawAct = payload.substr(sep + 1);
    if (trimAsciiCopy(sid).empty() || rawAct.empty()) {
        out.errorMessage = "会话标识或动作为空";
        return out;
    }

    std::string_view actPart = rawAct;
    std::string_view tokenPart;
    if (const size_t atPos = rawAct.find('@'); atPos != std::string_view::npos) {
        actPart = rawAct.substr(0, atPos);
        tokenPart = rawAct.substr(atPos + 1);
        if (tokenPart.empty()) {
            out.errorMessage = "审批令牌为空";
            return out;
        }
    }

    const std::string actLower = toLowerAsciiCopy(trimAsciiCopy(actPart));
    if (actLower.empty()) {
        out.errorMessage = "会话动作为空";
        return out;
    }

    out.sessionId = std::string(sid);
    out.pendingToken = std::string(tokenPart);

    if (actLower == "jump") {
        out.kind = ParsedActionRoute::Kind::Focus;
        out.action = "jump";
        return out;
    }

    if (actLower.starts_with("opt:")) {
        const auto idx = parseStrictOptionIndex(actPart.substr(4));
        if (!idx) {
            out.errorMessage = "问答选项索引无效";
            return out;
        }
        if (!session) {
            out.errorMessage = "会话不存在或已退出";
            return out;
        }
        if (session->promptKind != PromptKind::Question) {
            out.errorMessage = "当前提示不是问答选项，无法按选项提交";
            return out;
        }
        if (!out.pendingToken.empty() && !session->pendingToken.empty() && session->pendingToken != out.pendingToken) {
            out.errorMessage = "问答请求已变更，请重新确认";
            return out;
        }
        if (*idx >= session->options.size()) {
            out.errorMessage = "问答选项索引超出范围";
            return out;
        }
        const std::string chosen = trimAsciiCopy(session->options[*idx].label);
        if (chosen.empty()) {
            out.errorMessage = "所选问答选项内容为空";
            return out;
        }
        out.kind = ParsedActionRoute::Kind::Respond;
        out.action = "reply";
        out.reply = session->options[*idx].label;
        return out;
    }

    if (isHandoffOrCancelVerb(actLower)) {
        out.kind = ParsedActionRoute::Kind::Respond;
        out.action = "handoff";
        return out;
    }

    if (actLower == "skip") {
        out.kind = ParsedActionRoute::Kind::Respond;
        if (session && session->promptKind == PromptKind::Question) {
            out.action = "handoff";
        } else {
            out.action = "reject";
            out.reply = "skipped";
        }
        return out;
    }

    if (actLower == "approve" || actLower == "reject") {
        out.kind = ParsedActionRoute::Kind::Respond;
        out.action = actLower;
        return out;
    }

    out.errorMessage = "不支持的会话卡片操作";
    return out;
}

/// 严格校验并分类交互响应（供 AiSessionTracker::respond 与 HookSessionCore::resolveAction 共用）：
/// - handoff / cancel / dismiss / terminal / return_to_terminal：始终归类为 handoff，反馈“已交还终端”；
/// - PromptKind::Question（AskUserQuestion）：
///   * 严禁 approve / allow（问答必须提交具体回复或交还终端，绝不误报“已批准”）；
///   * reply 必须为非空且非纯空白文本；若最终 hook 决策退化为 "{}"，反馈必须为“已交还终端”；
///   * 允许 reject（反馈“已拒绝”）。
/// - PromptKind::Permission / None（权限审批）：
///   * 允许 approve（“已批准”）、reject（“已拒绝”）、handoff（“已交还终端”）；
///   * reply 必须为非空文本（“已回复”）。
inline RespondValidation validateAndClassifyRespond(PromptKind promptKind,
                                                    std::string_view rawAction,
                                                    std::string_view reply,
                                                    std::string_view hookDecisionJson = {}) {
    RespondValidation out;
    const std::string act = toLowerAsciiCopy(trimAsciiCopy(rawAction));
    if (act.empty()) {
        out.errorMessage = "不支持的审批操作";
        return out;
    }

    if (isHandoffOrCancelVerb(act)) {
        out.ok = true;
        out.normalizedAction = "handoff";
        out.feedback = "已交还终端";
        return out;
    }

    if (act != "approve" && act != "reject" && act != "reply") {
        out.errorMessage = "不支持的审批操作";
        return out;
    }

    const std::string trimmedReply = trimAsciiCopy(reply);

    if (promptKind == PromptKind::Question) {
        if (act == "approve") {
            out.errorMessage = "问答提示不支持直接批准，请选择选项或交还终端";
            return out;
        }
        if (act == "reply") {
            if (trimmedReply.empty()) {
                out.errorMessage = "问答回复不能为空，请选择选项或交还终端";
                return out;
            }
            out.ok = true;
            out.normalizedAction = "reply";
            out.feedback = (trimAsciiCopy(hookDecisionJson) == "{}") ? "已交还终端" : "已回复";
            return out;
        }
        // reject
        out.ok = true;
        out.normalizedAction = "reject";
        out.feedback = "已拒绝";
        return out;
    }

    if (act == "reply" && trimmedReply.empty()) {
        out.errorMessage = "回复内容不能为空";
        return out;
    }

    out.ok = true;
    out.normalizedAction = act;
    if (act == "approve") {
        out.feedback = "已批准";
    } else if (act == "reject") {
        out.feedback = "已拒绝";
    } else {
        out.feedback = (trimAsciiCopy(hookDecisionJson) == "{}") ? "已交还终端" : "已回复";
    }
    return out;
}

enum class ActionFeedbackKind {
    Respond,
    Focus,
};

struct ActionFeedback {
    bool shouldPublish = false;
    std::string feedbackId;
    std::string message;
    uint64_t durationMs = 2600;

    bool operator==(const ActionFeedback&) const = default;
};

/// 纯 C++23 AI 会话动作结果反馈决策：
/// - 审批/回复（Respond）：无论成功还是失败（超时、会话过期、无待审批项）均发布反馈，空消息时补齐明确默认中文提示；
/// - 跳转窗口（Focus）：失败（窗口句柄失效、进程已退出等）时必须发布明确失败原因，杜绝静默吞错；成功时保持安静切换。
inline ActionFeedback evaluateActionFeedback(
    ActionFeedbackKind kind,
    std::string_view sessionId,
    bool ok,
    std::string_view rawMessage) {
    ActionFeedback out{};
    const std::string sid = trimAsciiCopy(sessionId);
    const std::string msg = trimAsciiCopy(rawMessage);
    if (kind == ActionFeedbackKind::Respond) {
        out.shouldPublish = true;
        out.feedbackId = sid.empty() ? std::string("ai_session") : ("ai_session:" + sid);
        if (!msg.empty()) {
            out.message = msg;
        } else {
            out.message = ok ? "操作已提交" : "审批操作失败（会话可能已过期或超时）";
        }
        return out;
    }
    // ActionFeedbackKind::Focus
    if (!ok) {
        out.shouldPublish = true;
        out.feedbackId = sid.empty() ? std::string("ai_session") : ("ai_session:" + sid);
        out.message = !msg.empty() ? msg : "目标窗口已关闭或无法跳转";
    } else {
        out.shouldPublish = false;
        out.message = msg;
    }
    return out;
}

} // namespace island::ai_session::routing
