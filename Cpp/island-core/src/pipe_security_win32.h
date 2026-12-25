#pragma once

#include "pipe_security_core.h"

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sddl.h>

#include <optional>
#include <string>
#include <vector>

namespace island::pipe_security {

namespace detail {

struct ScopedHandle {
    HANDLE value = nullptr;
    ScopedHandle() = default;
    explicit ScopedHandle(HANDLE h) noexcept : value(h) {}
    ~ScopedHandle() {
        if (value && value != INVALID_HANDLE_VALUE) {
            CloseHandle(value);
        }
    }
    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;
    ScopedHandle(ScopedHandle&& other) noexcept : value(other.value) { other.value = nullptr; }
    ScopedHandle& operator=(ScopedHandle&& other) noexcept {
        if (this != &other) {
            if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
            value = other.value;
            other.value = nullptr;
        }
        return *this;
    }
    explicit operator bool() const noexcept { return value != nullptr && value != INVALID_HANDLE_VALUE; }
};

struct ImpersonationGuard {
    bool active = false;
    explicit ImpersonationGuard(bool ok) noexcept : active(ok) {}
    ~ImpersonationGuard() { revert(); }
    void revert() noexcept {
        if (active) {
            RevertToSelf();
            active = false;
        }
    }
    ImpersonationGuard(const ImpersonationGuard&) = delete;
    ImpersonationGuard& operator=(const ImpersonationGuard&) = delete;
};

inline bool queryTokenUserBuffer(HANDLE token, std::vector<BYTE>& outBuf) {
    DWORD needed = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
    if (needed == 0 || GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
        return false;
    }
    outBuf.resize(needed);
    return GetTokenInformation(token, TokenUser, outBuf.data(), needed, &needed) != FALSE;
}

inline bool queryTokenIntegrityRid(HANDLE token, uint32_t& ridOut) {
    ridOut = 0;
    DWORD needed = 0;
    GetTokenInformation(token, TokenIntegrityLevel, nullptr, 0, &needed);
    if (needed == 0 || GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
        return false;
    }
    std::vector<BYTE> buf(needed);
    if (!GetTokenInformation(token, TokenIntegrityLevel, buf.data(), needed, &needed)) {
        return false;
    }
    const auto* til = reinterpret_cast<const TOKEN_MANDATORY_LABEL*>(buf.data());
    if (!til || !til->Label.Sid || !IsValidSid(til->Label.Sid)) {
        return false;
    }
    const UCHAR count = *GetSidSubAuthorityCount(til->Label.Sid);
    if (count == 0) {
        return false;
    }
    ridOut = *GetSidSubAuthority(til->Label.Sid, static_cast<DWORD>(count - 1));
    return true;
}

inline bool queryTokenIsAppContainer(HANDLE token, bool& isAppContainerOut) {
    isAppContainerOut = false;
    DWORD value = 0;
    DWORD returned = 0;
    if (!GetTokenInformation(token, TokenIsAppContainer, &value, sizeof(value), &returned)) {
        return false;
    }
    isAppContainerOut = (value != 0);
    return true;
}

inline std::optional<std::wstring> currentProcessUserSidString() {
    HANDLE rawToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &rawToken)) {
        return std::nullopt;
    }
    ScopedHandle token(rawToken);
    std::vector<BYTE> userBuf;
    if (!queryTokenUserBuffer(token.value, userBuf)) {
        return std::nullopt;
    }
    const auto* tu = reinterpret_cast<const TOKEN_USER*>(userBuf.data());
    if (!tu || !tu->User.Sid || !IsValidSid(tu->User.Sid)) {
        return std::nullopt;
    }
    LPWSTR sidStr = nullptr;
    if (!ConvertSidToStringSidW(tu->User.Sid, &sidStr) || !sidStr) {
        return std::nullopt;
    }
    std::wstring result(sidStr);
    LocalFree(sidStr);
    return result;
}

} // namespace detail

/// 显式命名管道安全描述符 RAII 封装：
/// 创建失败时绝不降级为 nullptr 默认 DACL，调用方必须中止创建管道并报错。
class PipeSecurityDescriptor {
public:
    PipeSecurityDescriptor() = default;
    ~PipeSecurityDescriptor() { reset(); }

    PipeSecurityDescriptor(const PipeSecurityDescriptor&) = delete;
    PipeSecurityDescriptor& operator=(const PipeSecurityDescriptor&) = delete;

    PipeSecurityDescriptor(PipeSecurityDescriptor&& other) noexcept
        : sd_(other.sd_), sa_(other.sa_), sddl_(std::move(other.sddl_)), userSid_(std::move(other.userSid_)) {
        other.sd_ = nullptr;
        other.sa_ = {};
        sa_.lpSecurityDescriptor = sd_;
    }

    PipeSecurityDescriptor& operator=(PipeSecurityDescriptor&& other) noexcept {
        if (this != &other) {
            reset();
            sd_ = other.sd_;
            sa_ = other.sa_;
            sddl_ = std::move(other.sddl_);
            userSid_ = std::move(other.userSid_);
            other.sd_ = nullptr;
            other.sa_ = {};
            sa_.lpSecurityDescriptor = sd_;
        }
        return *this;
    }

    static std::optional<PipeSecurityDescriptor> createForCurrentUser(std::wstring* errorOut = nullptr) {
        auto sidOpt = detail::currentProcessUserSidString();
        if (!sidOpt) {
            if (errorOut) *errorOut = L"无法获取当前进程用户 SID";
            return std::nullopt;
        }
        auto sddlOpt = buildRestrictedPipeSddl(*sidOpt);
        if (!sddlOpt || !verifyPipeSddlPolicy(*sddlOpt, *sidOpt)) {
            if (errorOut) *errorOut = L"命名管道 SDDL 安全策略校验失败";
            return std::nullopt;
        }

        PSECURITY_DESCRIPTOR rawSd = nullptr;
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
                sddlOpt->c_str(), SDDL_REVISION_1, &rawSd, nullptr) ||
            !rawSd) {
            if (errorOut) *errorOut = L"ConvertStringSecurityDescriptorToSecurityDescriptorW 失败";
            return std::nullopt;
        }

        PipeSecurityDescriptor out;
        out.sd_ = rawSd;
        out.sa_.nLength = sizeof(SECURITY_ATTRIBUTES);
        out.sa_.lpSecurityDescriptor = rawSd;
        out.sa_.bInheritHandle = FALSE;
        out.sddl_ = std::move(*sddlOpt);
        out.userSid_ = std::move(*sidOpt);
        return out;
    }

    SECURITY_ATTRIBUTES* attributes() noexcept { return sd_ ? &sa_ : nullptr; }
    const std::wstring& sddl() const noexcept { return sddl_; }
    const std::wstring& userSid() const noexcept { return userSid_; }
    explicit operator bool() const noexcept { return sd_ != nullptr; }

private:
    void reset() noexcept {
        if (sd_) {
            LocalFree(sd_);
            sd_ = nullptr;
        }
        sa_ = {};
    }

    PSECURITY_DESCRIPTOR sd_ = nullptr;
    SECURITY_ATTRIBUTES sa_{};
    std::wstring sddl_;
    std::wstring userSid_;
};

/// 服务端在 ConnectNamedPipe 成功后校验客户端进程身份（同用户 SID、同会话、非 AppContainer、完整性 >= Medium）。
/// 任何一步 Win32 查询失败均按 fail-closed 拒绝，绝不静默放行。
inline bool verifyConnectedPipeClient(HANDLE pipe, std::wstring* reasonOut = nullptr) {
    if (!pipe || pipe == INVALID_HANDLE_VALUE) {
        if (reasonOut) *reasonOut = L"管道句柄无效";
        return false;
    }

    ULONG clientPid = 0;
    if (!GetNamedPipeClientProcessId(pipe, &clientPid) || clientPid == 0) {
        if (reasonOut) *reasonOut = L"无法获取客户端 PID";
        return false;
    }

    ULONG clientSessionId = 0;
    if (!GetNamedPipeClientSessionId(pipe, &clientSessionId)) {
        if (reasonOut) *reasonOut = L"无法获取客户端会话 ID";
        return false;
    }

    DWORD serverSessionId = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &serverSessionId)) {
        if (reasonOut) *reasonOut = L"无法获取服务端会话 ID";
        return false;
    }

    HANDLE rawSelfToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &rawSelfToken)) {
        if (reasonOut) *reasonOut = L"无法打开服务端进程令牌";
        return false;
    }
    detail::ScopedHandle selfToken(rawSelfToken);
    std::vector<BYTE> selfUserBuf;
    if (!detail::queryTokenUserBuffer(selfToken.value, selfUserBuf)) {
        if (reasonOut) *reasonOut = L"无法读取服务端用户 SID";
        return false;
    }
    const auto* selfUser = reinterpret_cast<const TOKEN_USER*>(selfUserBuf.data());
    if (!selfUser || !selfUser->User.Sid || !IsValidSid(selfUser->User.Sid)) {
        if (reasonOut) *reasonOut = L"服务端用户 SID 无效";
        return false;
    }

    if (!ImpersonateNamedPipeClient(pipe)) {
        if (reasonOut) *reasonOut = L"ImpersonateNamedPipeClient 失败";
        return false;
    }
    detail::ImpersonationGuard impGuard(true);

    HANDLE rawClientToken = nullptr;
    const BOOL gotClientToken = OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &rawClientToken);
    // 立即恢复线程安全上下文，绝不持有模拟态继续执行业务逻辑
    impGuard.revert();

    if (!gotClientToken || !rawClientToken) {
        if (reasonOut) *reasonOut = L"无法打开客户端线程令牌";
        return false;
    }
    detail::ScopedHandle clientToken(rawClientToken);

    std::vector<BYTE> clientUserBuf;
    if (!detail::queryTokenUserBuffer(clientToken.value, clientUserBuf)) {
        if (reasonOut) *reasonOut = L"无法读取客户端用户 SID";
        return false;
    }
    const auto* clientUser = reinterpret_cast<const TOKEN_USER*>(clientUserBuf.data());
    if (!clientUser || !clientUser->User.Sid || !IsValidSid(clientUser->User.Sid)) {
        if (reasonOut) *reasonOut = L"客户端用户 SID 无效";
        return false;
    }

    uint32_t integrityRid = 0;
    if (!detail::queryTokenIntegrityRid(clientToken.value, integrityRid)) {
        if (reasonOut) *reasonOut = L"无法读取客户端完整性级别";
        return false;
    }

    bool isAppContainer = true;
    if (!detail::queryTokenIsAppContainer(clientToken.value, isAppContainer)) {
        if (reasonOut) *reasonOut = L"无法读取客户端 AppContainer 状态";
        return false;
    }

    PipeClientIdentity id{};
    id.clientPid = static_cast<uint32_t>(clientPid);
    id.clientSessionId = static_cast<uint32_t>(clientSessionId);
    id.serverSessionId = static_cast<uint32_t>(serverSessionId);
    id.userSidMatches = (EqualSid(clientUser->User.Sid, selfUser->User.Sid) != FALSE);
    id.isAppContainer = isAppContainer;
    id.integrityRid = integrityRid;

    if (!isAuthorizedPipeClient(id)) {
        if (reasonOut) *reasonOut = L"客户端身份未通过同用户/同会话/完整性校验";
        return false;
    }
    return true;
}

} // namespace island::pipe_security

#endif // _WIN32
