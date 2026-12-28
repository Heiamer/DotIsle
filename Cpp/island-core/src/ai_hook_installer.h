#pragma once

// DotIsle 本地 AI Agent Hook 安全安装与原子配置合并核心（纯 C++23 跨平台头文件）
// 职责：
// 1. 将 Hook 客户端 curl 超时与服务端审批等待窗口严格对齐（避免固定 -m 5 截断长达 300s 的人工审批流）；
// 2. 严格解析既有 RFC 8259 JSON 配置文件（明确拒绝 UTF-8 BOM、JSONC 注释、尾逗号、损坏 JSON、空文件或非 Object 根节点），
//    原文件存在但解析/读取失败时严禁回退为空对象 {} 截断覆写，必须失败拒写并逐字节保留原文件；
// 3. 保留原有顶层键与其他 Hook 条目，幂等合并 DotIsle Hook 并在重装时升级旧版 -m 5 命令；
// 4. 正常写入统一经由同目录唯一临时文件落盘后原子替换（Win32 FlushFileBuffers + MoveFileExW / POSIX rename）。

#include "json_escape.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace island::ai_hook_installer {

inline constexpr int64_t kMinApprovalTimeoutSec = 5;
inline constexpr int64_t kMaxApprovalTimeoutSec = 3600;
inline constexpr int64_t kDefaultApprovalTimeoutSec = 300;
inline constexpr int64_t kHookCurlConnectTimeoutSec = 5;
inline constexpr int64_t kHookCurlTimeoutBufferSec = 15;
inline constexpr size_t kMaxHookConfigBytes = 8 * 1024 * 1024;
inline constexpr int kMaxJsonNestingDepth = 64;

/// 计算与服务端审批等待窗口对齐的 curl -m 最大超时秒数（服务端超时 + 15s 缓冲，确保客户端不提前截断审批响应）。
inline int64_t computeHookCurlMaxTimeSec(int64_t approvalTimeoutSec) noexcept {
    const int64_t clamped = std::clamp<int64_t>(approvalTimeoutSec, kMinApprovalTimeoutSec, kMaxApprovalTimeoutSec);
    return clamped + kHookCurlTimeoutBufferSec;
}

/// 生成与服务端审批等待窗口对齐的本地 HTTP Hook 命令（UTF-8）。
inline std::string buildHookCurlCommand(uint16_t port = 19876,
                                        int64_t approvalTimeoutSec = kDefaultApprovalTimeoutSec) {
    const int64_t maxTimeSec = computeHookCurlMaxTimeSec(approvalTimeoutSec);
    std::ostringstream oss;
    oss << "curl -sS --connect-timeout " << kHookCurlConnectTimeoutSec
        << " -m " << maxTimeSec
        << " -X POST -H \"Content-Type: application/json\" --data-binary @- http://127.0.0.1:"
        << port << "/hook";
    return oss.str();
}

enum class InstallStatus {
    Ok,
    RefusedNonRegularFile,
    RefusedReadError,
    RefusedFileTooLarge,
    RefusedInvalidJson,
    WriteFailed,
};

struct InstallOutcome {
    InstallStatus status = InstallStatus::Ok;
    bool createdNew = false;
    bool upgradedExisting = false;
    std::string errorMessage;

    bool ok() const noexcept { return status == InstallStatus::Ok; }
};

namespace detail {

struct JsonNode {
    enum class Kind {
        Null,
        Bool,
        Number,
        String,
        Array,
        Object,
    };

    Kind kind = Kind::Null;
    bool boolVal = false;
    std::string rawNumber;
    std::string strVal;
    std::vector<JsonNode> arrayVal;
    std::vector<std::pair<std::string, JsonNode>> objectVal;

    static JsonNode makeString(std::string s) {
        JsonNode n;
        n.kind = Kind::String;
        n.strVal = std::move(s);
        return n;
    }

    static JsonNode makeArray() {
        JsonNode n;
        n.kind = Kind::Array;
        return n;
    }

    static JsonNode makeObject() {
        JsonNode n;
        n.kind = Kind::Object;
        return n;
    }

    JsonNode* findField(std::string_view key) {
        if (kind != Kind::Object) return nullptr;
        for (auto& kv : objectVal) {
            if (kv.first == key) return &kv.second;
        }
        return nullptr;
    }

    void setField(std::string key, JsonNode val) {
        if (kind != Kind::Object) {
            kind = Kind::Object;
            objectVal.clear();
        }
        for (auto& kv : objectVal) {
            if (kv.first == key) {
                kv.second = std::move(val);
                return;
            }
        }
        objectVal.emplace_back(std::move(key), std::move(val));
    }
};

class StrictJsonParser {
public:
    explicit StrictJsonParser(std::string_view input) : src_(input) {}

    bool parseRootObject(JsonNode& out) {
        // 明确拒绝 UTF-8 BOM（EF BB BF），避免静默修改原文件编码或误解析
        if (src_.size() >= 3 &&
            static_cast<unsigned char>(src_[0]) == 0xEFu &&
            static_cast<unsigned char>(src_[1]) == 0xBBu &&
            static_cast<unsigned char>(src_[2]) == 0xBFu) {
            return false;
        }
        skipWs();
        if (pos_ >= src_.size() || src_[pos_] != '{') {
            return false;
        }
        if (!parseObject(out, 0)) {
            return false;
        }
        skipWs();
        return pos_ == src_.size();
    }

private:
    std::string_view src_;
    size_t pos_ = 0;

    void skipWs() {
        while (pos_ < src_.size()) {
            const char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++pos_;
            } else {
                break;
            }
        }
    }

    bool parseValue(JsonNode& out, int depth) {
        if (depth > kMaxJsonNestingDepth) return false;
        skipWs();
        if (pos_ >= src_.size()) return false;
        const char c = src_[pos_];
        if (c == '{') return parseObject(out, depth + 1);
        if (c == '[') return parseArray(out, depth + 1);
        if (c == '"') {
            std::string s;
            if (!parseString(s)) return false;
            out = JsonNode::makeString(std::move(s));
            return true;
        }
        if (c == 't') {
            if (src_.substr(pos_, 4) != "true") return false;
            pos_ += 4;
            out = JsonNode{};
            out.kind = JsonNode::Kind::Bool;
            out.boolVal = true;
            return true;
        }
        if (c == 'f') {
            if (src_.substr(pos_, 5) != "false") return false;
            pos_ += 5;
            out = JsonNode{};
            out.kind = JsonNode::Kind::Bool;
            out.boolVal = false;
            return true;
        }
        if (c == 'n') {
            if (src_.substr(pos_, 4) != "null") return false;
            pos_ += 4;
            out = JsonNode{};
            out.kind = JsonNode::Kind::Null;
            return true;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            return parseNumber(out);
        }
        return false;
    }

    bool parseObject(JsonNode& out, int depth) {
        if (depth > kMaxJsonNestingDepth) return false;
        if (pos_ >= src_.size() || src_[pos_] != '{') return false;
        ++pos_;
        out = JsonNode::makeObject();
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            ++pos_;
            return true;
        }
        while (pos_ < src_.size()) {
            skipWs();
            if (pos_ >= src_.size() || src_[pos_] != '"') return false;
            std::string key;
            if (!parseString(key)) return false;
            skipWs();
            if (pos_ >= src_.size() || src_[pos_] != ':') return false;
            ++pos_;
            JsonNode val;
            if (!parseValue(val, depth + 1)) return false;
            out.setField(std::move(key), std::move(val));
            skipWs();
            if (pos_ >= src_.size()) return false;
            if (src_[pos_] == ',') {
                ++pos_;
                skipWs();
                // 严格 RFC 8259：拒绝尾逗号
                if (pos_ >= src_.size() || src_[pos_] == '}') return false;
                continue;
            }
            if (src_[pos_] == '}') {
                ++pos_;
                return true;
            }
            return false;
        }
        return false;
    }

    bool parseArray(JsonNode& out, int depth) {
        if (depth > kMaxJsonNestingDepth) return false;
        if (pos_ >= src_.size() || src_[pos_] != '[') return false;
        ++pos_;
        out = JsonNode::makeArray();
        skipWs();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            ++pos_;
            return true;
        }
        while (pos_ < src_.size()) {
            JsonNode elem;
            if (!parseValue(elem, depth + 1)) return false;
            out.arrayVal.push_back(std::move(elem));
            skipWs();
            if (pos_ >= src_.size()) return false;
            if (src_[pos_] == ',') {
                ++pos_;
                skipWs();
                // 严格 RFC 8259：拒绝尾逗号
                if (pos_ >= src_.size() || src_[pos_] == ']') return false;
                continue;
            }
            if (src_[pos_] == ']') {
                ++pos_;
                return true;
            }
            return false;
        }
        return false;
    }

    static bool parseHex4(std::string_view sv, uint32_t& code) {
        if (sv.size() != 4) return false;
        uint32_t v = 0;
        for (char ch : sv) {
            v <<= 4u;
            if (ch >= '0' && ch <= '9') v |= static_cast<uint32_t>(ch - '0');
            else if (ch >= 'a' && ch <= 'f') v |= static_cast<uint32_t>(ch - 'a' + 10);
            else if (ch >= 'A' && ch <= 'F') v |= static_cast<uint32_t>(ch - 'A' + 10);
            else return false;
        }
        code = v;
        return true;
    }

    static void appendUtf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7Fu) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FFu) {
            out.push_back(static_cast<char>(0xC0u | ((cp >> 6u) & 0x1Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            out.push_back(static_cast<char>(0xE0u | ((cp >> 12u) & 0x0Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xF0u | ((cp >> 18u) & 0x07u)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12u) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }

    bool parseString(std::string& out) {
        if (pos_ >= src_.size() || src_[pos_] != '"') return false;
        ++pos_;
        out.clear();
        while (pos_ < src_.size()) {
            const unsigned char c = static_cast<unsigned char>(src_[pos_++]);
            if (c == '"') return true;
            if (c < 0x20u) return false;
            if (c != '\\') {
                out.push_back(static_cast<char>(c));
                continue;
            }
            if (pos_ >= src_.size()) return false;
            const char esc = src_[pos_++];
            switch (esc) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                if (pos_ + 4 > src_.size()) return false;
                uint32_t u1 = 0;
                if (!parseHex4(src_.substr(pos_, 4), u1)) return false;
                pos_ += 4;
                if (u1 >= 0xD800u && u1 <= 0xDBFFu) {
                    if (pos_ + 6 > src_.size() || src_[pos_] != '\\' || src_[pos_ + 1] != 'u') return false;
                    uint32_t u2 = 0;
                    if (!parseHex4(src_.substr(pos_ + 2, 4), u2)) return false;
                    if (u2 < 0xDC00u || u2 > 0xDFFFu) return false;
                    pos_ += 6;
                    const uint32_t cp = 0x10000u + (((u1 - 0xD800u) << 10u) | (u2 - 0xDC00u));
                    appendUtf8(out, cp);
                } else if (u1 >= 0xDC00u && u1 <= 0xDFFFu) {
                    return false;
                } else {
                    appendUtf8(out, u1);
                }
                break;
            }
            default:
                return false;
            }
        }
        return false;
    }

    bool parseNumber(JsonNode& out) {
        const size_t start = pos_;
        if (pos_ < src_.size() && src_[pos_] == '-') ++pos_;
        if (pos_ >= src_.size()) return false;
        if (src_[pos_] == '0') {
            ++pos_;
        } else if (src_[pos_] >= '1' && src_[pos_] <= '9') {
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        } else {
            return false;
        }
        if (pos_ < src_.size() && src_[pos_] == '.') {
            ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') return false;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        if (pos_ < src_.size() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < src_.size() && (src_[pos_] == '+' || src_[pos_] == '-')) ++pos_;
            if (pos_ >= src_.size() || src_[pos_] < '0' || src_[pos_] > '9') return false;
            while (pos_ < src_.size() && src_[pos_] >= '0' && src_[pos_] <= '9') ++pos_;
        }
        out = JsonNode{};
        out.kind = JsonNode::Kind::Number;
        out.rawNumber = std::string(src_.substr(start, pos_ - start));
        return true;
    }
};

inline void serializeNode(const JsonNode& node, std::string& out) {
    switch (node.kind) {
    case JsonNode::Kind::Null:
        out.append("null");
        break;
    case JsonNode::Kind::Bool:
        out.append(node.boolVal ? "true" : "false");
        break;
    case JsonNode::Kind::Number:
        out.append(node.rawNumber);
        break;
    case JsonNode::Kind::String:
        json_util::appendJsonQuoted(out, node.strVal);
        break;
    case JsonNode::Kind::Array:
        out.push_back('[');
        for (size_t i = 0; i < node.arrayVal.size(); ++i) {
            if (i > 0) out.push_back(',');
            serializeNode(node.arrayVal[i], out);
        }
        out.push_back(']');
        break;
    case JsonNode::Kind::Object:
        out.push_back('{');
        for (size_t i = 0; i < node.objectVal.size(); ++i) {
            if (i > 0) out.push_back(',');
            json_util::appendJsonQuoted(out, node.objectVal[i].first);
            out.push_back(':');
            serializeNode(node.objectVal[i].second, out);
        }
        out.push_back('}');
        break;
    }
}

inline bool nodeContainsHookUrl(const JsonNode& node, std::string_view marker) {
    if (node.kind == JsonNode::Kind::String) {
        return node.strVal.find(marker) != std::string::npos;
    }
    if (node.kind == JsonNode::Kind::Array) {
        for (const auto& elem : node.arrayVal) {
            if (nodeContainsHookUrl(elem, marker)) return true;
        }
    } else if (node.kind == JsonNode::Kind::Object) {
        for (const auto& kv : node.objectVal) {
            if (nodeContainsHookUrl(kv.second, marker)) return true;
        }
    }
    return false;
}

inline bool upgradeLegacyHookCommandInNode(JsonNode& node,
                                           std::string_view marker,
                                           std::string_view newCmd) {
    bool upgraded = false;
    if (node.kind == JsonNode::Kind::Object) {
        if (auto* cmdField = node.findField("command");
            cmdField && cmdField->kind == JsonNode::Kind::String &&
            cmdField->strVal.find(marker) != std::string::npos &&
            cmdField->strVal != newCmd) {
            cmdField->strVal = std::string(newCmd);
            upgraded = true;
        }
        for (auto& kv : node.objectVal) {
            if (upgradeLegacyHookCommandInNode(kv.second, marker, newCmd)) {
                upgraded = true;
            }
        }
    } else if (node.kind == JsonNode::Kind::Array) {
        for (auto& elem : node.arrayVal) {
            if (upgradeLegacyHookCommandInNode(elem, marker, newCmd)) {
                upgraded = true;
            }
        }
    }
    return upgraded;
}

inline std::filesystem::path makeUniqueTempPath(const std::filesystem::path& targetPath) {
    static std::atomic<uint64_t> counter{0};
    const auto tick = static_cast<uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
    const uint64_t seq = ++counter;
    const std::string suffix = ".dotisle-tmp-" + std::to_string(tick) + "-" + std::to_string(seq);
    auto tmp = targetPath;
    tmp += suffix;
    return tmp;
}

inline bool writeBytesAtomically(const std::filesystem::path& targetPath,
                                 const std::string& bytes,
                                 std::string* errorOut) {
    std::error_code ec;
    if (targetPath.has_parent_path()) {
        std::filesystem::create_directories(targetPath.parent_path(), ec);
        if (ec) {
            if (errorOut) *errorOut = "无法创建 Hook 配置目录";
            return false;
        }
    }
    const auto tempPath = makeUniqueTempPath(targetPath);

#ifdef _WIN32
    HANDLE hFile = CreateFileW(
        tempPath.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        if (errorOut) *errorOut = "无法创建临时 Hook 配置文件";
        return false;
    }
    DWORD written = 0;
    const BOOL writeOk = bytes.empty()
        ? TRUE
        : WriteFile(hFile, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
    const BOOL flushOk = (writeOk && written == bytes.size()) ? FlushFileBuffers(hFile) : FALSE;
    CloseHandle(hFile);
    if (!writeOk || written != bytes.size() || !flushOk) {
        DeleteFileW(tempPath.c_str());
        if (errorOut) *errorOut = "写入临时 Hook 配置文件失败";
        return false;
    }
    if (!MoveFileExW(tempPath.c_str(), targetPath.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tempPath.c_str());
        if (errorOut) *errorOut = "原子替换 Hook 配置文件失败，原文件已保留";
        return false;
    }
    return true;
#else
    {
        std::ofstream out(tempPath, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (errorOut) *errorOut = "无法创建临时 Hook 配置文件";
            return false;
        }
        if (!bytes.empty()) {
            out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        }
        out.flush();
        if (!out) {
            out.close();
            std::filesystem::remove(tempPath, ec);
            if (errorOut) *errorOut = "写入临时 Hook 配置文件失败";
            return false;
        }
    }
    std::filesystem::rename(tempPath, targetPath, ec);
    if (ec) {
        std::filesystem::remove(tempPath, ec);
        if (errorOut) *errorOut = "原子替换 Hook 配置文件失败，原文件已保留";
        return false;
    }
    return true;
#endif
}

} // namespace detail

/// 严格、幂等、原子地向指定配置文件安装 DotIsle Agent Hook。
/// - 原文件存在但无法读取、不是普通文件、超大、含 UTF-8 BOM / JSONC 注释 / 格式损坏 / 非 Object 根节点时，
///   严禁回退为空对象 `{}` 覆写，必须直接失败拒写并逐字节保留原文件。
/// - 原文件存在且合法时，完整保留原有其他字段与其他 Hook，合并目标事件并自动升级旧版 `-m 5` 命令。
/// - 写入采用同目录唯一临时文件原子替换，避免半写损坏。
inline InstallOutcome installHookConfigFileAtomic(const std::filesystem::path& targetPath,
                                                  const std::vector<std::string>& events,
                                                  std::string_view hookCmd,
                                                  std::string_view endpointMarker = "127.0.0.1:19876/hook") {
    InstallOutcome outcome{};
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(targetPath, ec);
    if (ec && ec != std::errc::no_such_file_or_directory) {
        outcome.status = InstallStatus::RefusedReadError;
        outcome.errorMessage = "无法探测目标配置文件状态，原文件已保留";
        return outcome;
    }

    detail::JsonNode root = detail::JsonNode::makeObject();
    if (std::filesystem::exists(st)) {
        if (!std::filesystem::is_regular_file(st)) {
            outcome.status = InstallStatus::RefusedNonRegularFile;
            outcome.errorMessage = "目标路径不是普通文件，已拒绝覆写";
            return outcome;
        }
        const auto fileSize = std::filesystem::file_size(targetPath, ec);
        if (ec) {
            outcome.status = InstallStatus::RefusedReadError;
            outcome.errorMessage = "无法读取目标配置文件大小，原文件已保留";
            return outcome;
        }
        if (fileSize > kMaxHookConfigBytes) {
            outcome.status = InstallStatus::RefusedFileTooLarge;
            outcome.errorMessage = "目标配置文件超过 8MB 上限，已拒绝覆写";
            return outcome;
        }
        std::ifstream in(targetPath, std::ios::binary);
        if (!in.is_open()) {
            outcome.status = InstallStatus::RefusedReadError;
            outcome.errorMessage = "无法打开目标配置文件（可能正在并发读写），原文件已保留";
            return outcome;
        }
        std::string raw(static_cast<size_t>(fileSize), '\0');
        if (fileSize > 0) {
            in.read(raw.data(), static_cast<std::streamsize>(fileSize));
            if (in.bad() || static_cast<uintmax_t>(in.gcount()) != fileSize) {
                outcome.status = InstallStatus::RefusedReadError;
                outcome.errorMessage = "读取目标配置文件不完整，原文件已保留";
                return outcome;
            }
        }
        detail::StrictJsonParser parser(raw);
        if (!parser.parseRootObject(root)) {
            outcome.status = InstallStatus::RefusedInvalidJson;
            outcome.errorMessage = "原配置文件解析失败（可能含 JSONC 注释、UTF-8 BOM 或格式损坏），已拒绝覆写并保留原文件";
            return outcome;
        }
    } else {
        outcome.createdNew = true;
    }

    detail::JsonNode hooksObj = detail::JsonNode::makeObject();
    if (auto* existingHooks = root.findField("hooks")) {
        if (existingHooks->kind != detail::JsonNode::Kind::Object) {
            outcome.status = InstallStatus::RefusedInvalidJson;
            outcome.errorMessage = "原配置文件中的 hooks 字段不是 JSON 对象，已拒绝覆写并保留原文件";
            return outcome;
        }
        hooksObj = std::move(*existingHooks);
    }

    for (const auto& evName : events) {
        detail::JsonNode evArr = detail::JsonNode::makeArray();
        if (auto* existingEv = hooksObj.findField(evName)) {
            if (existingEv->kind != detail::JsonNode::Kind::Array) {
                outcome.status = InstallStatus::RefusedInvalidJson;
                outcome.errorMessage = "原配置文件中的 hooks 事件字段不是 JSON 数组，已拒绝覆写并保留原文件";
                return outcome;
            }
            evArr = std::move(*existingEv);
        }

        bool already = false;
        for (auto& item : evArr.arrayVal) {
            if (detail::nodeContainsHookUrl(item, endpointMarker)) {
                already = true;
                if (detail::upgradeLegacyHookCommandInNode(item, endpointMarker, hookCmd)) {
                    outcome.upgradedExisting = true;
                }
            }
        }

        if (!already) {
            detail::JsonNode hItem = detail::JsonNode::makeObject();
            hItem.setField("type", detail::JsonNode::makeString("command"));
            hItem.setField("command", detail::JsonNode::makeString(std::string(hookCmd)));

            detail::JsonNode innerHooks = detail::JsonNode::makeArray();
            innerHooks.arrayVal.push_back(std::move(hItem));

            detail::JsonNode entry = detail::JsonNode::makeObject();
            entry.setField("matcher", detail::JsonNode::makeString("*"));
            entry.setField("hooks", std::move(innerHooks));

            evArr.arrayVal.push_back(std::move(entry));
        }

        hooksObj.setField(evName, std::move(evArr));
    }

    root.setField("hooks", std::move(hooksObj));

    std::string serialized;
    serialized.reserve(512);
    detail::serializeNode(root, serialized);

    std::string writeErr;
    if (!detail::writeBytesAtomically(targetPath, serialized, &writeErr)) {
        outcome.status = InstallStatus::WriteFailed;
        outcome.errorMessage = std::move(writeErr);
        return outcome;
    }
    outcome.status = InstallStatus::Ok;
    return outcome;
}

} // namespace island::ai_hook_installer
