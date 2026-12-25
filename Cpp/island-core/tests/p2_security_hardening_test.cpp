#include "ai_quota_catalog.h"
#include "calendar_sync.h"
#include "local_ics_path_core.h"
#include "pipe_security_core.h"
#include "pipe_security_win32.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <aclapi.h>
#include <sddl.h>
#include <windows.h>
#endif

#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "CHECK FAILED at %s:%d: %s\n", __FILE__, __LINE__, #cond);        \
            std::exit(1);                                                                          \
        }                                                                                          \
    } while (0)

namespace {

std::filesystem::path makeUniqueTempDir(const char* tag) {
    static std::atomic<int> seq{0};
    auto base = std::filesystem::temp_directory_path() /
                (std::string("dotisle_p2_sec_") + tag + "_" + std::to_string(++seq));
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base, ec);
    CHECK(!ec);
    return base;
}

void writeFileBytes(const std::filesystem::path& p, const std::string& content) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    CHECK(ofs.good());
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
    ofs.flush();
    CHECK(ofs.good());
}

std::string readFileBytes(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    CHECK(ifs.good());
    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

std::string pathToUtf8(const std::filesystem::path& p) {
    auto u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

void testPipeSddlAndIdentityPolicyCore() {
    using namespace island::pipe_security;

    const std::wstring validSid = L"S-1-5-21-3623811015-3361044348-30300820-1013";
    CHECK(isValidWindowsSidString(validSid));
    CHECK(isValidWindowsSidString(L"S-1-5-18"));

    // 拒绝各类 SDDL 注入与非法 SID
    for (const wchar_t* badSid : {
             L"",
             L"S-1",
             L"S-1-5",
             L"S-1-5-",
             L"S-1-5--18",
             L"WD",
             L"AU",
             L"S-1-5-21-1-2-3)(A;;GA;;;WD)",
             L"S-1-5-21-1-2-3;WD",
             L"S-1-5-21-1-2-3 ",
             L"S-1-5-21-abc-1000",
         }) {
        CHECK(!isValidWindowsSidString(badSid));
        CHECK(!buildRestrictedPipeSddl(badSid).has_value());
    }

    auto sddl = buildRestrictedPipeSddl(validSid);
    CHECK(sddl.has_value());
    CHECK(verifyPipeSddlPolicy(*sddl, validSid));

    // 拒绝宽泛 ACE 或缺少受保护 DACL / 完整性标签的 SDDL
    CHECK(!verifyPipeSddlPolicy(L"D:(A;;GA;;;SY)(A;;GA;;;" + validSid + L")S:(ML;;NWNR;;;ME)", validSid));
    CHECK(!verifyPipeSddlPolicy(L"D:P(A;;GA;;;SY)(A;;GA;;;" + validSid + L")(A;;GA;;;WD)S:(ML;;NWNR;;;ME)", validSid));
    CHECK(!verifyPipeSddlPolicy(L"D:P(A;;GA;;;SY)(A;;GA;;;" + validSid + L")(A;;GA;;;AU)S:(ML;;NWNR;;;ME)", validSid));
    CHECK(!verifyPipeSddlPolicy(L"D:P(A;;GA;;;SY)(A;;GA;;;" + validSid + L")(A;;GA;;;AN)S:(ML;;NWNR;;;ME)", validSid));
    CHECK(!verifyPipeSddlPolicy(L"D:P(A;;GA;;;SY)(A;;GA;;;" + validSid + L")(A;;GA;;;S-1-1-0)S:(ML;;NWNR;;;ME)", validSid));
    CHECK(!verifyPipeSddlPolicy(L"D:P(A;;GA;;;SY)(A;;GA;;;" + validSid + L")", validSid));
    CHECK(!verifyPipeSddlPolicy(L"D:P(A;;GA;;;SY)(A;;GA;;;" + validSid + L")S:(ML;;NW;;;LW)", validSid));

    // 客户端同源/同会话/完整性校验策略
    PipeClientIdentity validMedium{1234, 1, 1, true, false, kMandatoryMediumRid};
    CHECK(isAuthorizedPipeClient(validMedium));

    PipeClientIdentity validHigh{1234, 1, 1, true, false, kMandatoryHighRid};
    CHECK(isAuthorizedPipeClient(validHigh));

    PipeClientIdentity badPid = validMedium;
    badPid.clientPid = 0;
    CHECK(!isAuthorizedPipeClient(badPid));

    PipeClientIdentity badSession = validMedium;
    badSession.clientSessionId = 2;
    CHECK(!isAuthorizedPipeClient(badSession));

    PipeClientIdentity badSidMatch = validMedium;
    badSidMatch.userSidMatches = false;
    CHECK(!isAuthorizedPipeClient(badSidMatch));

    PipeClientIdentity badAppContainer = validMedium;
    badAppContainer.isAppContainer = true;
    CHECK(!isAuthorizedPipeClient(badAppContainer));

    PipeClientIdentity badLowIntegrity = validMedium;
    badLowIntegrity.integrityRid = kMandatoryLowRid;
    CHECK(!isAuthorizedPipeClient(badLowIntegrity));

    PipeClientIdentity badUntrusted = validMedium;
    badUntrusted.integrityRid = kMandatoryUntrustedRid;
    CHECK(!isAuthorizedPipeClient(badUntrusted));
}

void testLocalIcsPathLexicalHardening() {
    using namespace island::calendar;

    // 1. Windows 盘符模式下严格拒绝 UNC、设备路径、NT 命名空间、盘符相对路径、穿越与 ADS
    const char* const blockedWinPaths[] = {
        "",
        "relative/cal.ics",
        "cal.ics",
        "C:relative.ics",
        "C:dir\\relative.ics",
        "\\\\attacker.example\\share\\cal.ics",
        "//attacker.example/share/cal.ics",
        "\\/attacker.example\\share\\cal.ics",
        "/\\attacker.example/share/cal.ics",
        "\\\\127.0.0.1\\c$\\cal.ics",
        "//127.0.0.1/c$/cal.ics",
        "\\\\?\\UNC\\attacker.example\\share\\cal.ics",
        "//?/UNC/attacker.example/share/cal.ics",
        "\\\\.\\pipe\\DotIsle.AgentHook",
        "\\\\.\\C:\\cal.ics",
        "\\\\?\\C:\\cal.ics",
        "\\\\?\\GLOBALROOT\\Device\\HarddiskVolume1\\cal.ics",
        "\\??\\C:\\cal.ics",
        "\\??\\UNC\\attacker\\share\\cal.ics",
        "C:\\Users\\alice\\..\\bob\\cal.ics",
        "C:/Users/alice/../bob/cal.ics",
        "C:\\Users\\alice\\.\\cal.ics",
        "C:\\Users\\alice\\cal.ics:hiddenstream",
        "C:\\Users\\alice\\cal.ics ",
        "C:\\Users\\alice\\cal.ics.",
        " C:\\Users\\alice\\cal.ics",
        "C:\\Users\\alice\\cal.ics\n",
        "C:\\Users\\alice\\cal.exe",
        "C:\\Users\\alice\\.ics",
        "C:\\Users\\alice\\",
        "C:\\Users\\alice\\a|b.ics",
    };
    for (const char* p : blockedWinPaths) {
        std::string err;
        CHECK(!validateLocalIcsPathSyntax(p, true, &err));
        CHECK(!err.empty());
    }

    // 2. Windows 合法盘符绝对路径通过词法校验
    CHECK(validateLocalIcsPathSyntax("C:\\Users\\alice\\meeting.ics", true));
    CHECK(validateLocalIcsPathSyntax("D:/Calendar/work.ICAL", true));

    // 3. POSIX 模式下同样拒绝 UNC 风格双斜杠、反斜杠与相对穿越
    CHECK(!validateLocalIcsPathSyntax("//attacker/share/cal.ics", false));
    CHECK(!validateLocalIcsPathSyntax("\\\\attacker\\share\\cal.ics", false));
    CHECK(!validateLocalIcsPathSyntax("/tmp/../etc/cal.ics", false));
    CHECK(!validateLocalIcsPathSyntax("relative/cal.ics", false));
    CHECK(validateLocalIcsPathSyntax("/tmp/meeting.ics", false));
}

void testLocalIcsSymlinkAndExecutionGuard() {
    using namespace island::calendar;

    auto tmpDir = makeUniqueTempDir("ics");
    auto realDir = tmpDir / "real";
    auto realIcs = realDir / "meeting.ics";
    constexpr int64_t nowSec = 1775001600LL;
    writeFileBytes(
        realIcs,
        "BEGIN:VCALENDAR\r\n"
        "VERSION:2.0\r\n"
        "BEGIN:VEVENT\r\n"
        "UID:p2-sec-local-1\r\n"
        "SUMMARY:安全本地日程\r\n"
        "DTSTART:20260401T000500Z\r\n"
        "DTEND:20260401T003500Z\r\n"
        "END:VEVENT\r\n"
        "END:VCALENDAR\r\n");

    // 1. 合法本地常规文件必须通过校验并正常解析
    const std::string realPathUtf8 = pathToUtf8(realIcs);
    CHECK(validateLocalIcsPath(realPathUtf8));

    CalendarConfig cfg{true, 15, 15};
    CalendarSource okSrc;
    okSrc.id = "cal-sec-ok";
    okSrc.name = "合法本地日历";
    okSrc.url = realPathUtf8;
    okSrc.kind = SourceKind::LocalFile;
    okSrc.enabled = true;

    CalendarSyncMonitor monitor;
    CHECK(monitor.syncOnceForTesting(cfg, {okSrc}, {}, nowSec));
    auto cd = monitor.activeCountdown(cfg, nowSec);
    CHECK(cd.has_value() && cd->summary == "安全本地日程");

    // 2. UNC 路径必须在 executeJob 也被显式拒绝（不触发网络）
    CalendarSource uncSrc = okSrc;
    uncSrc.id = "cal-sec-unc";
    uncSrc.url = "\\\\127.0.0.1\\nonexistent_share\\evil.ics";
    CHECK(!validateLocalIcsPath(uncSrc.url));
    CHECK(!monitor.syncOnceForTesting(cfg, {uncSrc}, {}, nowSec));
    auto statuses = monitor.snapshot(cfg, nowSec).statuses;
    CHECK(statuses.size() == 1 && !statuses[0].ok);

    // 3. 文件符号链接与目录符号链接/Junction 必须被拒绝
    std::error_code ec;
    auto fileSymlink = tmpDir / "link_meeting.ics";
    std::filesystem::create_symlink(realIcs, fileSymlink, ec);
    if (!ec) {
        const std::string linkUtf8 = pathToUtf8(fileSymlink);
        std::string err;
        CHECK(!validateLocalIcsPath(linkUtf8, &err));
        CHECK(!err.empty());

        CalendarSource symSrc = okSrc;
        symSrc.id = "cal-sec-file-sym";
        symSrc.url = linkUtf8;
        CHECK(!monitor.syncOnceForTesting(cfg, {symSrc}, {}, nowSec));
        auto symStatuses = monitor.snapshot(cfg, nowSec).statuses;
        CHECK(symStatuses.size() == 1 && !symStatuses[0].ok);
    }
#ifndef _WIN32
    else {
        // Linux 沙箱必须能创建符号链接，绝不静默跳过
        CHECK(false);
    }
#endif

    // 目录符号链接 / Windows Junction（Windows 普通用户无需管理员权限即可创建 NTFS Junction）
    auto dirLink = tmpDir / "link_dir";
    bool dirLinkCreated = false;
#ifdef _WIN32
    {
        std::wstring cmd = L"cmd /c mklink /J \"" + dirLink.wstring() + L"\" \"" + realDir.wstring() + L"\" >nul 2>&1";
        dirLinkCreated = (_wsystem(cmd.c_str()) == 0);
    }
#else
    {
        ec.clear();
        std::filesystem::create_directory_symlink(realDir, dirLink, ec);
        dirLinkCreated = !ec;
    }
#endif
    CHECK(dirLinkCreated);
    {
        const std::string throughDirLink = pathToUtf8(dirLink / "meeting.ics");
        std::string err;
        CHECK(!validateLocalIcsPath(throughDirLink, &err));
        CHECK(!err.empty());

        CalendarSource dirSymSrc = okSrc;
        dirSymSrc.id = "cal-sec-dir-sym";
        dirSymSrc.url = throughDirLink;
        CHECK(!monitor.syncOnceForTesting(cfg, {dirSymSrc}, {}, nowSec));
        auto dirStatuses = monitor.snapshot(cfg, nowSec).statuses;
        CHECK(dirStatuses.size() == 1 && !dirStatuses[0].ok);
    }

#ifdef _WIN32
    // Windows 下先删除 Junction 目录本身再 remove_all
    std::filesystem::remove(dirLink, ec);
#endif
    std::filesystem::remove_all(tmpDir, ec);
}

void testAiQuotaDpapiPathTraversalHardening() {
    using namespace island::ai_quota;

    // 1. sourceId 白名单校验
    const std::wstring validHexId = L"0123456789abcdef0123456789abcdef";
    CHECK(isValidQuotaSourceId(validHexId));
    CHECK(isValidQuotaSourceId(L"relay-source_01"));

    const wchar_t* const maliciousIds[] = {
        L"",
        L".",
        L"..",
        L"../mail-account",
        L"..\\mail-account",
        L"../calendar/cal-1",
        L"..\\calendar\\cal-1",
        L"sub/../../mail-account",
        L"sub\\..\\..\\mail-account",
        L"..\\../mail-account",
        L"/etc/passwd",
        L"C:\\Windows\\win",
        L"a:b",
        L"foo.dpapi",
        L"id with space",
        L"id\nnewline",
        L"..%2fmail-account",
        L"CON",
        L"nul",
        L"COM1",
        L"lpt9",
    };
    for (const wchar_t* badId : maliciousIds) {
        CHECK(!isValidQuotaSourceId(badId));
    }
    CHECK(!isValidQuotaSourceId(std::wstring(65, L'a')));

    // 2. 金丝雀文件防穿越删除实测
    auto dataDir = makeUniqueTempDir("quota_dpapi");
    const std::string mailCanaryBytes = "CANARY_MAIL_DPAPI_DO_NOT_DELETE";
    const std::string calCanaryBytes = "CANARY_CALENDAR_DPAPI_DO_NOT_DELETE";
    const std::string validQuotaBytes = "VALID_QUOTA_DPAPI_DELETABLE";

    auto mailCanary = dataDir / "mail-account.dpapi";
    auto calCanary = dataDir / "calendar" / "cal-1.dpapi";
    auto validQuota = dataDir / "ai-quota" / (validHexId + L".dpapi");
    writeFileBytes(mailCanary, mailCanaryBytes);
    writeFileBytes(calCanary, calCanaryBytes);
    writeFileBytes(validQuota, validQuotaBytes);

    // 注入绝对路径穿越攻击向量
    std::vector<std::wstring> attackIds(std::begin(maliciousIds), std::end(maliciousIds));
    auto mailWithoutExt = (dataDir / "mail-account").wstring();
    attackIds.push_back(mailWithoutExt);

    for (const auto& attackId : attackIds) {
        std::filesystem::path resolved;
        std::wstring err;
        CHECK(!resolveSafeQuotaDpapiPath(dataDir, attackId, resolved, &err));
        CHECK(resolved.empty());
        CHECK(!removeQuotaDpapiFileSafe(dataDir, attackId, &err));
        // 每次攻击后金丝雀文件必须逐字节完好
        CHECK(std::filesystem::exists(mailCanary));
        CHECK(readFileBytes(mailCanary) == mailCanaryBytes);
        CHECK(std::filesystem::exists(calCanary));
        CHECK(readFileBytes(calCanary) == calCanaryBytes);
    }

    // 3. ai-quota 目录内符号链接逃逸防护
    std::error_code ec;
    auto symlinkQuota = dataDir / "ai-quota" / "symlinkattack.dpapi";
    std::filesystem::create_symlink(mailCanary, symlinkQuota, ec);
    if (!ec) {
        std::filesystem::path resolved;
        CHECK(!resolveSafeQuotaDpapiPath(dataDir, L"symlinkattack", resolved));
        CHECK(!removeQuotaDpapiFileSafe(dataDir, L"symlinkattack"));
        CHECK(std::filesystem::exists(mailCanary));
        CHECK(readFileBytes(mailCanary) == mailCanaryBytes);
    }
#ifndef _WIN32
    else {
        CHECK(false);
    }
#endif

    // 4. 合法来源 ID 必须可正常解析并仅删除自身 .dpapi，金丝雀文件仍完好
    std::filesystem::path validResolved;
    CHECK(resolveSafeQuotaDpapiPath(dataDir, validHexId, validResolved));
    CHECK(validResolved.filename().wstring() == validHexId + L".dpapi");
    CHECK(removeQuotaDpapiFileSafe(dataDir, validHexId));
    CHECK(!std::filesystem::exists(validQuota));
    CHECK(std::filesystem::exists(mailCanary));
    CHECK(readFileBytes(mailCanary) == mailCanaryBytes);
    CHECK(std::filesystem::exists(calCanary));
    CHECK(readFileBytes(calCanary) == calCanaryBytes);

    std::filesystem::remove_all(dataDir, ec);
}

#ifdef _WIN32
void testRealWindowsNamedPipeAclAndClientVerification() {
    using namespace island::pipe_security;

    std::wstring secErr;
    auto pipeSec = PipeSecurityDescriptor::createForCurrentUser(&secErr);
    CHECK(pipeSec.has_value());
    CHECK(pipeSec->attributes() != nullptr);
    CHECK(verifyPipeSddlPolicy(pipeSec->sddl(), pipeSec->userSid()));

    const std::wstring pipeName =
        L"\\\\.\\pipe\\DotIsle.P2SecTest." + std::to_wstring(GetCurrentProcessId());

    HANDLE serverPipe = CreateNamedPipeW(
        pipeName.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        2, 4096, 4096, 0, pipeSec->attributes());
    CHECK(serverPipe != INVALID_HANDLE_VALUE);

    // 1. 验证 FILE_FLAG_FIRST_PIPE_INSTANCE 阻断二次抢占/劫持
    HANDLE hijackPipe = CreateNamedPipeW(
        pipeName.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
        2, 4096, 4096, 0, pipeSec->attributes());
    const DWORD hijackErr = GetLastError();
    CHECK(hijackPipe == INVALID_HANDLE_VALUE);
    CHECK(hijackErr == ERROR_ACCESS_DENIED || hijackErr == ERROR_PIPE_BUSY);

    // 2. 读取真实内核对象 DACL 并逐条校验 ACE（仅含 SYSTEM 与当前用户 SID，严禁 WD/AU/AN 等宽泛主体）
    PSECURITY_DESCRIPTOR kernelSd = nullptr;
    PACL kernelAcl = nullptr;
    const DWORD secInfoErr = GetSecurityInfo(
        serverPipe,
        SE_KERNEL_OBJECT,
        DACL_SECURITY_INFORMATION,
        nullptr,
        nullptr,
        &kernelAcl,
        nullptr,
        &kernelSd);
    CHECK(secInfoErr == ERROR_SUCCESS && kernelSd != nullptr && kernelAcl != nullptr);

    ACL_SIZE_INFORMATION aclInfo{};
    CHECK(GetAclInformation(kernelAcl, &aclInfo, sizeof(aclInfo), AclSizeInformation) != FALSE);
    CHECK(aclInfo.AceCount == 2);
    bool sawSystem = false;
    bool sawCurrentUser = false;
    for (DWORD i = 0; i < aclInfo.AceCount; ++i) {
        LPVOID aceRaw = nullptr;
        CHECK(GetAce(kernelAcl, i, &aceRaw) != FALSE && aceRaw != nullptr);
        const auto* hdr = reinterpret_cast<const ACE_HEADER*>(aceRaw);
        CHECK(hdr->AceType == ACCESS_ALLOWED_ACE_TYPE);
        const auto* allowAce = reinterpret_cast<const ACCESS_ALLOWED_ACE*>(aceRaw);
        LPWSTR aceSidStr = nullptr;
        CHECK(ConvertSidToStringSidW(
                  const_cast<PSID>(reinterpret_cast<const void*>(&allowAce->SidStart)), &aceSidStr) != FALSE &&
              aceSidStr != nullptr);
        std::wstring sid(aceSidStr);
        LocalFree(aceSidStr);
        if (sid == L"S-1-5-18") {
            sawSystem = true;
        } else if (sid == pipeSec->userSid()) {
            sawCurrentUser = true;
        } else {
            CHECK(false);
        }
    }
    CHECK(sawSystem && sawCurrentUser);

    LPWSTR kernelSddl = nullptr;
    CHECK(ConvertSecurityDescriptorToStringSecurityDescriptorW(
              kernelSd, SDDL_REVISION_1, DACL_SECURITY_INFORMATION, &kernelSddl, nullptr) != FALSE);
    CHECK(kernelSddl != nullptr);
    std::wstring kernelDacl(kernelSddl);
    LocalFree(kernelSddl);
    LocalFree(kernelSd);

    CHECK(kernelDacl.starts_with(L"D:"));
    CHECK(kernelDacl.find(L";;;WD)") == std::wstring::npos);
    CHECK(kernelDacl.find(L";;;AU)") == std::wstring::npos);
    CHECK(kernelDacl.find(L";;;AN)") == std::wstring::npos);
    CHECK(kernelDacl.find(L";;;BU)") == std::wstring::npos);
    CHECK(kernelDacl.find(L";;;S-1-1-0)") == std::wstring::npos);
    CHECK(kernelDacl.find(L";;;S-1-5-11)") == std::wstring::npos);

    // 3. 真实同用户客户端连接 + verifyConnectedPipeClient + 双向收发互通
    std::string clientGot;
    std::thread client([&] {
        HANDLE cp = CreateFileW(
            pipeName.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        CHECK(cp != INVALID_HANDLE_VALUE);
        const std::string req = "ping-p2-sec\n";
        DWORD written = 0;
        CHECK(WriteFile(cp, req.data(), static_cast<DWORD>(req.size()), &written, nullptr) != FALSE);
        CHECK(written == req.size());
        char buf[128]{};
        DWORD rd = 0;
        CHECK(ReadFile(cp, buf, sizeof(buf), &rd, nullptr) != FALSE && rd > 0);
        clientGot.assign(buf, rd);
        CloseHandle(cp);
    });

    const BOOL connected = ConnectNamedPipe(serverPipe, nullptr);
    CHECK(connected != FALSE || GetLastError() == ERROR_PIPE_CONNECTED);

    std::wstring verifyReason;
    CHECK(verifyConnectedPipeClient(serverPipe, &verifyReason));

    char sbuf[128]{};
    DWORD srd = 0;
    CHECK(ReadFile(serverPipe, sbuf, sizeof(sbuf), &srd, nullptr) != FALSE && srd > 0);
    CHECK(std::string(sbuf, srd) == "ping-p2-sec\n");
    const std::string reply = "pong-p2-sec\n";
    DWORD swritten = 0;
    CHECK(WriteFile(serverPipe, reply.data(), static_cast<DWORD>(reply.size()), &swritten, nullptr) != FALSE);
    FlushFileBuffers(serverPipe);
    DisconnectNamedPipe(serverPipe);
    CloseHandle(serverPipe);

    client.join();
    CHECK(clientGot == "pong-p2-sec\n");
}
#endif

} // namespace

int main() {
    testPipeSddlAndIdentityPolicyCore();
    testLocalIcsPathLexicalHardening();
    testLocalIcsSymlinkAndExecutionGuard();
    testAiQuotaDpapiPathTraversalHardening();
#ifdef _WIN32
    testRealWindowsNamedPipeAclAndClientVerification();
#endif
    std::printf("p2_security_hardening_test PASS\n");
    return 0;
}
