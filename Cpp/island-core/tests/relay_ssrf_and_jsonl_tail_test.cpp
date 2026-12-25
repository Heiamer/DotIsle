#include "ai_quota_catalog.h"
#include "ai_relay_security.h"
#include "ai_session.h"
#include "ai_session_jsonl_tail.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "CHECK FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (0)

namespace {

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& tag) {
        static std::atomic<int> seq{0};
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() /
               ("dotisle_w6t3_" + tag + "_" + std::to_string(stamp) + "_" + std::to_string(++seq));
        std::error_code ec;
        fs::remove_all(path, ec);
        fs::create_directories(path, ec);
        CHECK(!ec);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void writeFile(const fs::path& p, const std::string& content) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    CHECK(static_cast<bool>(f));
    f.write(content.data(), static_cast<std::streamsize>(content.size()));
    f.flush();
    CHECK(static_cast<bool>(f));
}

void appendFile(const fs::path& p, const std::string& content) {
    std::ofstream f(p, std::ios::binary | std::ios::app);
    CHECK(static_cast<bool>(f));
    f.write(content.data(), static_cast<std::streamsize>(content.size()));
    f.flush();
    CHECK(static_cast<bool>(f));
}

// ==================== Part A: AI Relay SSRF & Plaintext Token Security ====================

void testRelayUrlAllowedCases() {
    using namespace island::ai_quota;

    const auto r1 = validateRelayUrl(L"https://relay.example.com");
    CHECK(r1.ok);
    CHECK(r1.parsed.host == "relay.example.com");
    CHECK(r1.parsed.port == 443);
    CHECK(r1.parsed.normalizedBase == "https://relay.example.com");

    const auto r2 = validateRelayUrl(L"https://RELAY.Example.COM/v1/");
    CHECK(r2.ok);
    CHECK(r2.parsed.host == "relay.example.com");
    CHECK(r2.parsed.normalizedBase == "https://relay.example.com");

    const auto r3 = validateRelayUrl(L"https://api.sub2api.net:8443/proxy/v1");
    CHECK(r3.ok);
    CHECK(r3.parsed.port == 8443);
    CHECK(r3.parsed.basePath == "/proxy");
    CHECK(r3.parsed.normalizedBase == "https://api.sub2api.net:8443/proxy");

    // 公网 IPv4 / IPv6 字面量允许
    const auto r4 = validateRelayUrl(L"https://8.8.8.8/v1");
    CHECK(r4.ok);
    CHECK(r4.parsed.isIpLiteral && !r4.parsed.isIpv6Literal);
    CHECK(r4.parsed.normalizedBase == "https://8.8.8.8");

    const auto r5 = validateRelayUrl(L"https://[2606:4700:4700::1111]:8443/api");
    CHECK(r5.ok);
    CHECK(r5.parsed.isIpLiteral && r5.parsed.isIpv6Literal);
    CHECK(r5.parsed.normalizedBase == "https://[2606:4700:4700::1111]:8443/api");

    // 边界公网 IPv4（RFC1918 172.16-31 之外）
    CHECK(validateRelayUrl(L"https://172.15.255.254").ok);
    CHECK(validateRelayUrl(L"https://172.32.0.1").ok);
    CHECK(validateRelayUrl(L"https://1.1.1.1").ok);
}

void testRelayUrlRejectsSchemeAndSsrf() {
    using namespace island::ai_quota;

    const wchar_t* blockedUrls[] = {
        // 1. 协议与格式拦截（拒绝 http:// 明文传输 Bearer Token）
        L"",
        L"relay.example.com",
        L"http://relay.example.com",
        L"HTTP://relay.example.com/v1",
        L"http://8.8.8.8",
        L"ftp://relay.example.com",
        L"file:///etc/passwd",
        L"ws://relay.example.com",
        L"javascript:alert(1)",

        // 2. Loopback / 本机保留域名
        L"https://127.0.0.1",
        L"https://127.0.0.1:8443/v1",
        L"https://127.255.255.254",
        L"https://localhost",
        L"https://localhost:8443",
        L"https://LOCALHOST.",
        L"https://sub.localhost",
        L"https://ip6-localhost",
        L"https://ip6-loopback",
        L"https://broadcasthost",
        L"https://[::1]",
        L"https://[::1]:8443",

        // 3. 私有内网 / CGNAT / 内网保留后缀 / 无后缀主机名
        L"https://10.0.0.1",
        L"https://10.255.255.254",
        L"https://172.16.0.1",
        L"https://172.31.255.254",
        L"https://192.168.0.1",
        L"https://192.168.1.100:8443",
        L"https://100.64.0.1",
        L"https://100.127.255.254",
        L"https://[fc00::1]",
        L"https://[fd12:3456:789a::1]",
        L"https://[fec0::1]",
        L"https://printer.local",
        L"https://api.internal",
        L"https://router.home.arpa",
        L"https://box.localdomain",
        L"https://intranet",

        // 4. 链路本地与云元数据
        L"https://169.254.169.254",
        L"https://169.254.169.254/latest/meta-data",
        L"https://[fe80::1]",
        L"https://[fe80::1%eth0]",
        L"https://metadata.google.internal",
        L"https://metadata.goog",

        // 5. 未指定地址 / 组播 / 保留 / 文档段
        L"https://0.0.0.0",
        L"https://0.1.2.3",
        L"https://[::]",
        L"https://224.0.0.1",
        L"https://240.0.0.1",
        L"https://255.255.255.255",
        L"https://192.0.2.1",
        L"https://198.18.0.1",
        L"https://[ff02::1]",
        L"https://[2001:db8::1]",

        // 6. IPv4-mapped / IPv4-compatible / NAT64 / 6to4 / Teredo IPv6 绕过
        L"https://[::ffff:127.0.0.1]",
        L"https://[::ffff:7f00:1]",
        L"https://[::ffff:169.254.169.254]",
        L"https://[::ffff:a9fe:a9fe]",
        L"https://[::ffff:10.0.0.1]",
        L"https://[::ffff:192.168.1.1]",
        L"https://[0:0:0:0:0:ffff:127.0.0.1]",
        L"https://[::127.0.0.1]",
        L"https://[64:ff9b::10.0.0.1]",
        L"https://[2002:7f00:0001::1]",
        L"https://[2001:0000:4136:e378:8000:63bf:3fff:fdd2]",

        // 7. 十进制 / 八进制 / 十六进制 / 缩写数值 IP 绕过
        L"https://2130706433",
        L"https://2852039166",
        L"https://0",
        L"https://0x7f000001",
        L"https://0xa9fea9fe",
        L"https://0x0",
        L"https://0177.0.0.1",
        L"https://0177.0000.0000.0001",
        L"https://017700000001",
        L"https://0x7f.0.0.1",
        L"https://012.0.0.1",
        L"https://0251.0376.0251.0376",
        L"https://127.1",
        L"https://127.0.1",
        L"https://10.1",
        L"https://169.254.43518",

        // 8. Userinfo / Query / Fragment / 路径穿越 / 注入 / 控制字符
        L"https://user:pass@relay.example.com",
        L"https://relay.example.com@127.0.0.1",
        L"https://relay.example.com?token=leak",
        L"https://relay.example.com/v1?x=1",
        L"https://relay.example.com#frag",
        L"https://relay.example.com/../admin",
        L"https://relay.example.com/v1/../../etc",
        L"https://relay.example.com/./v1",
        L"https://relay.example.com/v1/%2e%2e/admin",
        L"https://relay.example.com/%2f127.0.0.1",
        L"https://relay.example.com\\@127.0.0.1",
        L"https://relay.example.com/a//b",
        L"https://relay.example.com:0",
        L"https://relay.example.com:70000",
        L"https://relay.example.com:0443",
        L"https://relay.example.com\r\nX-Injected: 1",
        L"https://relay.example.com ",
    };

    for (const wchar_t* u : blockedUrls) {
        const auto res = validateRelayUrl(u);
        if (res.ok) {
            std::fprintf(stderr, "Expected URL to be rejected, but passed: %ls\n", u);
            std::exit(1);
        }
        CHECK(!res.error.empty());
    }
}

void testResolvedDnsAndPlaintextCredentialPolicy() {
    using namespace island::ai_quota;

    // DNS 解析结果集合校验（防止 DNS Rebinding / 双栈混入内网 IP）
    CHECK(!areAllResolvedIpsPublic({}));
    CHECK(areAllResolvedIpsPublic({"8.8.8.8", "1.1.1.1"}));
    CHECK(areAllResolvedIpsPublic({"2606:4700:4700::1111"}));
    CHECK(!areAllResolvedIpsPublic({"8.8.8.8", "127.0.0.1"}));
    CHECK(!areAllResolvedIpsPublic({"8.8.8.8", "10.0.0.5"}));
    CHECK(!areAllResolvedIpsPublic({"8.8.8.8", "169.254.169.254"}));
    CHECK(!areAllResolvedIpsPublic({"::ffff:127.0.0.1"}));
    CHECK(!areAllResolvedIpsPublic({"fe80::1%eth0"}));
    CHECK(!areAllResolvedIpsPublic({"not-an-ip"}));

    // 明文凭据键名审计
    for (const wchar_t* k : {L"token", L"Token", L"apiKey", L"api_key", L"secret", L"Bearer", L"authorization", L"password", L"accessKey", L"cookie", L"credentials"}) {
        CHECK(isForbiddenPlaintextCredentialKey(k));
    }
    for (const wchar_t* k : {L"id", L"provider", L"site", L"name", L"agent"}) {
        CHECK(!isForbiddenPlaintextCredentialKey(k));
    }

    // 旧明文配置迁移/拒绝策略（绝不静默回退明文）
    CHECK(decideLegacyPlaintextCredentialAction(true, false, true, true).action == LegacyCredentialAction::UseDpapiOnly);
    CHECK(decideLegacyPlaintextCredentialAction(true, true, false, false).action == LegacyCredentialAction::UseDpapiOnly);
    CHECK(decideLegacyPlaintextCredentialAction(false, false, true, true).action == LegacyCredentialAction::MissingCredential);
    CHECK(decideLegacyPlaintextCredentialAction(false, true, true, true).action == LegacyCredentialAction::MigrateToDpapi);
    CHECK(decideLegacyPlaintextCredentialAction(false, true, false, true).action == LegacyCredentialAction::RejectUnsafePlaintext);
    CHECK(decideLegacyPlaintextCredentialAction(false, true, true, false).action == LegacyCredentialAction::RejectUnsafePlaintext);
}

// ==================== Part B: AI Session JSONL Incremental Tail Parsing ====================

struct SimpleParsedLine {
    int64_t timestampSec = 0;
    std::string status;
    std::string tool;
    std::string sessionId;
    std::string project;
    bool operator==(const SimpleParsedLine&) const = default;
};

void testJsonlIncrementalCursorHalfLineTruncationRotationAndDirtyEnv() {
    using namespace island::ai_session;

    TempDir tmp("jsonl_cursor");
    const fs::path logFile = tmp.path / "session.jsonl";

    auto consumer = [](std::string_view line,
                       std::string& inheritedSid,
                       std::string& inheritedProj,
                       std::optional<SimpleParsedLine>& latest) {
        // 极简 JSON 键值提取，聚焦验证游标切片/半行/截断/轮转语义
        if (line.empty() || line.front() != '{' || line.back() != '}') return;
        auto findStr = [&](std::string_view key) -> std::string {
            std::string pat = "\"" + std::string(key) + "\":\"";
            auto pos = line.find(pat);
            if (pos == std::string_view::npos) return {};
            pos += pat.size();
            auto end = line.find('"', pos);
            if (end == std::string_view::npos) return {};
            return std::string(line.substr(pos, end - pos));
        };
        if (auto sid = findStr("sessionId"); !sid.empty()) inheritedSid = sid;
        if (auto proj = findStr("project"); !proj.empty()) inheritedProj = proj;
        auto tsStr = findStr("timestamp");
        auto ts = parseStrictTimestampSec(tsStr);
        auto st = findStr("status");
        if (!ts || st.empty()) return;
        SimpleParsedLine rec{*ts, st, findStr("tool"), inheritedSid, inheritedProj};
        if (!latest || rec.timestampSec >= latest->timestampSec) {
            latest = std::move(rec);
        }
    };

    JsonlTailCursor<SimpleParsedLine> cursor{};

    // 1. 空文件 -> nullopt
    writeFile(logFile, "");
    CHECK(!updateJsonlTailCursor(logFile, cursor, consumer).has_value());
    CHECK(cursor.fullResetCount == 1);

    // 2. 写入首行（含换行）+ 损坏行
    const std::string line1 =
        R"({"sessionId":"s-inc","project":"DotIsle","timestamp":"2026-12-20T19:20:00Z","status":"thinking","tool":""})" "\n";
    const std::string corruptLine = "{broken json without close\n";
    writeFile(logFile, line1 + corruptLine);
    auto r1 = updateJsonlTailCursor(logFile, cursor, consumer);
    CHECK(r1.has_value());
    CHECK(r1->status == "thinking");
    CHECK(r1->sessionId == "s-inc");
    CHECK(r1->project == "DotIsle");
    CHECK(cursor.committedOffset == line1.size() + corruptLine.size());

    // 3. 文件未变更再次读取 -> 命中 O(1) 缓存，0 字节读取
    auto r1Cached = updateJsonlTailCursor(logFile, cursor, consumer);
    CHECK(r1Cached == r1);
    CHECK(cursor.cacheHitCount == 1);
    CHECK(cursor.lastBytesRead == 0);

    // 4. 半行写入（无换行且 JSON 不完整）：保留上次状态，committedOffset 停在行首
    const std::string halfA = R"({"timestamp":"2026-12-20T19:21:00Z","status":"tool_)";
    const std::string halfB = R"(use","tool":"Bash"})" "\n";
    const uint64_t offsetBeforeHalf = cursor.committedOffset;
    const uint64_t incBeforeHalf = cursor.incrementalReadCount;
    appendFile(logFile, halfA);
    auto rHalf = updateJsonlTailCursor(logFile, cursor, consumer);
    CHECK(rHalf.has_value());
    CHECK(rHalf->status == "thinking"); // 绝不破坏之前状态
    CHECK(cursor.committedOffset == offsetBeforeHalf); // 回退在行首
    CHECK(cursor.incrementalReadCount == incBeforeHalf + 1);
    CHECK(cursor.lastBytesRead == halfA.size());

    // 5. 补齐半行后再次轮询：从行首读取完整行并推进 committedOffset，继承 sessionId/project
    appendFile(logFile, halfB);
    auto rFull = updateJsonlTailCursor(logFile, cursor, consumer);
    CHECK(rFull.has_value());
    CHECK(rFull->status == "tool_use");
    CHECK(rFull->tool == "Bash");
    CHECK(rFull->sessionId == "s-inc");
    CHECK(rFull->project == "DotIsle");
    CHECK(cursor.committedOffset == offsetBeforeHalf + halfA.size() + halfB.size());
    CHECK(cursor.incrementalReadCount == incBeforeHalf + 2);
    CHECK(cursor.lastBytesRead == halfA.size() + halfB.size());

    // 6. 单行无尾随 '\n' 但 JSON 完整：立即生效且不污染 committedOffset；后续追加 '\n' 正常提交
    const std::string noNlLine = R"({"timestamp":"2026-12-20T19:22:00Z","status":"waiting_approval","tool":"Edit"})";
    const uint64_t offsetBeforeNoNl = cursor.committedOffset;
    appendFile(logFile, noNlLine);
    auto rNoNl = updateJsonlTailCursor(logFile, cursor, consumer);
    CHECK(rNoNl.has_value());
    CHECK(rNoNl->status == "waiting_approval");
    CHECK(cursor.committedOffset == offsetBeforeNoNl);
    appendFile(logFile, "\n");
    auto rCommitted = updateJsonlTailCursor(logFile, cursor, consumer);
    CHECK(rCommitted.has_value());
    CHECK(rCommitted->status == "waiting_approval");
    CHECK(cursor.committedOffset == offsetBeforeNoNl + noNlLine.size() + 1);

    // 7. 文件截断（file size < offset）：自动重置状态重读
    const uint64_t resetsBeforeTrunc = cursor.fullResetCount;
    const std::string truncContent =
        R"({"sessionId":"s-trunc","project":"NewProj","timestamp":"2026-12-20T19:25:00Z","status":"running"})" "\n";
    writeFile(logFile, truncContent);
    auto rTrunc = updateJsonlTailCursor(logFile, cursor, consumer);
    CHECK(rTrunc.has_value());
    CHECK(rTrunc->sessionId == "s-trunc");
    CHECK(rTrunc->project == "NewProj");
    CHECK(rTrunc->status == "running");
    CHECK(cursor.fullResetCount == resetsBeforeTrunc + 1);

    // 8. 文件轮转（旧文件改名保留 inode/fileIndex，同路径创建更大的新文件）：
    //    即使 newSize > oldSize，也能通过 FileIdentity 变化检测轮转并重置状态！
    const uint64_t resetsBeforeRotate = cursor.fullResetCount;
    const fs::path rotatedBackup = tmp.path / "session.jsonl.1";
    fs::rename(logFile, rotatedBackup);
    const std::string rotatedNewContent =
        R"({"sessionId":"s-rotated","project":"RotatedProj","timestamp":"2026-12-20T19:26:00Z","status":"compacting","tool":"Compact"})" "\n"
        R"({"sessionId":"s-rotated","project":"RotatedProj","timestamp":"2026-12-20T19:27:00Z","status":"running","tool":"Read"})" "\n";
    CHECK(rotatedNewContent.size() > truncContent.size());
    writeFile(logFile, rotatedNewContent);
    auto rRotated = updateJsonlTailCursor(logFile, cursor, consumer);
    CHECK(rRotated.has_value());
    CHECK(rRotated->sessionId == "s-rotated");
    CHECK(rRotated->project == "RotatedProj");
    CHECK(rRotated->status == "running");
    CHECK(rRotated->tool == "Read");
    CHECK(cursor.fullResetCount == resetsBeforeRotate + 1);
}

void testAiSessionTrackerParityAnd2MBMicrobenchmark() {
    using namespace island::ai_session;

    TempDir tmp("bench_2mb");
    constexpr int64_t kBaseNow = 1797795000LL; // 2026-12-20T19:30:00Z

    SearchPaths sp;
    sp.claudeRoot = tmp.path / ".claude";
    sp.codexRoot = tmp.path / ".codex";
    sp.geminiRoot = tmp.path / ".gemini";
    sp.dataDir = tmp.path / "Data";

    // 在真实脏环境里同时放置陈旧无时间戳日志、空文件、损坏日志
    writeFile(sp.claudeRoot / "projects" / "dirty" / "no_ts.jsonl",
              R"({"sessionId":"dirty1","status":"running","cwd":"/work/dirty"})" "\n");
    writeFile(sp.codexRoot / "sessions" / "2022" / "rollout-empty.jsonl", "");
    writeFile(sp.geminiRoot / "tmp" / "bad" / "corrupt.json", "{not valid json");

    // 构造 2MB 活跃 Claude JSONL 会话日志
    const fs::path bigLog = sp.claudeRoot / "projects" / "perf" / "big_session.jsonl";
    {
        std::string payload;
        payload.reserve(2100 * 1024);
        payload += R"({"sessionId":"perf-2mb","cwd":"C:/repo/DotIsle","timestamp":"2026-12-20T19:20:00Z","status":"thinking"})" "\n";
        const std::string pad(120, 'x');
        for (int i = 0; payload.size() < 2000 * 1024; ++i) {
            payload += R"({"timestamp":"2026-12-20T19:25:00Z","status":"tool_use","currentTool":"Read","note":")" +
                       pad + std::to_string(i) + "\"}\n";
        }
        writeFile(bigLog, payload);
    }
    const auto initialFileSize = fs::file_size(bigLog);
    CHECK(initialFileSize >= 2000 * 1024);

    auto makeTracker = [&]() {
        auto t = std::make_unique<AiSessionTracker>();
        Config cfg;
        cfg.enabled = true;
        t->setConfig(cfg);
        t->setSearchPaths(sp);
        t->setProcessProbe([]() {
            return std::vector<RunningProcess>{
                {9001, 100, "claude.exe", "claude", "DotIsle - Claude"},
                {9002, 100, "codex.exe", "codex", "DotIsle - Codex"},
                {9003, 100, "gemini.exe", "gemini", "DotIsle - Gemini"},
            };
        });
        return t;
    };

    // 1. 增量追踪器冷启动
    auto incTracker = makeTracker();
    CHECK(incTracker->poll(kBaseNow));
    CHECK(incTracker->sessions().size() == 1);
    CHECK(incTracker->sessions().front().id == "claude-perf-2mb");
    CHECK(incTracker->sessions().front().project == "DotIsle");
    CHECK(incTracker->sessions().front().status == SessionStatus::ToolUse);

    // 2. 基线对比：每次使用全新 AiSessionTracker 执行全量解析 2MB 文件（5 次取均值）
    double fullParseTotalMs = 0.0;
    constexpr int kFullIters = 5;
    for (int i = 0; i < kFullIters; ++i) {
        auto freshTracker = makeTracker();
        auto t0 = std::chrono::steady_clock::now();
        freshTracker->poll(kBaseNow);
        auto t1 = std::chrono::steady_clock::now();
        fullParseTotalMs += std::chrono::duration<double, std::milli>(t1 - t0).count();
        CHECK(freshTracker->sessions() == incTracker->sessions());
    }
    const double fullParseAvgMs = fullParseTotalMs / kFullIters;

    // 3. 增量追加 40 次（含半行写入、损坏行、状态切换），测量每次 poll 耗时并核验与全量解析一致
    constexpr int kIncIters = 40;
    double incTotalMs = 0.0;
    double incMaxMs = 0.0;
    for (int i = 0; i < kIncIters; ++i) {
        const int sec = 1 + i; // 19:26:01 .. 19:26:40
        char tsBuf[64]{};
        std::snprintf(tsBuf, sizeof(tsBuf), "2026-12-20T19:26:%02dZ", sec);
        const char* status = (i % 3 == 0) ? "thinking" : ((i % 3 == 1) ? "tool_use" : "running");
        const std::string line =
            std::string(R"({"timestamp":")") + tsBuf +
            R"(","status":")" + status +
            R"(","currentTool":"Tool)" + std::to_string(i) + "\"}\n";

        if (i == 10) {
            // 穿插半行写入 + 损坏行验证
            appendFile(bigLog, "{corrupt json line\n");
            appendFile(bigLog, line.substr(0, 20));
            incTracker->poll(kBaseNow + sec);
            appendFile(bigLog, line.substr(20));
        } else {
            appendFile(bigLog, line);
        }

        auto t0 = std::chrono::steady_clock::now();
        incTracker->poll(kBaseNow + sec);
        auto t1 = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
        incTotalMs += ms;
        if (ms > incMaxMs) incMaxMs = ms;

        CHECK(incTracker->sessions().size() == 1);
        CHECK(incTracker->sessions().front().currentTool == ("Tool" + std::to_string(i)));
        CHECK(incTracker->sessions().front().project == "DotIsle");
    }
    const double incAvgMs = incTotalMs / kIncIters;

    // 与全新全量解析追踪器比对最终解析结果 100% 一致
    auto verifyTracker = makeTracker();
    verifyTracker->poll(kBaseNow + kIncIters);
    CHECK(verifyTracker->sessions() == incTracker->sessions());

    // 4. 追加终态 completed 行 -> 增量 poll 立即清除会话（与全量解析一致）
    appendFile(bigLog, R"({"timestamp":"2026-12-20T19:29:59Z","status":"completed"})" "\n");
    CHECK(incTracker->poll(kBaseNow + kIncIters + 10));
    CHECK(incTracker->sessions().empty());
    auto verifyDone = makeTracker();
    verifyDone->poll(kBaseNow + kIncIters + 10);
    CHECK(verifyDone->sessions().empty());

    const double speedup = (incAvgMs > 0.0) ? (fullParseAvgMs / incAvgMs) : 0.0;
    std::printf(
        "[BENCH] 2MB JSONL (%zu bytes): full_parse_avg=%.3f ms | incremental_poll_avg=%.3f ms (max=%.3f ms) | speedup=%.1fx\n",
        static_cast<size_t>(initialFileSize), fullParseAvgMs, incAvgMs, incMaxMs, speedup);

    // 无论 Debug/ASan 还是 Release，增量解析必须显著快于全量解析
    CHECK(incAvgMs < fullParseAvgMs);
}

} // namespace

int main() {
    testRelayUrlAllowedCases();
    testRelayUrlRejectsSchemeAndSsrf();
    testResolvedDnsAndPlaintextCredentialPolicy();
    testJsonlIncrementalCursorHalfLineTruncationRotationAndDirtyEnv();
    testAiSessionTrackerParityAnd2MBMicrobenchmark();
    std::printf("relay_ssrf_and_jsonl_tail_test PASS\n");
    return 0;
}
