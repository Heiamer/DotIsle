#pragma once

#include "module_management.h"
#include "system_library_loader.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>
#endif

namespace island::module_mgmt {

struct ModuleInspectResult {
    bool valid = false;
    bool is64Bit = false;
    std::string id;
    std::string version;
    std::string probe;
    std::string errorZh;
};

namespace detail {

inline bool isAsciiAlpha(unsigned char ch) noexcept {
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}

inline bool isPathSep(char ch) noexcept {
    return ch == '\\' || ch == '/';
}

inline std::string asciiLower(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (unsigned char ch : sv) {
        if (ch >= 'A' && ch <= 'Z') {
            out.push_back(static_cast<char>(ch - 'A' + 'a'));
        } else {
            out.push_back(static_cast<char>(ch));
        }
    }
    return out;
}

inline bool endsWithAsciiIgnoreCase(std::string_view text, std::string_view suffix) noexcept {
    if (text.size() < suffix.size()) return false;
    const size_t offset = text.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        unsigned char a = static_cast<unsigned char>(text[offset + i]);
        unsigned char b = static_cast<unsigned char>(suffix[i]);
        if (a >= 'A' && a <= 'Z') a = static_cast<unsigned char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<unsigned char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

inline std::string pathToUtf8String(const std::filesystem::path& p) {
    const auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

inline std::vector<std::string> normalizePathComponents(std::string_view raw) {
    std::vector<std::string> parts;
    size_t pos = 0;
    if (raw.size() >= 3 && isAsciiAlpha(static_cast<unsigned char>(raw[0])) &&
        raw[1] == ':' && isPathSep(raw[2])) {
        std::string drive(1, static_cast<char>(std::tolower(static_cast<unsigned char>(raw[0]))));
        drive.push_back(':');
        parts.push_back(std::move(drive));
        pos = 3;
    } else if (!raw.empty() && isPathSep(raw[0])) {
        parts.emplace_back("/");
        pos = 1;
    }
    while (pos < raw.size()) {
        size_t next = raw.find_first_of("\\/", pos);
        const std::string_view seg = (next == std::string_view::npos)
                                         ? raw.substr(pos)
                                         : raw.substr(pos, next - pos);
        if (!seg.empty() && seg != ".") {
#ifdef _WIN32
            parts.push_back(asciiLower(seg));
#else
            if (!parts.empty() && parts.front().size() == 2 && parts.front()[1] == ':') {
                parts.push_back(asciiLower(seg));
            } else {
                parts.emplace_back(seg);
            }
#endif
        }
        if (next == std::string_view::npos) break;
        pos = next + 1;
    }
    return parts;
}

} // namespace detail

// 纯 C++23 跨平台模块 DLL 路径安全校验：
// 阻断空路径、控制字符、UNC（\\...、//...、\/...、/\...）、Win32 设备/NT 命名空间（\\.\、\\?\、\??\、\\?\UNC\...）、
// NTFS 备用数据流（ADS 冒号）、相对盘符路径、目录穿越（..）、尾随点号/空格以及非 .dll 扩展名。
inline bool validateModuleDllPathString(std::string_view raw, std::string* errorZhOut = nullptr) {
    auto fail = [&](const char* msg) {
        if (errorZhOut) *errorZhOut = msg;
        return false;
    };
    if (raw.empty()) return fail("模块 DLL 路径为空");
    for (unsigned char ch : raw) {
        if (ch < 0x20u || ch == 0x7Fu) return fail("模块 DLL 路径包含非法控制字符");
    }
    if (raw.size() >= 2 && detail::isPathSep(raw[0]) && detail::isPathSep(raw[1])) {
        return fail("安全策略拒绝加载 UNC 或设备命名空间路径的模块 DLL");
    }
    if (raw.size() >= 4 && detail::isPathSep(raw[0]) && raw[1] == '?' && raw[2] == '?' && detail::isPathSep(raw[3])) {
        return fail("安全策略拒绝加载 NT 对象命名空间路径的模块 DLL");
    }
    const size_t firstColon = raw.find(':');
    if (firstColon != std::string_view::npos) {
        if (firstColon != 1 || !detail::isAsciiAlpha(static_cast<unsigned char>(raw[0]))) {
            return fail("安全策略拒绝包含非法冒号或 NTFS 备用数据流（ADS）的模块路径");
        }
        if (raw.size() < 3 || !detail::isPathSep(raw[2])) {
            return fail("安全策略拒绝相对盘符路径的模块 DLL");
        }
        if (raw.find(':', 2) != std::string_view::npos) {
            return fail("安全策略拒绝包含 NTFS 备用数据流（ADS）的模块 DLL 路径");
        }
    }
    size_t pos = 0;
    while (pos < raw.size()) {
        size_t next = raw.find_first_of("\\/", pos);
        const std::string_view seg = (next == std::string_view::npos)
                                         ? raw.substr(pos)
                                         : raw.substr(pos, next - pos);
        if (seg == "..") {
            return fail("安全策略拒绝包含目录穿越（..）的模块 DLL 路径");
        }
        if (!seg.empty() && seg != "." && (seg.back() == '.' || seg.back() == ' ')) {
            return fail("安全策略拒绝包含尾随点号或空格的模块 DLL 路径");
        }
        if (next == std::string_view::npos) break;
        pos = next + 1;
    }
    if (!detail::endsWithAsciiIgnoreCase(raw, ".dll")) {
        return fail("模块文件必须以 .dll 结尾");
    }
    return true;
}

inline bool validateModuleDllPath(const std::filesystem::path& filePath, std::string* errorZhOut = nullptr) {
    return validateModuleDllPathString(detail::pathToUtf8String(filePath), errorZhOut);
}

inline bool isPathWithinControlledRoots(
    std::string_view candidatePath,
    const std::vector<std::string>& controlledRoots) {
    if (controlledRoots.empty()) return false;
    const auto candParts = detail::normalizePathComponents(candidatePath);
    if (candParts.empty()) return false;
    for (const auto& root : controlledRoots) {
        if (root.empty()) continue;
        if (root.size() >= 2 && detail::isPathSep(root[0]) && detail::isPathSep(root[1])) continue;
        const auto rootParts = detail::normalizePathComponents(root);
        if (rootParts.empty() || candParts.size() <= rootParts.size()) continue;
        bool match = true;
        for (size_t i = 0; i < rootParts.size(); ++i) {
            if (candParts[i] != rootParts[i]) {
                match = false;
                break;
            }
        }
        if (match) return true;
    }
    return false;
}

struct ModuleAuthenticodeInfo {
    bool signatureValid = false;
    bool revocationChecked = false;
    bool hasCodeSigningEku = false;
    std::string leafSha256;
    std::vector<std::string> chainSha256;
    std::string subjectName;
    std::string organizationName;
};

struct ModuleTrustPolicy {
    std::vector<std::string> allowedThumbprints;
    std::vector<std::string> allowedSubjects;
    std::string hostProcessThumbprint;
    bool matchLeafOnly = true;
    bool allowUnsignedInControlledRoots = true;
    std::vector<std::string> controlledRoots;
};

inline bool isValidSha256Hex(std::string_view hex) noexcept {
    if (hex.size() != 64u) return false;
    for (unsigned char ch : hex) {
        const bool isHex = (ch >= '0' && ch <= '9') ||
                           (ch >= 'a' && ch <= 'f') ||
                           (ch >= 'A' && ch <= 'F');
        if (!isHex) return false;
    }
    return true;
}

/// 纯 C++23 签名者白名单策略评估（参考 wechat4_logic.h）：
/// - 必须同时满足完整证书链有效、吊销检查通过、具备 Code Signing EKU（1.3.6.1.5.5.7.3.3）以及有效 64 位 SHA-256 指纹；
/// - 必须匹配受控官方 SHA-256 指纹白名单 / 当前主进程自身签名者指纹，或显式配置的发布者 Subject/Organization 白名单；
/// - 若既未配置官方白名单且宿主进程未签名，采取 fail-closed 拒绝，绝不放行任意第三方已签名 DLL。
inline bool isTrustedModuleSigner(
    const ModuleAuthenticodeInfo& sig,
    const ModuleTrustPolicy& policy,
    std::string* errorZhOut = nullptr) {
    auto fail = [&](const char* msg) {
        if (errorZhOut) *errorZhOut = msg;
        return false;
    };
    if (!sig.signatureValid) {
        return fail("模块 DLL 未通过 Authenticode 证书链校验");
    }
    if (!sig.revocationChecked) {
        return fail("模块 DLL 未通过证书吊销状态校验");
    }
    if (!sig.hasCodeSigningEku) {
        return fail("模块 DLL 签名证书缺少 Code Signing EKU（1.3.6.1.5.5.7.3.3）");
    }
    if (!isValidSha256Hex(sig.leafSha256)) {
        return fail("模块 DLL 签名者叶子证书缺少有效的 SHA-256 指纹");
    }

    std::vector<std::string> effectiveThumbprints;
    effectiveThumbprints.reserve(policy.allowedThumbprints.size() + 1u);
    for (const auto& pin : policy.allowedThumbprints) {
        if (isValidSha256Hex(pin)) {
            effectiveThumbprints.push_back(detail::asciiLower(pin));
        }
    }
    if (isValidSha256Hex(policy.hostProcessThumbprint)) {
        effectiveThumbprints.push_back(detail::asciiLower(policy.hostProcessThumbprint));
    }

    std::vector<std::string> effectiveSubjects;
    effectiveSubjects.reserve(policy.allowedSubjects.size());
    for (const auto& sub : policy.allowedSubjects) {
        if (!sub.empty()) {
            effectiveSubjects.push_back(detail::asciiLower(sub));
        }
    }

    if (effectiveThumbprints.empty() && effectiveSubjects.empty()) {
        return fail("未配置受控官方签名者白名单且主进程未签名，拒绝加载外部模块 DLL");
    }

    if (!effectiveThumbprints.empty()) {
        auto matchesThumbprint = [&](std::string_view cand) -> bool {
            if (!isValidSha256Hex(cand)) return false;
            const std::string low = detail::asciiLower(cand);
            for (const auto& allowed : effectiveThumbprints) {
                if (low == allowed) return true;
            }
            return false;
        };
        bool thumbMatched = matchesThumbprint(sig.leafSha256);
        if (!thumbMatched && !policy.matchLeafOnly) {
            for (const auto& chainPin : sig.chainSha256) {
                if (matchesThumbprint(chainPin)) {
                    thumbMatched = true;
                    break;
                }
            }
        }
        if (!thumbMatched) {
            return fail("模块 DLL 签名者证书指纹不在官方受信任白名单内");
        }
    }

    if (!effectiveSubjects.empty()) {
        const std::string lowerSub = detail::asciiLower(sig.subjectName);
        const std::string lowerOrg = detail::asciiLower(sig.organizationName);
        bool subjectMatched = false;
        for (const auto& allowedSub : effectiveSubjects) {
            if ((!lowerSub.empty() && lowerSub == allowedSub) ||
                (!lowerOrg.empty() && lowerOrg == allowedSub)) {
                subjectMatched = true;
                break;
            }
        }
        if (!subjectMatched) {
            return fail("模块 DLL 签名发布者主体不在官方受信任白名单内");
        }
    }

    return true;
}

// 综合模块加载安全策略（纯 C++23 跨平台，供 Windows 加载器与 Linux ASan/UBSan 单测共同调用）：
// 1. 路径安全边界（阻断 UNC/设备前缀/ADS/目录穿越/非 .dll）无条件强制；
// 2. 外部 DLL 必须通过结构化官方签名者白名单评估（含完整证书链、吊销检查、Code Signing EKU 与指纹/主体白名单）；
// 3. 严格位于受控安装根目录内的内置模块在 allowUnsignedInControlledRoots=true 时按受控白名单规则放行。
inline bool evaluateModuleLoadPolicy(
    std::string_view candidatePath,
    const ModuleAuthenticodeInfo& sig,
    const ModuleTrustPolicy& policy,
    std::string* errorZhOut = nullptr) {
    if (!validateModuleDllPathString(candidatePath, errorZhOut)) {
        return false;
    }
    std::string signerErr;
    if (isTrustedModuleSigner(sig, policy, &signerErr)) {
        return true;
    }
    if (policy.allowUnsignedInControlledRoots &&
        isPathWithinControlledRoots(candidatePath, policy.controlledRoots)) {
        return true;
    }
    if (errorZhOut) {
        *errorZhOut = signerErr.empty()
                          ? "模块 DLL 未通过官方 Authenticode 签名者白名单校验且不在受控目录内，拒绝加载"
                          : signerErr;
    }
    return false;
}

#ifdef _WIN32

inline std::filesystem::path normalizeControlledRootWin32(const std::filesystem::path& p) {
    if (p.empty()) return {};
    HANDLE hDir = CreateFileW(
        p.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS,
        nullptr);
    if (hDir != INVALID_HANDLE_VALUE) {
        const DWORD needed = GetFinalPathNameByHandleW(hDir, nullptr, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if (needed > 0 && needed <= 32768u) {
            std::wstring finalWide(needed, L'\0');
            const DWORD got = GetFinalPathNameByHandleW(
                hDir, finalWide.data(), needed, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
            CloseHandle(hDir);
            if (got > 0 && got < needed) {
                finalWide.resize(got);
                if (finalWide.size() >= 4 && finalWide.compare(0, 4, L"\\\\?\\") == 0 &&
                    !(finalWide.size() >= 8 && _wcsnicmp(finalWide.c_str(), L"\\\\?\\UNC\\", 8) == 0)) {
                    finalWide.erase(0, 4);
                }
                return std::filesystem::path(finalWide);
            }
        } else {
            CloseHandle(hDir);
        }
    }
    const std::wstring raw = p.wstring();
    const DWORD longNeeded = GetLongPathNameW(raw.c_str(), nullptr, 0);
    if (longNeeded > 0 && longNeeded <= 32768u) {
        std::wstring longBuf(longNeeded, L'\0');
        const DWORD longGot = GetLongPathNameW(raw.c_str(), longBuf.data(), longNeeded);
        if (longGot > 0 && longGot < longNeeded) {
            longBuf.resize(longGot);
            return std::filesystem::path(longBuf);
        }
    }
    return p;
}

inline std::vector<std::string> defaultControlledModuleRoots() {
    std::vector<std::string> roots;
    wchar_t selfPath[32768]{};
    const DWORD selfLen = GetModuleFileNameW(nullptr, selfPath, ARRAYSIZE(selfPath));
    if (selfLen > 0 && selfLen < ARRAYSIZE(selfPath)) {
        const auto appDir = std::filesystem::path(selfPath).parent_path();
        if (!appDir.empty()) roots.push_back(detail::pathToUtf8String(normalizeControlledRootWin32(appDir)));
    }
    wchar_t dataBuf[32768]{};
    const DWORD dataLen = GetEnvironmentVariableW(L"LYRICISLAND_NATIVE_DATA", dataBuf, ARRAYSIZE(dataBuf));
    if (dataLen > 0 && dataLen < ARRAYSIZE(dataBuf)) {
        const std::filesystem::path dataDir = normalizeControlledRootWin32(std::filesystem::path(std::wstring(dataBuf, dataLen)));
        roots.push_back(detail::pathToUtf8String(dataDir / "Cache" / "ModuleStage"));
        roots.push_back(detail::pathToUtf8String(dataDir / "Cache" / "ModuleBackups"));
    }
    return roots;
}

/// Windows Authenticode 深度校验（参考 wechat4_uia.h）：
/// - 使用 LOAD_LIBRARY_SEARCH_SYSTEM32 加载 wintrust.dll 与 crypt32.dll；
/// - 启用 WTD_REVOKE_WHOLECHAIN 全链吊销检查（结合 WTD_REVOCATION_CHECK_CHAIN | WTD_CACHE_ONLY_URL_RETRIEVAL，离线/吊销失败即 fail-closed）；
/// - 提取并核验完整证书链、Code Signing EKU（1.3.6.1.5.5.7.3.3）、发布者 Subject/Organization 与所有链节点 SHA-256 指纹。
inline ModuleAuthenticodeInfo verifyModuleAuthenticode(HANDLE hFile, const std::wstring& filePath) {
    ModuleAuthenticodeInfo info{};
    if (!hFile || hFile == INVALID_HANDLE_VALUE || filePath.empty()) {
        return info;
    }

    using WinVerifyTrustFn = LONG(WINAPI*)(HWND, GUID*, LPVOID);
    using ProvDataFromStateDataFn = CRYPT_PROVIDER_DATA*(WINAPI*)(HANDLE);
    using GetProvSignerFromChainFn = CRYPT_PROVIDER_SGNR*(WINAPI*)(CRYPT_PROVIDER_DATA*, DWORD, BOOL, DWORD);
    using GetProvCertFromChainFn = CRYPT_PROVIDER_CERT*(WINAPI*)(CRYPT_PROVIDER_SGNR*, DWORD);
    using CertGetNameStringWFn = DWORD(WINAPI*)(PCCERT_CONTEXT, DWORD, DWORD, void*, LPWSTR, DWORD);
    using CertGetEnhancedKeyUsageFn = BOOL(WINAPI*)(PCCERT_CONTEXT, DWORD, PCERT_ENHKEY_USAGE, DWORD*);
    using CertGetCertPropFn = BOOL(WINAPI*)(PCCERT_CONTEXT, DWORD, void*, DWORD*);

    HMODULE wintrust = island::system_loader::loadSystemLibraryW(L"wintrust.dll");
    if (!wintrust) return info;
    HMODULE crypt32 = island::system_loader::loadSystemLibraryW(L"crypt32.dll");

    auto verifyTrust = reinterpret_cast<WinVerifyTrustFn>(GetProcAddress(wintrust, "WinVerifyTrust"));
    auto provDataFromState =
        reinterpret_cast<ProvDataFromStateDataFn>(GetProcAddress(wintrust, "WTHelperProvDataFromStateData"));
    auto getProvSigner =
        reinterpret_cast<GetProvSignerFromChainFn>(GetProcAddress(wintrust, "WTHelperGetProvSignerFromChain"));
    auto getProvCert =
        reinterpret_cast<GetProvCertFromChainFn>(GetProcAddress(wintrust, "WTHelperGetProvCertFromChain"));
    auto certGetNameString =
        crypt32 ? reinterpret_cast<CertGetNameStringWFn>(GetProcAddress(crypt32, "CertGetNameStringW")) : nullptr;
    auto certGetEku =
        crypt32 ? reinterpret_cast<CertGetEnhancedKeyUsageFn>(GetProcAddress(crypt32, "CertGetEnhancedKeyUsage"))
                : nullptr;
    auto certGetProp =
        crypt32 ? reinterpret_cast<CertGetCertPropFn>(GetProcAddress(crypt32, "CertGetCertificateContextProperty"))
                : nullptr;

    if (verifyTrust && provDataFromState && getProvSigner && getProvCert &&
        certGetNameString && certGetEku && certGetProp) {
        WINTRUST_FILE_INFO fileInfo{};
        fileInfo.cbStruct = sizeof(fileInfo);
        fileInfo.pcwszFilePath = filePath.c_str();
        fileInfo.hFile = hFile;

        WINTRUST_DATA trustData{};
        trustData.cbStruct = sizeof(trustData);
        trustData.dwUIChoice = WTD_UI_NONE;
        trustData.fdwRevocationChecks = WTD_REVOKE_WHOLECHAIN;
        trustData.dwUnionChoice = WTD_CHOICE_FILE;
        trustData.pFile = &fileInfo;
        trustData.dwStateAction = WTD_STATEACTION_VERIFY;
        trustData.dwProvFlags = WTD_REVOCATION_CHECK_CHAIN | WTD_CACHE_ONLY_URL_RETRIEVAL;

        GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
        const LONG status = verifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &trustData);
        if (status == ERROR_SUCCESS && trustData.hWVTStateData != nullptr) {
            if (auto* provData = provDataFromState(trustData.hWVTStateData)) {
                if (auto* signer = getProvSigner(provData, 0, FALSE, 0);
                    signer && signer->dwError == 0 && signer->csCertChain >= 2) {
                    if (auto* leafProvCert = getProvCert(signer, 0);
                        leafProvCert && leafProvCert->pCert && leafProvCert->dwError == 0) {
                        wchar_t subjectBuf[256]{};
                        wchar_t orgBuf[256]{};
                        certGetNameString(
                            leafProvCert->pCert,
                            CERT_NAME_SIMPLE_DISPLAY_TYPE,
                            0,
                            nullptr,
                            subjectBuf,
                            static_cast<DWORD>(std::size(subjectBuf)));
                        certGetNameString(
                            leafProvCert->pCert,
                            CERT_NAME_ATTR_TYPE,
                            0,
                            const_cast<void*>(static_cast<const void*>(szOID_ORGANIZATION_NAME)),
                            orgBuf,
                            static_cast<DWORD>(std::size(orgBuf)));
                        info.subjectName = island::utf8::wideToUtf8(subjectBuf);
                        info.organizationName = island::utf8::wideToUtf8(orgBuf);

                        DWORD ekuBytes = 0;
                        if (certGetEku(leafProvCert->pCert, 0, nullptr, &ekuBytes) &&
                            ekuBytes >= sizeof(CERT_ENHKEY_USAGE)) {
                            std::vector<BYTE> ekuBuf(ekuBytes);
                            auto* eku = reinterpret_cast<PCERT_ENHKEY_USAGE>(ekuBuf.data());
                            if (certGetEku(leafProvCert->pCert, 0, eku, &ekuBytes)) {
                                for (DWORD i = 0; i < eku->cUsageIdentifier; ++i) {
                                    if (eku->rgpszUsageIdentifier[i] &&
                                        std::strcmp(eku->rgpszUsageIdentifier[i], szOID_PKIX_KP_CODE_SIGNING) == 0) {
                                        info.hasCodeSigningEku = true;
                                        break;
                                    }
                                }
                            }
                        }

                        auto readCertSha256 = [&](PCCERT_CONTEXT certCtx) -> std::string {
                            BYTE hashBytes[32]{};
                            DWORD hashLen = static_cast<DWORD>(sizeof(hashBytes));
                            if (!certGetProp(certCtx, CERT_SHA256_HASH_PROP_ID, hashBytes, &hashLen) ||
                                hashLen != 32u) {
                                return {};
                            }
                            static constexpr char kHex[] = "0123456789abcdef";
                            std::string out;
                            out.reserve(64u);
                            for (DWORD bi = 0; bi < hashLen; ++bi) {
                                out.push_back(kHex[(hashBytes[bi] >> 4u) & 0x0Fu]);
                                out.push_back(kHex[hashBytes[bi] & 0x0Fu]);
                            }
                            return out;
                        };

                        bool chainHealthy = true;
                        for (DWORD ci = 0; ci < signer->csCertChain; ++ci) {
                            auto* chainNode = getProvCert(signer, ci);
                            if (!chainNode || !chainNode->pCert || chainNode->dwError != 0) {
                                chainHealthy = false;
                                break;
                            }
                            std::string certSha = readCertSha256(chainNode->pCert);
                            if (!isValidSha256Hex(certSha)) {
                                chainHealthy = false;
                                break;
                            }
                            if (ci == 0) {
                                info.leafSha256 = certSha;
                            }
                            info.chainSha256.push_back(std::move(certSha));
                        }
                        if (chainHealthy && isValidSha256Hex(info.leafSha256)) {
                            info.signatureValid = true;
                            info.revocationChecked = true;
                        }
                    }
                }
            }
        }

        trustData.dwStateAction = WTD_STATEACTION_CLOSE;
        verifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &trustData);
    }

    if (crypt32) FreeLibrary(crypt32);
    FreeLibrary(wintrust);
    return info;
}

/// 查询当前宿主进程（LyricIsland.exe）自身的有效签名者叶子证书 SHA-256 指纹；
/// 若宿主未签名或验签失败则返回空串（对外部 DLL 自动 fail-closed）。
inline std::string queryCurrentHostProcessThumbprint() {
    wchar_t selfPath[32768]{};
    const DWORD selfLen = GetModuleFileNameW(nullptr, selfPath, ARRAYSIZE(selfPath));
    if (selfLen == 0 || selfLen >= ARRAYSIZE(selfPath)) {
        return {};
    }
    HANDLE hSelf = CreateFileW(
        selfPath,
        GENERIC_READ,
        FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (hSelf == INVALID_HANDLE_VALUE) {
        return {};
    }
    const ModuleAuthenticodeInfo selfSig = verifyModuleAuthenticode(hSelf, std::wstring(selfPath, selfLen));
    CloseHandle(hSelf);
    if (selfSig.signatureValid && selfSig.revocationChecked &&
        selfSig.hasCodeSigningEku && isValidSha256Hex(selfSig.leafSha256)) {
        return selfSig.leafSha256;
    }
    return {};
}

/// RAII 只读锁定模块会话：
/// 持有以 GENERIC_READ + FILE_SHARE_READ 打开的文件句柄（阻止其他进程写入、删除或重命名）、
/// 规范化本地路径 normalizedLocal 与校验阶段基于同一句柄计算的 SHA-256 摘要，彻底消除 TOCTOU 竞争窗口。
class LockedModuleSession {
public:
    LockedModuleSession() = default;
    LockedModuleSession(HANDLE hFile,
                        std::wstring normalizedLocal,
                        std::string sha256Hex,
                        ModuleAuthenticodeInfo authInfo) noexcept
        : hFile_(hFile),
          normalizedLocal_(std::move(normalizedLocal)),
          sha256Hex_(std::move(sha256Hex)),
          authInfo_(std::move(authInfo)) {}

    ~LockedModuleSession() { reset(); }

    LockedModuleSession(const LockedModuleSession&) = delete;
    LockedModuleSession& operator=(const LockedModuleSession&) = delete;

    LockedModuleSession(LockedModuleSession&& other) noexcept
        : hFile_(other.hFile_),
          normalizedLocal_(std::move(other.normalizedLocal_)),
          sha256Hex_(std::move(other.sha256Hex_)),
          authInfo_(std::move(other.authInfo_)) {
        other.hFile_ = INVALID_HANDLE_VALUE;
    }

    LockedModuleSession& operator=(LockedModuleSession&& other) noexcept {
        if (this != &other) {
            reset();
            hFile_ = other.hFile_;
            normalizedLocal_ = std::move(other.normalizedLocal_);
            sha256Hex_ = std::move(other.sha256Hex_);
            authInfo_ = std::move(other.authInfo_);
            other.hFile_ = INVALID_HANDLE_VALUE;
        }
        return *this;
    }

    void reset() noexcept {
        if (hFile_ != INVALID_HANDLE_VALUE && hFile_ != nullptr) {
            CloseHandle(hFile_);
            hFile_ = INVALID_HANDLE_VALUE;
        }
    }

    void setVerifiedMetadata(std::wstring normalizedLocal,
                             std::string sha256Hex,
                             ModuleAuthenticodeInfo authInfo) noexcept {
        normalizedLocal_ = std::move(normalizedLocal);
        sha256Hex_ = std::move(sha256Hex);
        authInfo_ = std::move(authInfo);
    }

    HANDLE handle() const noexcept { return hFile_; }
    const std::wstring& normalizedPath() const noexcept { return normalizedLocal_; }
    const std::string& sha256Hex() const noexcept { return sha256Hex_; }
    const ModuleAuthenticodeInfo& authInfo() const noexcept { return authInfo_; }
    explicit operator bool() const noexcept {
        return hFile_ != INVALID_HANDLE_VALUE && hFile_ != nullptr && !normalizedLocal_.empty();
    }

private:
    HANDLE hFile_ = INVALID_HANDLE_VALUE;
    std::wstring normalizedLocal_;
    std::string sha256Hex_;
    ModuleAuthenticodeInfo authInfo_;
};

inline bool readLockedHandleBytes(HANDLE hFile, std::string& outBytes, std::string& errorZhOut) {
    outBytes.clear();
    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(hFile, &fileSize) || fileSize.QuadPart <= 0 ||
        static_cast<uint64_t>(fileSize.QuadPart) > static_cast<uint64_t>(kMaxModuleDllBytes)) {
        errorZhOut = "模块 DLL 体积超出允许上限或为空";
        return false;
    }
    LARGE_INTEGER zero{};
    if (!SetFilePointerEx(hFile, zero, nullptr, FILE_BEGIN)) {
        errorZhOut = "无法定位已锁定模块 DLL 句柄偏移";
        return false;
    }
    outBytes.resize(static_cast<size_t>(fileSize.QuadPart));
    size_t totalRead = 0;
    while (totalRead < outBytes.size()) {
        DWORD got = 0;
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(outBytes.size() - totalRead, 65536u));
        if (!ReadFile(hFile, outBytes.data() + totalRead, chunk, &got, nullptr) || got == 0) {
            outBytes.clear();
            errorZhOut = "读取已锁定模块 DLL 句柄内容失败";
            return false;
        }
        totalRead += got;
    }
    (void)SetFilePointerEx(hFile, zero, nullptr, FILE_BEGIN);
    return true;
}

inline bool writeLockedSessionToStagedAtomically(const LockedModuleSession& session,
                                                 const std::filesystem::path& dstPath,
                                                 std::string& errorZhOut) {
    if (!session) {
        errorZhOut = "模块只读锁定会话无效";
        return false;
    }
    std::string lockedBytes;
    if (!readLockedHandleBytes(session.handle(), lockedBytes, errorZhOut)) {
        return false;
    }
    const std::string actualSha = island::backup::sha256Hex(lockedBytes);
    if (!isValidSha256Hex(actualSha) || actualSha != session.sha256Hex()) {
        errorZhOut = "暂存阶段校验锁定句柄 SHA-256 摘要不一致，拒绝暂存";
        return false;
    }
    const auto parent = dstPath.parent_path();
    std::error_code ec;
    if (!parent.empty()) {
        if (std::filesystem::exists(parent, ec) && !ec &&
            island::atomic_file::isSymlinkOrReparsePoint(parent)) {
            errorZhOut = "模块暂存目录为符号链接或重解析点，拒绝写入";
            return false;
        }
        ec.clear();
        std::filesystem::create_directories(parent, ec);
        if (ec || island::atomic_file::isSymlinkOrReparsePoint(parent)) {
            errorZhOut = "无法创建受控模块暂存目录";
            return false;
        }
    }
    if (island::atomic_file::isSymlinkOrReparsePoint(dstPath)) {
        errorZhOut = "目标暂存文件为符号链接或重解析点，拒绝覆盖";
        return false;
    }

    const std::string tmpName = ".dotisle-stage-" + island::atomic_file::detail::randomHex(8) + ".tmp";
    const std::filesystem::path tmpPath = parent.empty() ? std::filesystem::path(tmpName) : (parent / tmpName);
    HANDLE hOut = CreateFileW(
        tmpPath.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (hOut == INVALID_HANDLE_VALUE) {
        errorZhOut = "无法独占创建模块暂存临时文件";
        return false;
    }
    bool writeOk = true;
    size_t offset = 0;
    while (offset < lockedBytes.size()) {
        DWORD written = 0;
        const DWORD chunk = static_cast<DWORD>(std::min<size_t>(lockedBytes.size() - offset, 65536u));
        if (!WriteFile(hOut, lockedBytes.data() + offset, chunk, &written, nullptr) || written == 0) {
            writeOk = false;
            break;
        }
        offset += written;
    }
    if (writeOk && !FlushFileBuffers(hOut)) {
        writeOk = false;
    }
    CloseHandle(hOut);
    if (!writeOk) {
        DeleteFileW(tmpPath.c_str());
        errorZhOut = "写入模块暂存临时文件失败";
        return false;
    }
    if (!MoveFileExW(tmpPath.c_str(), dstPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmpPath.c_str());
        errorZhOut = "原子提交模块暂存文件失败";
        return false;
    }
    return true;
}

// 在执行任何可能触发 DllMain 的 LoadLibraryExW 之前完成全部安全边界校验、签名者白名单校验与非执行映像预检，
// 并返回持续持有只读共享锁（FILE_SHARE_READ）、规范化路径与 SHA-256 摘要的 RAII 会话对象。
inline std::optional<LockedModuleSession> verifyModuleBeforeExecutableLoad(
    const std::filesystem::path& filePath,
    const std::vector<std::filesystem::path>& controlledRoots,
    std::string& errorZhOut,
    const ModuleTrustPolicy* policyOverride = nullptr) {
    if (!validateModuleDllPath(filePath, &errorZhOut)) {
        return std::nullopt;
    }
    const DWORD attrs = GetFileAttributesW(filePath.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        errorZhOut = "找不到指定的模块 DLL 文件";
        return std::nullopt;
    }
    if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        errorZhOut = "安全策略拒绝加载符号链接或重解析点指向的模块 DLL";
        return std::nullopt;
    }

    HANDLE hFile = CreateFileW(
        filePath.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        errorZhOut = "无法以只读共享锁方式打开模块 DLL 进行安全校验";
        return std::nullopt;
    }
    LockedModuleSession session(hFile, {}, {}, {});

    BY_HANDLE_FILE_INFORMATION bhfi{};
    if (!GetFileInformationByHandle(session.handle(), &bhfi) ||
        (bhfi.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0) {
        errorZhOut = "安全策略拒绝加载符号链接、重解析点或目录目标";
        return std::nullopt;
    }

    std::wstring finalWide;
    const DWORD needed = GetFinalPathNameByHandleW(session.handle(), nullptr, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (needed == 0 || needed > 32768u) {
        errorZhOut = "无法规范化模块 DLL 最终路径";
        return std::nullopt;
    }
    finalWide.resize(needed);
    const DWORD got = GetFinalPathNameByHandleW(session.handle(), finalWide.data(), needed, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (got == 0 || got >= needed) {
        errorZhOut = "无法解析模块 DLL 最终路径";
        return std::nullopt;
    }
    finalWide.resize(got);

    // 规范化后若落入 \\?\UNC\ 立即拒绝，剥离本地盘符前缀 \\?\ 后再次做完整路径策略校验
    std::wstring normalizedLocal = finalWide;
    if (normalizedLocal.size() >= 8 &&
        _wcsnicmp(normalizedLocal.c_str(), L"\\\\?\\UNC\\", 8) == 0) {
        errorZhOut = "安全策略拒绝重定向至 UNC 网络路径的模块 DLL";
        return std::nullopt;
    }
    if (normalizedLocal.size() >= 4 && normalizedLocal.compare(0, 4, L"\\\\?\\") == 0) {
        normalizedLocal.erase(0, 4);
    }

    const std::string normalizedUtf8 = detail::pathToUtf8String(std::filesystem::path(normalizedLocal));

    // 在持有 FILE_SHARE_READ 锁的情况下直接基于句柄计算 SHA-256 摘要
    std::string lockedBytes;
    if (!readLockedHandleBytes(session.handle(), lockedBytes, errorZhOut)) {
        return std::nullopt;
    }
    const std::string sha256Hex = island::backup::sha256Hex(lockedBytes);
    if (!isValidSha256Hex(sha256Hex)) {
        errorZhOut = "无法计算模块 DLL 的 SHA-256 摘要";
        return std::nullopt;
    }

    ModuleTrustPolicy activePolicy{};
    if (policyOverride) {
        activePolicy = *policyOverride;
    } else {
        if (controlledRoots.empty()) {
            activePolicy.controlledRoots = defaultControlledModuleRoots();
        } else {
            activePolicy.controlledRoots.reserve(controlledRoots.size());
            for (const auto& r : controlledRoots) {
                if (!r.empty()) {
                    activePolicy.controlledRoots.push_back(
                        detail::pathToUtf8String(normalizeControlledRootWin32(r)));
                }
            }
        }
        activePolicy.hostProcessThumbprint = queryCurrentHostProcessThumbprint();
        activePolicy.allowUnsignedInControlledRoots = true;
    }

    const ModuleAuthenticodeInfo authInfo = verifyModuleAuthenticode(session.handle(), normalizedLocal);
    if (!evaluateModuleLoadPolicy(normalizedUtf8, authInfo, activePolicy, &errorZhOut)) {
        return std::nullopt;
    }

    // 优先以非执行方式映射校验映像完整性（绝不触发 DllMain，且全程保持只读锁句柄存活）
    const UINT prevMode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    HMODULE dataMod = LoadLibraryExW(
        normalizedLocal.c_str(),
        nullptr,
        LOAD_LIBRARY_AS_DATAFILE_EXCLUSIVE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    SetErrorMode(prevMode);
    if (!dataMod) {
        errorZhOut = "模块 DLL 非执行映像预检失败";
        return std::nullopt;
    }
    FreeLibrary(dataMod);

    // 转移已锁定的句柄、规范化路径与 SHA-256 摘要给调用方，直至加载与暂存全部结束才释放
    session.setVerifiedMetadata(std::move(normalizedLocal), sha256Hex, authInfo);
    return session;
}

inline std::string extractJsonStringField(std::string_view json, std::string_view key) {
    const std::string needle = std::string("\"") + std::string(key) + "\":\"";
    const auto pos = json.find(needle);
    if (pos == std::string_view::npos) return {};
    const auto start = pos + needle.size();
    const auto end = json.find('"', start);
    if (end == std::string_view::npos) return {};
    return std::string(json.substr(start, end - start));
}

inline bool jsonHealthSucceeded(std::string_view json) {
    return json.find("\"success\":true") != std::string_view::npos ||
           json.find("\"success\": true") != std::string_view::npos;
}

inline std::string callService(HMODULE mod, std::string_view request) {
    struct Buffer { uint8_t* ptr; size_t len; };
    using Call = Buffer(__cdecl*)(const uint8_t*, size_t);
    using Free = void(__cdecl*)(Buffer);
    auto call = reinterpret_cast<Call>(GetProcAddress(mod, "dotisle_service_call"));
    auto release = reinterpret_cast<Free>(GetProcAddress(mod, "dotisle_service_free"));
    if (!call || !release) return {};
    const auto buf = call(reinterpret_cast<const uint8_t*>(request.data()), request.size());
    std::string out;
    if (buf.ptr && buf.len) out.assign(reinterpret_cast<char*>(buf.ptr), buf.len);
    release(buf);
    return out;
}

inline ModuleInspectResult inspectModuleDll(const std::filesystem::path& filePath,
                                            std::string_view expectedId,
                                            bool requireHealth,
                                            const std::vector<std::filesystem::path>& controlledRoots = {},
                                            std::optional<LockedModuleSession>* outLockedSession = nullptr) {
    ModuleInspectResult res{};
    if (outLockedSession) outLockedSession->reset();
    if (!validateModuleDllPath(filePath, &res.errorZh)) {
        return res;
    }
    auto lockedSession = verifyModuleBeforeExecutableLoad(filePath, controlledRoots, res.errorZh);
    if (!lockedSession || !(*lockedSession)) {
        return res;
    }

    // 全程持有只读共享锁，基于已规范化路径执行 PE 校验与 LoadLibraryExW（绝不退回原始未规范化 filePath）
    const std::filesystem::path lockedPath(lockedSession->normalizedPath());
    const auto pe = validatePeDllFile(lockedPath);
    res.is64Bit = pe.is64Bit;
    if (!pe.valid) {
        res.errorZh = pe.errorZh;
        return res;
    }
    if (pe.is64Bit != processIs64Bit()) {
        res.errorZh = "模块 DLL 架构与当前进程不匹配";
        return res;
    }

    const UINT previous = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    HMODULE mod = LoadLibraryExW(lockedSession->normalizedPath().c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetErrorMode(previous);
    if (!mod) {
        res.errorZh = "无法加载模块 DLL 进行身份校验";
        return res;
    }

    auto fail = [&](const char* message) {
        FreeLibrary(mod);
        res.errorZh = message;
        return res;
    };

    if (expectedId == "desktop") {
        using Abi = uint32_t(__cdecl*)();
        auto abi = reinterpret_cast<Abi>(GetProcAddress(mod, "dotisle_desktop_abi"));
        if (!abi || abi() != 1u) return fail("桌面模块身份校验失败");
        res.id = "desktop";
        res.version = std::string(kBuiltinModuleVersion);
        res.valid = true;
        FreeLibrary(mod);
        if (outLockedSession) *outLockedSession = std::move(lockedSession);
        return res;
    }

    if (expectedId == "core") {
        using Abi = uint32_t(__cdecl*)();
        using Kind = uint32_t(__cdecl*)();
        auto abi = reinterpret_cast<Abi>(GetProcAddress(mod, "dotisle_module_abi"));
        auto kind = reinterpret_cast<Kind>(GetProcAddress(mod, "dotisle_module_kind"));
        if (!abi || !kind || abi() != 1u || kind() != 1u) return fail("CORE 模块身份校验失败");
    }

    const auto describe = callService(mod, R"({"method":"describe"})");
    if (describe.empty()) return fail("模块缺少 describe 身份接口");
    res.id = extractJsonStringField(describe, "id");
    res.version = extractJsonStringField(describe, "version");
    res.probe = extractJsonStringField(describe, "probe");
    if (res.id != expectedId) {
        FreeLibrary(mod);
        res.errorZh = "模块身份与目标模块不匹配";
        return res;
    }
    if (requireHealth) {
        const auto health = callService(mod, R"({"method":"health"})");
        if (!jsonHealthSucceeded(health)) return fail("模块健康检查失败");
    }
    res.valid = true;
    FreeLibrary(mod);
    if (outLockedSession) *outLockedSession = std::move(lockedSession);
    return res;
}

inline std::string queryFocusProbeSuffix(const std::filesystem::path& filePath,
                                         const std::vector<std::filesystem::path>& controlledRoots = {}) {
    std::string errZh;
    auto lockedSession = verifyModuleBeforeExecutableLoad(filePath, controlledRoots, errZh);
    if (!lockedSession || !(*lockedSession)) {
        return {};
    }
    const UINT previous = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    HMODULE mod = LoadLibraryExW(lockedSession->normalizedPath().c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    SetErrorMode(previous);
    if (!mod) return {};
    const auto describe = callService(mod, R"({"method":"describe"})");
    auto probe = extractJsonStringField(describe, "probe");
    if (probe.empty()) {
        const auto reply = callService(mod, R"({"method":"timerSubtitle"})");
        probe = extractJsonStringField(reply, "suffix");
    }
    FreeLibrary(mod);
    return probe;
}

inline CommandOutcome stageInspected(ModuleManager& mgr,
                                     const std::filesystem::path& appDir,
                                     const std::filesystem::path& dataDir,
                                     std::string_view id,
                                     const std::filesystem::path& sourcePath) {
    if (!isKnownModuleId(id)) {
        return {false, "未知模块标识", false};
    }
    std::vector<std::filesystem::path> roots;
    if (!appDir.empty()) roots.push_back(appDir);
    if (!dataDir.empty()) {
        roots.push_back(dataDir / "Cache" / "ModuleStage");
        roots.push_back(dataDir / "Cache" / "ModuleBackups");
    }
    std::optional<LockedModuleSession> lockedSession;
    const auto identity = inspectModuleDll(sourcePath, id, false, roots, &lockedSession);
    if (!identity.valid || !lockedSession || !(*lockedSession)) {
        return {false, identity.errorZh.empty() ? "模块身份校验失败" : identity.errorZh, false};
    }
    if (dataDir.empty()) {
        return mgr.stage(appDir, dataDir, id, std::filesystem::path(lockedSession->normalizedPath()));
    }
    // 直接复用已验签的只读锁定句柄写入 staged.dll 并核对 SHA-256 一致，彻底消除二次按路径读取的 TOCTOU 竞争窗口
    const auto dst = dataDir / "Cache" / "ModuleStage" / std::string(id) / "staged.dll";
    std::string stageErr;
    if (!writeLockedSessionToStagedAtomically(*lockedSession, dst, stageErr)) {
        return {false, stageErr.empty() ? "复制暂存模块文件失败" : stageErr, false};
    }
    return mgr.commitPreStagedFile(appDir, dataDir, id, dst);
}

inline bool loadAndHealthCheckModules(const std::filesystem::path& appDir,
                                      std::string& errorZh,
                                      std::string& focusProbe) {
    focusProbe.clear();
    const std::vector<std::filesystem::path> roots = appDir.empty()
                                                         ? std::vector<std::filesystem::path>{}
                                                         : std::vector<std::filesystem::path>{appDir};
    for (const auto& desc : kModuleCatalog) {
        const auto path = appDir / desc.fileName;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec)) {
            errorZh = std::string("缺少模块文件 ") + std::string(desc.fileName);
            return false;
        }
        const auto inspected = inspectModuleDll(path, desc.id, desc.id != "desktop", roots);
        if (!inspected.valid) {
            errorZh = inspected.errorZh.empty()
                          ? (std::string("模块 ") + std::string(desc.id) + " 初始化失败")
                          : inspected.errorZh;
            return false;
        }
        if (desc.id == "focus") {
            focusProbe = inspected.probe;
            if (focusProbe.empty()) focusProbe = queryFocusProbeSuffix(path, roots);
        }
    }
    return true;
}

#endif // _WIN32

} // namespace island::module_mgmt
