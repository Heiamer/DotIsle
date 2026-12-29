#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace island::pipe_security {

/// Windows Mandatory Integrity Level RID 常量（纯 C++23 跨平台定义，对齐 winnt.h）。
inline constexpr uint32_t kMandatoryUntrustedRid = 0x0000u;
inline constexpr uint32_t kMandatoryLowRid = 0x1000u;
inline constexpr uint32_t kMandatoryMediumRid = 0x2000u;
inline constexpr uint32_t kMandatoryHighRid = 0x3000u;
inline constexpr uint32_t kMandatorySystemRid = 0x4000u;

/// 严格校验 Windows SID 字符串格式（如 S-1-5-21-3623811015-3361044348-30300820-1013），
/// 防止 SDDL 注入（拒绝分号、括号、空白、非数字子权限或空段）。
inline bool isValidWindowsSidString(std::wstring_view sid) noexcept {
    if (sid.size() < 7 || sid.size() > 184) {
        return false;
    }
    if (sid[0] != L'S' || sid[1] != L'-') {
        return false;
    }

    size_t pos = 2;
    int numericParts = 0;
    while (pos < sid.size()) {
        size_t partStart = pos;
        while (pos < sid.size() && sid[pos] >= L'0' && sid[pos] <= L'9') {
            ++pos;
        }
        const size_t partLen = pos - partStart;
        if (partLen == 0 || partLen > 10) {
            return false;
        }
        ++numericParts;
        if (pos == sid.size()) {
            break;
        }
        if (sid[pos] != L'-') {
            return false;
        }
        ++pos;
        if (pos == sid.size()) {
            // 禁止以 '-' 结尾
            return false;
        }
    }

    // S-<revision>-<authority>-<subauthority...> 至少 3 个数字段（例如 S-1-5-18）
    return numericParts >= 3;
}

/// 构造严格隔离的命名管道 SDDL：
/// - D:P：受保护 DACL（阻断继承）；
/// - (A;;GA;;;SY)：允许 SYSTEM（LocalSystem）；
/// - (A;;GA;;;<ownerUserSid>)：仅允许当前登录用户 SID；
/// - 隐式拒绝 Everyone(WD) / Authenticated Users(AU) / Anonymous(AN) / 其他本地用户；
/// - S:(ML;;NWNR;;;ME)：强制完整性标签 Medium + NO_WRITE_UP + NO_READ_UP，阻断低完整性沙箱进程读写。
inline std::optional<std::wstring> buildRestrictedPipeSddl(std::wstring_view ownerUserSid) {
    if (!isValidWindowsSidString(ownerUserSid)) {
        return std::nullopt;
    }
    std::wstring sddl;
    sddl.reserve(48 + ownerUserSid.size());
    sddl.append(L"D:P(A;;GA;;;SY)(A;;GA;;;");
    sddl.append(ownerUserSid);
    sddl.append(L")S:(ML;;NWNR;;;ME)");
    return sddl;
}

/// 校验命名管道 SDDL 是否满足最小权限安全策略（不变量自检，用于单测与运行期防御）。
inline bool verifyPipeSddlPolicy(std::wstring_view sddl, std::wstring_view expectedUserSid) noexcept {
    if (!isValidWindowsSidString(expectedUserSid)) {
        return false;
    }
    if (!sddl.starts_with(L"D:P")) {
        return false;
    }
    const auto saclPos = sddl.find(L"S:(ML;;NWNR;;;ME)");
    if (saclPos == std::wstring_view::npos) {
        return false;
    }
    const std::wstring_view daclPart = sddl.substr(0, saclPos);
    if (daclPart.find(L"(A;;GA;;;SY)") == std::wstring_view::npos) {
        return false;
    }
    std::wstring userAce = L"(A;;GA;;;";
    userAce.append(expectedUserSid);
    userAce.push_back(L')');
    if (daclPart.find(userAce) == std::wstring_view::npos) {
        return false;
    }

    // 严禁在 DACL 中出现任何宽泛主体（Everyone / Authenticated Users / Anonymous / Builtin Users / Interactive / Network / Guests）
    constexpr std::wstring_view kForbiddenTrustees[] = {
        L";;;WD)",
        L";;;AU)",
        L";;;AN)",
        L";;;BU)",
        L";;;IU)",
        L";;;NU)",
        L";;;BG)",
        L";;;S-1-1-0)",
        L";;;S-1-5-11)",
        L";;;S-1-5-7)",
    };
    for (const auto forbidden : kForbiddenTrustees) {
        if (daclPart.find(forbidden) != std::wstring_view::npos) {
            return false;
        }
    }

    // 精确校验 DACL 中仅包含预期的 2 条 ACE（SY 与 expectedUserSid），无额外夹带 ACE
    std::wstring exactExpected = L"D:P(A;;GA;;;SY)";
    exactExpected.append(userAce);
    exactExpected.append(L"S:(ML;;NWNR;;;ME)");
    return sddl == exactExpected;
}

/// 构造受保护的私有文件/目录 SDDL（阻断继承，仅允许 SYSTEM 与当前登录用户完全控制）：
/// - D:P：受保护 DACL（阻断父目录宽泛权限继承）；
/// - (A;;FA;;;SY)：允许 SYSTEM 文件完全访问（FILE_ALL_ACCESS）；
/// - (A;;FA;;;<ownerUserSid>)：仅允许当前用户 SID 文件完全访问；
/// - 隐式拒绝 Everyone(WD) / Authenticated Users(AU) / Builtin Users(BU) / Anonymous(AN) 等宽泛主体。
inline std::optional<std::wstring> buildRestrictedFileSddl(std::wstring_view ownerUserSid) {
    if (!isValidWindowsSidString(ownerUserSid)) {
        return std::nullopt;
    }
    std::wstring sddl;
    sddl.reserve(32 + ownerUserSid.size());
    sddl.append(L"D:P(A;;FA;;;SY)(A;;FA;;;");
    sddl.append(ownerUserSid);
    sddl.push_back(L')');
    return sddl;
}

/// 校验私有凭据文件/目录 SDDL 是否严格满足最小权限策略（拒绝 WD/AU/BU/AN 等宽泛主体与未受保护 DACL）。
inline bool verifyRestrictedFileSddlPolicy(std::wstring_view sddl, std::wstring_view expectedUserSid) noexcept {
    if (!isValidWindowsSidString(expectedUserSid)) {
        return false;
    }
    if (!sddl.starts_with(L"D:P")) {
        return false;
    }
    constexpr std::wstring_view kForbiddenTrustees[] = {
        L";;;WD)",
        L";;;AU)",
        L";;;AN)",
        L";;;BU)",
        L";;;IU)",
        L";;;NU)",
        L";;;BG)",
        L";;;S-1-1-0)",
        L";;;S-1-5-11)",
        L";;;S-1-5-7)",
    };
    for (const auto forbidden : kForbiddenTrustees) {
        if (sddl.find(forbidden) != std::wstring_view::npos) {
            return false;
        }
    }
    std::wstring exactExpected = L"D:P(A;;FA;;;SY)(A;;FA;;;";
    exactExpected.append(expectedUserSid);
    exactExpected.push_back(L')');
    return sddl == exactExpected;
}

/// 命名管道已连接客户端的身份摘要（由薄 Win32 壳采集，交由纯 C++23 策略判定）。
struct PipeClientIdentity {
    uint32_t clientPid = 0;
    uint32_t clientSessionId = 0;
    uint32_t serverSessionId = 0;
    bool userSidMatches = false;
    bool isAppContainer = false;
    uint32_t integrityRid = 0;
};

/// 校验命名管道客户端是否同源、同会话、同用户且非低完整性/AppContainer 沙箱进程。
inline bool isAuthorizedPipeClient(const PipeClientIdentity& id) noexcept {
    if (id.clientPid == 0) {
        return false;
    }
    if (id.clientSessionId != id.serverSessionId) {
        return false;
    }
    if (!id.userSidMatches) {
        return false;
    }
    if (id.isAppContainer) {
        return false;
    }
    if (id.integrityRid < kMandatoryMediumRid) {
        return false;
    }
    return true;
}

} // namespace island::pipe_security
