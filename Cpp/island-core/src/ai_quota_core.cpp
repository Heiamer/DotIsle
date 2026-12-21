#include "ai_quota_core.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincrypt.h>
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

namespace island::ai_quota {
namespace {

constexpr size_t kMaxCredentialFileBytes = 48 * 1024;
constexpr size_t kMaxTokenLength = 8192;

void secureZero(void* ptr, size_t len) {
    if (!ptr || len == 0) return;
#ifdef _WIN32
    SecureZeroMemory(ptr, len);
#else
    volatile unsigned char* p = static_cast<volatile unsigned char*>(ptr);
    while (len--) *p++ = 0;
#endif
}

std::string jsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8]{};
                std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
        }
    }
    return out;
}

// Extract a top-level or nested string field from a simple JSON object safely.
std::optional<std::string> extractJsonStringField(std::string_view json, std::string_view key) {
    std::string needle = "\"" + std::string(key) + "\"";
    size_t pos = json.find(needle);
    while (pos != std::string_view::npos) {
        size_t i = pos + needle.size();
        while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
        if (i < json.size() && json[i] == ':') {
            ++i;
            while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
            if (i < json.size() && json[i] == '"') {
                ++i;
                std::string out;
                while (i < json.size()) {
                    char c = json[i++];
                    if (c == '"') return out;
                    if (c == '\\' && i < json.size()) {
                        char e = json[i++];
                        switch (e) {
                        case '"': out.push_back('"'); break;
                        case '\\': out.push_back('\\'); break;
                        case '/': out.push_back('/'); break;
                        case 'n': out.push_back('\n'); break;
                        case 'r': out.push_back('\r'); break;
                        case 't': out.push_back('\t'); break;
                        default: return std::nullopt;
                        }
                    } else if (static_cast<unsigned char>(c) < 0x20) {
                        return std::nullopt;
                    } else {
                        out.push_back(c);
                    }
                }
                return std::nullopt;
            }
        }
        pos = json.find(needle, pos + 1);
    }
    return std::nullopt;
}

std::optional<double> extractJsonNumberField(std::string_view json, std::string_view key) {
    std::string needle = "\"" + std::string(key) + "\"";
    size_t pos = json.find(needle);
    while (pos != std::string_view::npos) {
        size_t i = pos + needle.size();
        while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
        if (i < json.size() && json[i] == ':') {
            ++i;
            while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
            size_t start = i;
            if (i < json.size() && json[i] == '-') ++i;
            bool hasDigit = false;
            while (i < json.size() && std::isdigit(static_cast<unsigned char>(json[i]))) { hasDigit = true; ++i; }
            if (i < json.size() && json[i] == '.') {
                ++i;
                while (i < json.size() && std::isdigit(static_cast<unsigned char>(json[i]))) { hasDigit = true; ++i; }
            }
            if (i < json.size() && (json[i] == 'e' || json[i] == 'E')) {
                ++i;
                if (i < json.size() && (json[i] == '+' || json[i] == '-')) ++i;
                while (i < json.size() && std::isdigit(static_cast<unsigned char>(json[i]))) ++i;
            }
            if (hasDigit) {
                std::string tok(json.substr(start, i - start));
                char* endPtr = nullptr;
                double v = std::strtod(tok.c_str(), &endPtr);
                if (endPtr && *endPtr == '\0' && std::isfinite(v)) return v;
            }
        }
        pos = json.find(needle, pos + 1);
    }
    return std::nullopt;
}

std::optional<bool> extractJsonBoolField(std::string_view json, std::string_view key) {
    std::string needle = "\"" + std::string(key) + "\"";
    size_t pos = json.find(needle);
    while (pos != std::string_view::npos) {
        size_t i = pos + needle.size();
        while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
        if (i < json.size() && json[i] == ':') {
            ++i;
            while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
            if (json.substr(i, 4) == "true") return true;
            if (json.substr(i, 5) == "false") return false;
        }
        pos = json.find(needle, pos + 1);
    }
    return std::nullopt;
}

std::optional<std::string_view> extractJsonObjectBlock(std::string_view json, std::string_view key) {
    std::string needle = "\"" + std::string(key) + "\"";
    size_t pos = json.find(needle);
    while (pos != std::string_view::npos) {
        size_t i = pos + needle.size();
        while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
        if (i < json.size() && json[i] == ':') {
            ++i;
            while (i < json.size() && std::isspace(static_cast<unsigned char>(json[i]))) ++i;
            if (i < json.size() && json[i] == '{') {
                size_t start = i;
                int depth = 0;
                bool inStr = false;
                bool esc = false;
                for (; i < json.size(); ++i) {
                    char c = json[i];
                    if (inStr) {
                        if (esc) esc = false;
                        else if (c == '\\') esc = true;
                        else if (c == '"') inStr = false;
                    } else {
                        if (c == '"') inStr = true;
                        else if (c == '{') ++depth;
                        else if (c == '}') {
                            --depth;
                            if (depth == 0) return json.substr(start, i - start + 1);
                        }
                    }
                }
            }
        }
        pos = json.find(needle, pos + 1);
    }
    return std::nullopt;
}

bool isStructurallyValidJsonObject(std::string_view raw) {
    size_t i = 0;
    auto skipWs = [&]() {
        while (i < raw.size() && std::isspace(static_cast<unsigned char>(raw[i]))) ++i;
    };
    skipWs();
    if (i >= raw.size() || raw[i] != '{') return false;
    int braceDepth = 0;
    int bracketDepth = 0;
    bool inStr = false;
    bool esc = false;
    for (; i < raw.size(); ++i) {
        char c = raw[i];
        if (inStr) {
            if (esc) {
                esc = false;
            } else if (c == '\\') {
                esc = true;
            } else if (c == '"') {
                inStr = false;
            } else if (static_cast<unsigned char>(c) < 0x20) {
                return false;
            }
        } else {
            if (c == '"') {
                inStr = true;
            } else if (c == '{') {
                ++braceDepth;
            } else if (c == '}') {
                --braceDepth;
                if (braceDepth < 0) return false;
                if (braceDepth == 0 && bracketDepth == 0) {
                    ++i;
                    skipWs();
                    return i == raw.size();
                }
            } else if (c == '[') {
                ++bracketDepth;
            } else if (c == ']') {
                --bracketDepth;
                if (bracketDepth < 0) return false;
            }
        }
    }
    return false;
}

std::string formatUsd(double amount) {
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "$%.2f", amount);
    return buf;
}

std::string formatPercentLeft(double left) {
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "剩余 %.1f%%", std::clamp(left, 0.0, 100.0));
    return buf;
}

} // namespace

DpapiBackend defaultDpapiBackend() {
    DpapiBackend b;
#ifdef _WIN32
    b.protect = [](const std::vector<uint8_t>& plain) -> std::optional<std::vector<uint8_t>> {
        if (plain.empty()) return std::nullopt;
        DATA_BLOB inBlob{static_cast<DWORD>(plain.size()), const_cast<BYTE*>(plain.data())};
        DATA_BLOB outBlob{};
        if (!CryptProtectData(&inBlob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
            return std::nullopt;
        }
        std::vector<uint8_t> out(outBlob.pbData, outBlob.pbData + outBlob.cbData);
        LocalFree(outBlob.pbData);
        return out;
    };
    b.unprotect = [](const std::vector<uint8_t>& cipher) -> std::optional<std::vector<uint8_t>> {
        if (cipher.empty()) return std::nullopt;
        DATA_BLOB inBlob{static_cast<DWORD>(cipher.size()), const_cast<BYTE*>(cipher.data())};
        DATA_BLOB outBlob{};
        if (!CryptUnprotectData(&inBlob, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &outBlob)) {
            return std::nullopt;
        }
        std::vector<uint8_t> out(outBlob.pbData, outBlob.pbData + outBlob.cbData);
        secureZero(outBlob.pbData, outBlob.cbData);
        LocalFree(outBlob.pbData);
        return out;
    };
#else
    b.protect = [](const std::vector<uint8_t>&) -> std::optional<std::vector<uint8_t>> { return std::nullopt; };
    b.unprotect = [](const std::vector<uint8_t>&) -> std::optional<std::vector<uint8_t>> { return std::nullopt; };
#endif
    return b;
}

bool isValidProfileId(std::string_view id) {
    if (id.size() != 32) return false;
    return std::ranges::all_of(id, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

std::filesystem::path credentialFilePath(const std::filesystem::path& dataDir, std::string_view id) {
    return dataDir / "ai-quota" / (std::string(id) + ".dpapi");
}

bool writeCredential(const std::filesystem::path& dataDir,
                     std::string_view id,
                     const CredentialEnvelope& env,
                     const DpapiBackend* backend) {
    if (dataDir.empty() || !isValidProfileId(id) || env.provider.empty() ||
        env.token.empty() || env.token.size() > kMaxTokenLength) {
        return false;
    }
    for (unsigned char c : env.token) {
        if (c <= 0x20 || c >= 0x7f) return false;
    }

    std::string payload = "{\"provider\":\"" + jsonEscape(env.provider) +
                          "\",\"site\":\"" + jsonEscape(env.site) +
                          "\",\"token\":\"" + jsonEscape(env.token) + "\"}";
    std::vector<uint8_t> plain(payload.begin(), payload.end());
    secureZero(payload.data(), payload.size());

    auto activeBackend = backend ? *backend : defaultDpapiBackend();
    auto cipher = activeBackend.protect ? activeBackend.protect(plain) : std::nullopt;
    secureZero(plain.data(), plain.size());
    if (!cipher || cipher->empty() || cipher->size() > kMaxCredentialFileBytes) {
        return false;
    }

    auto target = credentialFilePath(dataDir, id);
    std::error_code ec;
    std::filesystem::create_directories(target.parent_path(), ec);
    if (ec) return false;

    auto tmp = target;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(reinterpret_cast<const char*>(cipher->data()), static_cast<std::streamsize>(cipher->size()));
        f.flush();
        if (!f) return false;
    }
    std::filesystem::rename(tmp, target, ec);
    if (ec) {
        std::filesystem::remove(target, ec);
        ec.clear();
        std::filesystem::rename(tmp, target, ec);
    }
    return !ec;
}

std::optional<CredentialEnvelope> readCredential(const std::filesystem::path& dataDir,
                                                 std::string_view id,
                                                 std::string_view expectedProvider,
                                                 std::string_view expectedSite,
                                                 const DpapiBackend* backend) {
    if (dataDir.empty() || !isValidProfileId(id)) return std::nullopt;
    auto path = credentialFilePath(dataDir, id);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return std::nullopt;
    auto sz = std::filesystem::file_size(path, ec);
    if (ec || sz == 0 || sz > kMaxCredentialFileBytes) return std::nullopt;

    std::ifstream f(path, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<uint8_t> cipher(static_cast<size_t>(sz));
    if (!f.read(reinterpret_cast<char*>(cipher.data()), static_cast<std::streamsize>(sz))) return std::nullopt;

    auto activeBackend = backend ? *backend : defaultDpapiBackend();
    auto plain = activeBackend.unprotect ? activeBackend.unprotect(cipher) : std::nullopt;
    if (!plain || plain->empty()) return std::nullopt;

    std::string text(reinterpret_cast<const char*>(plain->data()), plain->size());
    secureZero(plain->data(), plain->size());

    if (!isStructurallyValidJsonObject(text)) {
        secureZero(text.data(), text.size());
        return std::nullopt;
    }

    auto prov = extractJsonStringField(text, "provider");
    auto site = extractJsonStringField(text, "site");
    auto tok = extractJsonStringField(text, "token");
    secureZero(text.data(), text.size());

    if (!prov || !site || !tok || tok->empty()) return std::nullopt;
    if (*prov != expectedProvider || *site != expectedSite) return std::nullopt;

    return CredentialEnvelope{std::move(*prov), std::move(*site), std::move(*tok)};
}

bool hasCredentialFile(const std::filesystem::path& dataDir, std::string_view id) {
    if (dataDir.empty() || !isValidProfileId(id)) return false;
    auto path = credentialFilePath(dataDir, id);
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return false;
    auto sz = std::filesystem::file_size(path, ec);
    return !ec && sz > 0 && sz <= kMaxCredentialFileBytes;
}

bool removeCredentialFile(const std::filesystem::path& dataDir, std::string_view id) {
    if (dataDir.empty() || !isValidProfileId(id)) return false;
    std::error_code ec;
    return std::filesystem::remove(credentialFilePath(dataDir, id), ec) && !ec;
}

std::string maskSecret(std::string_view token) {
    if (token.empty()) return "未配置";
    if (token.size() <= 8) return "••••••••";
    return std::string(token.substr(0, 3)) + "••••" + std::string(token.substr(token.size() - 4));
}

QuotaProbeResult evaluateHttpFailure(bool transportOk, int statusCode) {
    QuotaProbeResult r;
    r.ok = false;
    r.remainingPct = -1.0;
    if (!transportOk) {
        r.status = "网络请求失败";
        return r;
    }
    if (statusCode == 401 || statusCode == 403) {
        r.status = "鉴权失败，请检查凭据";
        return r;
    }
    if (statusCode == 429) {
        r.status = "请求受限 (429)";
        return r;
    }
    if (statusCode < 200 || statusCode >= 300) {
        r.status = "服务返回错误 (" + std::to_string(statusCode) + ")";
        return r;
    }
    r.ok = true;
    r.status = "已连接";
    return r;
}

QuotaProbeResult parseOpenAiQuotaJson(std::string_view body) {
    QuotaProbeResult r;
    if (!isStructurallyValidJsonObject(body)) {
        r.status = "返回数据格式无效";
        return r;
    }
    auto avail = extractJsonNumberField(body, "total_available");
    auto granted = extractJsonNumberField(body, "total_granted");
    auto used = extractJsonNumberField(body, "total_used");
    if (avail && *avail >= 0.0) {
        r.ok = true;
        r.status = "已连接";
        r.metrics.push_back({"可用额度", formatUsd(*avail), -1.0});
        if (granted && *granted > 0.0) {
            double pct = std::clamp((*avail / *granted) * 100.0, 0.0, 100.0);
            r.remainingPct = pct;
            r.metrics.push_back({"剩余比例", formatPercentLeft(pct), pct});
        }
        return r;
    }
    if (granted && used && *granted > 0.0) {
        double left = std::max(0.0, *granted - *used);
        double pct = std::clamp((left / *granted) * 100.0, 0.0, 100.0);
        r.ok = true;
        r.status = "已连接";
        r.remainingPct = pct;
        r.metrics.push_back({"可用额度", formatUsd(left), pct});
        return r;
    }
    r.status = "接口未返回额度字段";
    return r;
}

QuotaProbeResult parseAnthropicQuotaJson(std::string_view body,
                                         std::optional<double> headerRemainingPct) {
    QuotaProbeResult r;
    if (headerRemainingPct && std::isfinite(*headerRemainingPct) &&
        *headerRemainingPct >= 0.0 && *headerRemainingPct <= 100.0) {
        r.ok = true;
        r.status = "已连接";
        r.remainingPct = *headerRemainingPct;
        r.metrics.push_back({"速率余量", formatPercentLeft(*headerRemainingPct), *headerRemainingPct});
        return r;
    }
    if (!isStructurallyValidJsonObject(body)) {
        r.status = "返回数据格式无效";
        return r;
    }
    auto rem = extractJsonNumberField(body, "remaining_usd");
    auto lim = extractJsonNumberField(body, "limit_usd");
    if (rem && *rem >= 0.0) {
        r.ok = true;
        r.status = "已连接";
        double pct = (lim && *lim > 0.0) ? std::clamp((*rem / *lim) * 100.0, 0.0, 100.0) : -1.0;
        r.remainingPct = pct;
        r.metrics.push_back({"账户余额", formatUsd(*rem), pct});
        return r;
    }
    r.status = "接口未返回额度字段";
    return r;
}

QuotaProbeResult parseGeminiQuotaJson(std::string_view body) {
    QuotaProbeResult r;
    if (!isStructurallyValidJsonObject(body)) {
        r.status = "返回数据格式无效";
        return r;
    }
    auto frac = extractJsonNumberField(body, "remainingFraction");
    if (!frac) frac = extractJsonNumberField(body, "remaining_fraction");
    if (frac && *frac >= 0.0 && *frac <= 1.0) {
        double pct = (*frac) * 100.0;
        r.ok = true;
        r.status = "已连接";
        r.remainingPct = pct;
        r.metrics.push_back({"剩余额度", formatPercentLeft(pct), pct});
        return r;
    }
    r.status = "接口未返回额度字段";
    return r;
}

SettingsCompatResult loadAiSettingsCompat(const std::filesystem::path& settingsFile) {
    SettingsCompatResult res;
    std::error_code ec;
    if (!std::filesystem::exists(settingsFile, ec)) {
        res.state = SettingsCompatResult::State::CleanInstall;
        return res;
    }
    std::ifstream f(settingsFile, std::ios::binary);
    if (!f) {
        res.state = SettingsCompatResult::State::CorruptPreserved;
        res.preserveOriginalFile = true;
        res.error = "settings.json 读取失败，原文件已保留";
        return res;
    }
    std::string raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (!isStructurallyValidJsonObject(raw)) {
        res.state = SettingsCompatResult::State::CorruptPreserved;
        res.preserveOriginalFile = true;
        res.error = "settings.json 格式损坏，原文件已保留";
        return res;
    }

    if (auto qBlock = extractJsonObjectBlock(raw, "AiQuotaMonitor")) {
        if (auto en = extractJsonBoolField(*qBlock, "enabled")) res.aiQuotaEnabled = *en;
    }

    auto sBlock = extractJsonObjectBlock(raw, "AiSessionMonitor");
    if (!sBlock) {
        // Legacy 5.6.2 settings.json without AiSessionMonitor -> safely default to disabled
        res.state = SettingsCompatResult::State::UpgradedFromLegacy;
        res.aiSessionEnabled = false;
        return res;
    }

    res.state = SettingsCompatResult::State::Loaded;
    if (auto v = extractJsonBoolField(*sBlock, "enabled")) res.aiSessionEnabled = *v;
    if (auto v = extractJsonBoolField(*sBlock, "claude")) res.aiSessionClaude = *v;
    if (auto v = extractJsonBoolField(*sBlock, "codex")) res.aiSessionCodex = *v;
    if (auto v = extractJsonBoolField(*sBlock, "gemini")) res.aiSessionGemini = *v;
    if (auto v = extractJsonNumberField(*sBlock, "activeWindowSec")) {
        res.aiSessionActiveWindowSec = std::clamp<int64_t>(static_cast<int64_t>(*v), 30, 3600);
    }
    if (auto v = extractJsonBoolField(*sBlock, "allowApproval")) res.aiSessionAllowApproval = *v;
    if (auto v = extractJsonBoolField(*sBlock, "jumpToWindow")) res.aiSessionJumpToWindow = *v;
    return res;
}

} // namespace island::ai_quota
