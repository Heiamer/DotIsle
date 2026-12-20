// Unit tests for OTA transport security, host allowlist, redirect safety, and manifest signature verification.
// Compiles both under MSVC (Windows CTest with live BCrypt ECDSA P-256 verification) and
// cross-platform C++23 compilers for policy/parser verification.
#include "pipe_name.h"
#include "updater_security.h"
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

using namespace island::updater_sec;

static int g_failures = 0;

#define CHECK(cond, msg)                                                                                               \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, msg);                                               \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

namespace {

// Faithful implementation of Windows CommandLineToArgvW argument parsing
// (argv[1..] rules, where backslashes before quotes are special) for round-trip testing.
std::vector<std::wstring> parseWindowsArgs(std::wstring_view cmdLine) {
    std::vector<std::wstring> args;
    std::size_t i = 0;
    const std::size_t n = cmdLine.size();

    while (i < n) {
        while (i < n && (cmdLine[i] == L' ' || cmdLine[i] == L'\t'))
            ++i;
        if (i >= n) break;

        std::wstring arg;
        bool inQuotes = false;
        while (i < n) {
            if (!inQuotes && (cmdLine[i] == L' ' || cmdLine[i] == L'\t')) break;

            if (cmdLine[i] == L'\\') {
                std::size_t bs = 0;
                while (i < n && cmdLine[i] == L'\\') {
                    ++bs;
                    ++i;
                }
                if (i < n && cmdLine[i] == L'"') {
                    arg.append(bs / 2, L'\\');
                    if (bs % 2 == 1) {
                        arg.push_back(L'"');
                    } else {
                        inQuotes = !inQuotes;
                    }
                    ++i;
                } else {
                    arg.append(bs, L'\\');
                }
            } else if (cmdLine[i] == L'"') {
                if (inQuotes && i + 1 < n && cmdLine[i + 1] == L'"') {
                    arg.push_back(L'"');
                    i += 2;
                } else {
                    inQuotes = !inQuotes;
                    ++i;
                }
            } else {
                arg.push_back(cmdLine[i]);
                ++i;
            }
        }
        args.push_back(std::move(arg));
    }
    return args;
}

void testValidVersionTags() {
    CHECK(island::isValidVersionTag(L"5.6.2"), "8. stable version 5.6.2");
    CHECK(island::isValidVersionTag(L"0.0.0"), "8. zero version 0.0.0");
    CHECK(island::isValidVersionTag(L"10.20.300"), "8. multi-digit stable version");
    CHECK(island::isValidVersionTag(L"5.7.0-rc1"), "8. prerelease 5.7.0-rc1");
    CHECK(island::isValidVersionTag(L"5.7.0-beta.1"), "8. prerelease with dot 5.7.0-beta.1");
    CHECK(island::isValidVersionTag(L"5.7.0-Alpha.2.RC3"), "8. prerelease mixed case and dots");

    const std::wstring exact32 = L"1.2.3-" + std::wstring(26, L'a');
    CHECK(exact32.size() == 32, "8. exact 32-char setup");
    CHECK(island::isValidVersionTag(exact32), "8. exact 32-char version accepted");
}

void testInvalidVersionTags() {
    CHECK(!island::isValidVersionTag(L""), "8. empty version rejected");
    CHECK(!island::isValidVersionTag(L"5.6"), "8. missing patch rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2.1"), "8. four numeric segments rejected");
    CHECK(!island::isValidVersionTag(L"v5.6.2"), "8. leading v rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2-"), "8. empty prerelease rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2-.rc1"), "8. leading dot in prerelease rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2-rc1."), "8. trailing dot in prerelease rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2-rc..1"), "8. consecutive dots in prerelease rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2-.."), "8. parent segment in prerelease rejected");
    CHECK(!island::isValidVersionTag(L".."), "8. bare parent segment rejected");
    CHECK(!island::isValidVersionTag(L".1.2"), "8. leading dot rejected");
    CHECK(!island::isValidVersionTag(L"1..2"), "8. empty minor rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2/../evil"), "8. forward slash traversal rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2\\..\\evil"), "8. backslash traversal rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2/evil"), "8. forward slash rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2\\evil"), "8. backslash rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2\\"), "8. trailing backslash rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2\" --target C:\\evil"), "8. quote injection rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2'"), "8. single quote rejected");
    CHECK(!island::isValidVersionTag(L" 5.6.2"), "8. leading space rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2 "), "8. trailing space rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2 -rc1"), "8. embedded space rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2\t"), "8. tab rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2\n"), "8. newline rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2-rc_1"), "8. underscore rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2-rc-1"), "8. second hyphen rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2:stream"), "8. colon rejected");

    const std::wstring over32 = L"1.2.3-" + std::wstring(27, L'a');
    CHECK(over32.size() == 33, "8. over 32-char setup");
    CHECK(!island::isValidVersionTag(over32), "8. 33-char version rejected");

    const std::wstring withNul(L"5.6.2\0evil", 10);
    CHECK(!island::isValidVersionTag(withNul), "8. embedded NUL rejected");
}

void testDirectChildPathContainment() {
    namespace fs = std::filesystem;
    const fs::path base = fs::path(L"/tmp/dotisle/cache");
    const fs::path baseSlash = fs::path(L"/tmp/dotisle/cache/");

    CHECK(island::isDirectChildPath(base, base / L"DotIsle-5.6.2-update.zip"), "9. valid direct child file");
    CHECK(island::isDirectChildPath(baseSlash, baseSlash / L"stage-5.7.0-rc1"),
          "9. valid direct child with trailing slash on base");
    CHECK(!island::isDirectChildPath(base, base / L"../evil.zip"), "9. parent traversal rejected");
    CHECK(!island::isDirectChildPath(base, base / L"sub" / L"nested.zip"), "9. nested grandchild rejected");
    CHECK(!island::isDirectChildPath(base, base), "9. same directory rejected");
    CHECK(!island::isDirectChildPath(base, base / L"."), "9. dot child rejected");
    CHECK(!island::isDirectChildPath(base, base / L".."), "9. dotdot child rejected");
    CHECK(!island::isDirectChildPath(base, base / L"..\\evil.zip"), "9. backslash traversal in filename rejected");
    CHECK(!island::isDirectChildPath(base, base / L"pkg.zip:ads"), "9. colon ADS in filename rejected");
    CHECK(!island::isDirectChildPath(base, fs::path(L"/tmp/other/file.zip")), "9. unrelated directory rejected");
    CHECK(!island::isDirectChildPath(fs::path(), fs::path(L"stage-5.6.2")), "9. empty base rejected");
    CHECK(!island::isDirectChildPath(base, fs::path()), "9. empty candidate rejected");
}

void testQuoteWindowsArgAndRoundTrip() {
    CHECK(island::quoteWindowsArg(L"5.6.2") == L"5.6.2", "10. simple version unquoted");
    CHECK(island::quoteWindowsArg(L"--apply") == L"--apply", "10. simple flag unquoted");
    CHECK(island::quoteWindowsArg(L"") == L"\"\"", "10. empty arg quoted");
    CHECK(island::quoteWindowsArg(L"C:\\DotIsle\\") == L"C:\\DotIsle\\",
          "10. simple Windows dir with trailing backslash preserved");
    CHECK(island::quoteWindowsArg(L"C:\\Program Files\\DotIsle\\") == L"\"C:\\Program Files\\DotIsle\\\\\"",
          "10. spaced Windows dir with trailing backslash doubled");
    CHECK(island::quoteWindowsArg(L"C:\\Program Files\\DotIsle\\\\") == L"\"C:\\Program Files\\DotIsle\\\\\\\\\"",
          "10. spaced Windows dir with double trailing backslash quadrupled");
    CHECK(island::quoteWindowsArg(L"a\"b") == L"\"a\\\"b\"", "10. embedded quote escaped");
    CHECK(island::quoteWindowsArg(L"a\\\"b") == L"\"a\\\\\\\"b\"",
          "10. backslash before quote doubled and quote escaped");
    CHECK(island::quoteWindowsArg(L"a\\\\\"b") == L"\"a\\\\\\\\\\\"b\"",
          "10. two backslashes before quote quadrupled and quote escaped");
    CHECK(island::quoteWindowsArg(L"hello\\ \"world\"") == L"\"hello\\ \\\"world\\\"\"",
          "10. backslash not before quote stays single");

    const std::vector<std::wstring> vectors = {
        L"C:\\Program Files\\DotIsle\\DotIsle.Updater.run.exe",
        L"--apply",
        L"--pid",
        L"12345",
        L"--target",
        L"C:\\Program Files\\DotIsle\\",
        L"--package",
        L"C:\\Users\\Alice Bob\\AppData\\Local\\DotIsle\\Cache\\Updates\\DotIsle-5.7.0-rc1-update.zip",
        L"--version",
        L"5.7.0-rc1",
        L"--sha256",
        L"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
        L"--manifest",
        L"C:\\Users\\Alice Bob\\AppData\\Local\\DotIsle\\Cache\\Updates\\DotIsle-5.7.0-rc1-SHA256.txt",
        L"--manifest-sig",
        L"C:\\Users\\Alice Bob\\AppData\\Local\\DotIsle\\Cache\\Updates\\DotIsle-5.7.0-rc1-SHA256.txt.sig",
        L"",
        L"quote\"inside",
        L"bs\\\"quote",
        L"trailing\\space \\",
        L"C:\\NoSpaceTrailing\\",
        L"tab\there",
    };

    std::wstring cmd;
    for (std::size_t i = 0; i < vectors.size(); ++i) {
        if (i > 0) cmd.push_back(L' ');
        cmd += island::quoteWindowsArg(vectors[i]);
    }
    const auto parsed = parseWindowsArgs(cmd);
    CHECK(parsed.size() == vectors.size(), "10. round-trip arg count matches");
    if (parsed.size() == vectors.size()) {
        for (std::size_t i = 0; i < vectors.size(); ++i) {
            CHECK(parsed[i] == vectors[i], "10. round-trip arg matches exact original");
        }
    }

    const std::wstring joined = island::joinWindowsArgs({
        L"C:\\Windows\\System32\\tar.exe",
        L"-xf",
        L"C:\\My Dir\\pkg.zip",
        L"-C",
        L"C:\\My Dir\\stage-5.6.2\\",
    });
    const auto tarParsed = parseWindowsArgs(joined);
    CHECK(tarParsed.size() == 5, "10. joinWindowsArgs tar arg count");
    if (tarParsed.size() == 5) {
        CHECK(tarParsed[0] == L"C:\\Windows\\System32\\tar.exe", "10. tar exe");
        CHECK(tarParsed[1] == L"-xf", "10. tar -xf");
        CHECK(tarParsed[2] == L"C:\\My Dir\\pkg.zip", "10. tar package path");
        CHECK(tarParsed[3] == L"-C", "10. tar -C");
        CHECK(tarParsed[4] == L"C:\\My Dir\\stage-5.6.2\\", "10. tar stage path with trailing backslash");
    }
}

class ScopedEnvVar {
public:
    ScopedEnvVar(const char* name, const char* value) : name_(name) {
#ifdef _WIN32
        wname_ = asciiToWide(name);
        wchar_t buf[512]{};
        const DWORD len = GetEnvironmentVariableW(wname_.c_str(), buf, ARRAYSIZE(buf));
        if (len > 0 && len < ARRAYSIZE(buf)) {
            hadOld_ = true;
            oldValueW_.assign(buf, len);
        }
        const std::wstring wval = asciiToWide(value);
        SetEnvironmentVariableW(wname_.c_str(), wval.c_str());
#else
        if (const char* prev = std::getenv(name)) {
            hadOld_ = true;
            oldValue_ = prev;
        }
        setenv(name, value, 1);
#endif
    }

    ~ScopedEnvVar() {
#ifdef _WIN32
        SetEnvironmentVariableW(wname_.c_str(), hadOld_ ? oldValueW_.c_str() : nullptr);
#else
        if (hadOld_) {
            setenv(name_.c_str(), oldValue_.c_str(), 1);
        } else {
            unsetenv(name_.c_str());
        }
#endif
    }

    ScopedEnvVar(const ScopedEnvVar&) = delete;
    ScopedEnvVar& operator=(const ScopedEnvVar&) = delete;

private:
    std::string name_;
    bool hadOld_ = false;
#ifdef _WIN32
    std::wstring wname_;
    std::wstring oldValueW_;
#else
    std::string oldValue_;
#endif
};

void testCompileTimeTestHookGating(const std::string& sampleManifest, const std::string& nextHex,
                                   const std::string& sigNext) {
    (void)sampleManifest;
    (void)sigNext;
    const std::wstring nextHexW = asciiToWide(nextHex);

    // Explicitly setting hooksEnabled=false must always ignore overrides even when testPipeActive=true.
    {
        const auto disabled = resolveTestUpdateOverrides(true, L"http://127.0.0.1:18080/releases", nextHexW, false);
        CHECK(disabled.endpoint.empty(), "11. hooksEnabled=false ignores test endpoint");
        CHECK(disabled.publicKeyHex.empty(), "11. hooksEnabled=false ignores test pubkey");
        CHECK(!disabled.allowLocalTestHttp, "11. hooksEnabled=false keeps allowLocalTestHttp false");
    }

    // Explicitly setting hooksEnabled=true honors loopback endpoint + pubkey only when testPipeActive=true.
    {
        const auto enabled = resolveTestUpdateOverrides(true, L"http://127.0.0.1:18080/releases", nextHexW, true);
        CHECK(enabled.endpoint == L"http://127.0.0.1:18080/releases",
              "11. hooksEnabled=true accepts loopback endpoint");
        CHECK(enabled.publicKeyHex == nextHex, "11. hooksEnabled=true accepts test pubkey");
        CHECK(enabled.allowLocalTestHttp, "11. hooksEnabled=true enables local test HTTP");

        const auto noPipe = resolveTestUpdateOverrides(false, L"http://127.0.0.1:18080/releases", nextHexW, true);
        CHECK(noPipe.endpoint.empty() && noPipe.publicKeyHex.empty() && !noPipe.allowLocalTestHttp,
              "11. hooksEnabled=true still requires testPipeActive");

        const auto nonLoopback = resolveTestUpdateOverrides(true, L"http://evil.example:8080/releases", nextHexW, true);
        CHECK(nonLoopback.endpoint.empty() && !nonLoopback.allowLocalTestHttp,
              "11. hooksEnabled=true rejects non-loopback HTTP endpoint");
    }

    // Verify process-environment gating under the active compile-time DOTISLE_ENABLE_TEST_HOOKS setting.
    {
        ScopedEnvVar guardPipe("LYRICISLAND_TEST_PIPE", "LyricIsland.Settings.test.security.1");
        ScopedEnvVar guardEndpoint("DOTISLE_TEST_UPDATE_ENDPOINT", "http://127.0.0.1:18080/releases");
        ScopedEnvVar guardPubKey("DOTISLE_TEST_UPDATE_PUBKEY", nextHex.c_str());

        const auto envOverrides = resolveTestUpdateOverridesFromEnv();
#if defined(DOTISLE_ENABLE_TEST_HOOKS) && DOTISLE_ENABLE_TEST_HOOKS
        CHECK(kTestHooksEnabled, "11. kTestHooksEnabled is true when DOTISLE_ENABLE_TEST_HOOKS=1");
        CHECK(envOverrides.endpoint == L"http://127.0.0.1:18080/releases",
              "11. test build accepts DOTISLE_TEST_UPDATE_ENDPOINT");
        CHECK(envOverrides.publicKeyHex == nextHex, "11. test build accepts DOTISLE_TEST_UPDATE_PUBKEY");
        CHECK(envOverrides.allowLocalTestHttp, "11. test build allows loopback HTTP");
#else
        CHECK(!kTestHooksEnabled, "11. kTestHooksEnabled is false in production Release builds");
        CHECK(envOverrides.endpoint.empty(), "11. production build ignores DOTISLE_TEST_UPDATE_ENDPOINT");
        CHECK(envOverrides.publicKeyHex.empty(), "11. production build ignores DOTISLE_TEST_UPDATE_PUBKEY");
        CHECK(!envOverrides.allowLocalTestHttp, "11. production build keeps allowLocalTestHttp false");
        CHECK(!isAllowedUpdateUrl(L"http://127.0.0.1:18080/releases", envOverrides.allowLocalTestHttp),
              "11. production build does not bypass HTTPS allowlist");
        const auto keys =
            selectVerificationKeys("dotisle-ota-2026-primary", kPinnedManifestKeys, envOverrides.publicKeyHex);
        CHECK(keys.size() == 1 && keys[0].keyId == "dotisle-ota-2026-primary",
              "11. production build does not override pinned public key");
#ifdef _WIN32
        CHECK(!verifyManifestSignature(sampleManifest, sigNext, envOverrides.publicKeyHex),
              "11. production build rejects signature from env-supplied test key");
#endif
#endif
    }
}

void testPipeNameValidation() {
    CHECK(island::isValidPipeName(island::kDefaultSettingsPipeName), "12. default pipe name is valid");
    CHECK(island::isValidPipeName(L"LyricIsland.Settings.test.42"), "12. numeric test pipe name is valid");
    CHECK(island::isValidPipeName(L"LyricIsland.Settings.test.cpp.12345"), "12. cpp test pipe name is valid");
    CHECK(island::isValidPipeName(L"LyricIsland.Settings.test_a-b.9"), "12. underscore and hyphen valid");

    const std::wstring maxLen(island::kMaxPipeNameLength, L'a');
    const std::wstring overLen(island::kMaxPipeNameLength + 1, L'a');
    CHECK(island::isValidPipeName(maxLen), "12. exact max length pipe name is valid");
    CHECK(!island::isValidPipeName(overLen), "12. overlong pipe name rejected");

    CHECK(!island::isValidPipeName(L""), "12. empty pipe name rejected");
    CHECK(!island::isValidPipeName(L"."), "12. single dot pipe name rejected");
    CHECK(!island::isValidPipeName(L".."), "12. double dot pipe name rejected");
    CHECK(!island::isValidPipeName(L"LyricIsland..evil"), "12. embedded double dot rejected");
    CHECK(!island::isValidPipeName(L"foo\\bar"), "12. backslash rejected");
    CHECK(!island::isValidPipeName(L"foo/bar"), "12. forward slash rejected");
    CHECK(!island::isValidPipeName(L"..\\evil"), "12. backslash traversal rejected");
    CHECK(!island::isValidPipeName(L"../evil"), "12. forward slash traversal rejected");
    CHECK(!island::isValidPipeName(L"pipe with space"), "12. space rejected");
    CHECK(!island::isValidPipeName(L"pipe\tname"), "12. tab control char rejected");
    CHECK(!island::isValidPipeName(L"pipe\nname"), "12. newline control char rejected");
    CHECK(!island::isValidPipeName(L"pipe\rname"), "12. carriage return control char rejected");
    CHECK(!island::isValidPipeName(L"pipe\x1fname"), "12. low ASCII control char rejected");
    CHECK(!island::isValidPipeName(L"pipe\x7fname"), "12. DEL control char rejected");
    CHECK(!island::isValidPipeName(L"管道名"), "12. non-ASCII pipe name rejected");

    const std::wstring withNul(L"pipe\0evil", 9);
    CHECK(!island::isValidPipeName(withNul), "12. embedded NUL rejected");

    CHECK(island::resolvePipeName(L"LyricIsland.Settings.test.99") == L"LyricIsland.Settings.test.99",
          "12. resolvePipeName keeps valid override");
    CHECK(island::resolvePipeName(L"") == island::kDefaultSettingsPipeName, "12. resolvePipeName falls back on empty");
    CHECK(island::resolvePipeName(L"..\\evil") == island::kDefaultSettingsPipeName,
          "12. resolvePipeName falls back on backslash traversal");
    CHECK(island::resolvePipeName(L"foo/bar") == island::kDefaultSettingsPipeName,
          "12. resolvePipeName falls back on forward slash");
    CHECK(island::resolvePipeName(L"a..b") == island::kDefaultSettingsPipeName,
          "12. resolvePipeName falls back on double dot");
    CHECK(island::resolvePipeName(L"bad\npipe") == island::kDefaultSettingsPipeName,
          "12. resolvePipeName falls back on control char");
    CHECK(island::resolvePipeName(overLen) == island::kDefaultSettingsPipeName,
          "12. resolvePipeName falls back on overlong name");
    CHECK(island::resolvePipeName(L"../evil", L"LyricIsland.Settings.test.cpp.7") == L"LyricIsland.Settings.test.cpp.7",
          "12. resolvePipeName falls back to custom default when valid");
}

void testTempUpdaterCopyAndRollbackStatus() {
    namespace fs = std::filesystem;

    auto writeTextFile = [](const fs::path& path, const std::string& content) -> bool {
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
        if (!ofs) return false;
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
        return ofs.good();
    };
    auto readTextFile = [](const fs::path& path) -> std::string {
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs) return {};
        return std::string((std::istreambuf_iterator<char>(ifs)), {});
    };

    const fs::path root = fs::temp_directory_path() / L"dotisle_updater_sec_rollback_test";
    const fs::path stagedDir = root / L"staged";
    const fs::path targetDir = root / L"target";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(stagedDir, ec);
    fs::create_directories(targetDir, ec);

    // 13a. PID-unique temporary updater copy path stays inside stagedDir and never falls back to targetDir.
    auto makeTempUpdaterPath = [](const fs::path& dir, uint32_t pid) -> fs::path {
        return dir / (L"DotIsle.Updater.run-" + std::to_wstring(pid) + L".exe");
    };

    const fs::path tempPid1 = makeTempUpdaterPath(stagedDir, 1001);
    const fs::path tempPid2 = makeTempUpdaterPath(stagedDir, 2002);
    CHECK(island::isDirectChildPath(stagedDir, tempPid1), "13a. PID-unique temp updater path is direct child");
    CHECK(tempPid1 != tempPid2, "13a. distinct PIDs produce distinct temp updater filenames");
    CHECK(tempPid1 != (targetDir / L"DotIsle.Updater.exe"), "13a. temp updater path never aliases targetDir exe");

    // Fail-closed copy: copying missing updaterExe fails without falling back to targetDir.
    const fs::path updaterExe = targetDir / L"DotIsle.Updater.exe";
    ec.clear();
    fs::copy_file(updaterExe, tempPid1, fs::copy_options::overwrite_existing, ec);
    CHECK(static_cast<bool>(ec), "13a. copying missing updaterExe must fail closed instead of falling back");

    // Positive copy: when updaterExe exists, PID-unique copy succeeds inside stagedDir.
    CHECK(writeTextFile(updaterExe, "updater-binary-v1"), "13a. create mock updaterExe");
    ec.clear();
    fs::copy_file(updaterExe, tempPid1, fs::copy_options::overwrite_existing, ec);
    CHECK(!ec && fs::is_regular_file(tempPid1, ec) && readTextFile(tempPid1) == "updater-binary-v1",
          "13a. copying existing updaterExe to PID-unique temp path succeeds");

    // 13b. Real filesystem rollbackFiles simulation matching updater_app.cpp semantics.
    struct TestChangedFile {
        fs::path rel;
        bool existed = false;
    };

    auto testCopyReplace = [](const fs::path& src, const fs::path& dst, std::wstring& err) -> bool {
        std::error_code localEc;
        fs::create_directories(dst.parent_path(), localEc);
        const fs::path temp = dst.parent_path() / (dst.filename().wstring() + L".dotisle-new-test");
        fs::remove(temp, localEc);
        localEc.clear();
        fs::copy_file(src, temp, fs::copy_options::overwrite_existing, localEc);
        if (localEc) {
            err = L"无法写入临时文件：" + dst.filename().wstring();
            return false;
        }
#ifdef _WIN32
        for (int retry = 0; retry < 2; ++retry) {
            if (MoveFileExW(temp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
            const DWORD code = GetLastError();
            if (code != ERROR_ACCESS_DENIED && code != ERROR_SHARING_VIOLATION && code != ERROR_LOCK_VIOLATION) break;
            Sleep(10);
        }
        fs::remove(temp, localEc);
        err = L"无法替换文件：" + dst.filename().wstring();
        return false;
#else
        localEc.clear();
        fs::rename(temp, dst, localEc);
        if (!localEc) return true;
        fs::remove(temp, localEc);
        err = L"无法替换文件：" + dst.filename().wstring();
        return false;
#endif
    };

    auto testRollbackFiles = [&](const fs::path& tDir, const fs::path& bDir,
                                 const std::vector<TestChangedFile>& changed,
                                 std::vector<std::wstring>& diagLogs) -> bool {
        bool allRestored = true;
        for (auto it = changed.rbegin(); it != changed.rend(); ++it) {
            std::error_code localEc;
            const fs::path dst = tDir / it->rel;
            if (it->existed) {
                std::wstring err;
                if (testCopyReplace(bDir / it->rel, dst, err)) {
                    diagLogs.push_back(L"已回滚文件：" + it->rel.wstring());
                } else {
                    allRestored = false;
                    diagLogs.push_back(L"回滚文件失败：" + it->rel.wstring() + L" " + err);
                }
            } else {
                localEc.clear();
                fs::remove(dst, localEc);
                if (localEc) {
                    allRestored = false;
                    diagLogs.push_back(L"回滚删除失败：" + it->rel.wstring());
                } else {
                    diagLogs.push_back(L"已移除新文件：" + it->rel.wstring());
                }
            }
        }
        return allRestored;
    };

    auto diagnosticStatusKey = [](bool rolledBackOk) -> std::string_view {
        return rolledBackOk ? "updater.err_rolled_back" : "updater.err_rollback_partial";
    };

    // Scenario 1: Full rollback success (restores overwritten existing files & deletes newly added file).
    {
        const fs::path sTarget = root / L"s1_target";
        const fs::path sBackup = root / L"s1_backup";
        CHECK(writeTextFile(sTarget / L"LyricIsland.exe", "v2-new-bin"), "13b-1. write overwritten exe");
        CHECK(writeTextFile(sTarget / L"Assets" / L"theme.json", "v2-new-theme"), "13b-1. write overwritten asset");
        CHECK(writeTextFile(sTarget / L"Assets" / L"v2_only.dat", "v2-added-file"), "13b-1. write newly added file");
        CHECK(writeTextFile(sBackup / L"LyricIsland.exe", "v1-old-bin"), "13b-1. write backup exe");
        CHECK(writeTextFile(sBackup / L"Assets" / L"theme.json", "v1-old-theme"), "13b-1. write backup asset");

        const std::vector<TestChangedFile> changed = {
            {fs::path(L"LyricIsland.exe"), true},
            {fs::path(L"Assets") / L"theme.json", true},
            {fs::path(L"Assets") / L"v2_only.dat", false},
        };
        std::vector<std::wstring> logs;
        const bool ok = testRollbackFiles(sTarget, sBackup, changed, logs);
        CHECK(ok, "13b-1. full filesystem rollback returns true");
        CHECK(diagnosticStatusKey(ok) == "updater.err_rolled_back",
              "13b-1. full rollback selects updater.err_rolled_back");
        CHECK(readTextFile(sTarget / L"LyricIsland.exe") == "v1-old-bin", "13b-1. exe restored to v1");
        CHECK(readTextFile(sTarget / L"Assets" / L"theme.json") == "v1-old-theme", "13b-1. asset restored to v1");
        ec.clear();
        CHECK(!fs::exists(sTarget / L"Assets" / L"v2_only.dat", ec), "13b-1. newly added file deleted on rollback");
        CHECK(logs.size() == 3, "13b-1. diagnostic log records all 3 rollback entries");
    }

    // Scenario 2: Partial rollback failure when a locked/read-only existing file cannot be restored.
    {
        const fs::path sTarget = root / L"s2_target";
        const fs::path sBackup = root / L"s2_backup";
        const fs::path lockedDir = sTarget / L"locked";
        const fs::path lockedFile = lockedDir / L"b.dll";
        CHECK(writeTextFile(sTarget / L"a.dll", "v2-a"), "13b-2. write a.dll");
        CHECK(writeTextFile(lockedFile, "v2-b-locked"), "13b-2. write locked b.dll");
        CHECK(writeTextFile(sTarget / L"added_ok.dll", "v2-added"), "13b-2. write added_ok.dll");
        CHECK(writeTextFile(sBackup / L"a.dll", "v1-a"), "13b-2. write backup a.dll");
        CHECK(writeTextFile(sBackup / L"locked" / L"b.dll", "v1-b"), "13b-2. write backup b.dll");

#ifdef _WIN32
        HANDLE lockHandle = CreateFileW(lockedFile.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                        FILE_ATTRIBUTE_NORMAL, nullptr);
        CHECK(lockHandle != INVALID_HANDLE_VALUE, "13b-2. acquire exclusive Win32 lock on b.dll");
#else
        ec.clear();
        fs::permissions(lockedDir, fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace, ec);
        CHECK(!ec, "13b-2. mark locked directory read-only on POSIX");
#endif

        const std::vector<TestChangedFile> changed = {
            {fs::path(L"a.dll"), true},
            {fs::path(L"locked") / L"b.dll", true},
            {fs::path(L"added_ok.dll"), false},
        };
        std::vector<std::wstring> logs;
        const bool ok = testRollbackFiles(sTarget, sBackup, changed, logs);

#ifdef _WIN32
        if (lockHandle != INVALID_HANDLE_VALUE) CloseHandle(lockHandle);
#else
        ec.clear();
        fs::permissions(lockedDir, fs::perms::owner_all, fs::perm_options::replace, ec);
#endif

        CHECK(!ok, "13b-2. locked existing file triggers partial rollback failure (returns false)");
        CHECK(diagnosticStatusKey(ok) == "updater.err_rollback_partial",
              "13b-2. partial failure selects updater.err_rollback_partial");
        CHECK(readTextFile(sTarget / L"a.dll") == "v1-a",
              "13b-2. best-effort rollback still restores unlocked a.dll to v1");
        ec.clear();
        CHECK(!fs::exists(sTarget / L"added_ok.dll", ec),
              "13b-2. best-effort rollback still removes unlocked added_ok.dll");
        CHECK(readTextFile(lockedFile) == "v2-b-locked", "13b-2. locked b.dll remains untouched");
        bool sawRestoreFailLog = false;
        for (const auto& entry : logs) {
            if (entry.find(L"回滚文件失败") != std::wstring::npos && entry.find(L"b.dll") != std::wstring::npos) {
                sawRestoreFailLog = true;
            }
        }
        CHECK(sawRestoreFailLog, "13b-2. diagnostic log explicitly records restore failure for b.dll");
    }

    // Scenario 3: Partial rollback failure when a locked/read-only newly added file cannot be removed.
    {
        const fs::path sTarget = root / L"s3_target";
        const fs::path sBackup = root / L"s3_backup";
        const fs::path lockedDir = sTarget / L"locked";
        const fs::path lockedNewFile = lockedDir / L"new_locked.dll";
        CHECK(writeTextFile(sTarget / L"core.dll", "v2-core"), "13b-3. write core.dll");
        CHECK(writeTextFile(lockedNewFile, "v2-new-locked"), "13b-3. write locked new file");
        CHECK(writeTextFile(sBackup / L"core.dll", "v1-core"), "13b-3. write backup core.dll");

#ifdef _WIN32
        HANDLE lockHandle = CreateFileW(lockedNewFile.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                        FILE_ATTRIBUTE_NORMAL, nullptr);
        CHECK(lockHandle != INVALID_HANDLE_VALUE, "13b-3. acquire exclusive Win32 lock on new_locked.dll");
#else
        ec.clear();
        fs::permissions(lockedDir, fs::perms::owner_read | fs::perms::owner_exec, fs::perm_options::replace, ec);
        CHECK(!ec, "13b-3. mark locked directory read-only on POSIX");
#endif

        const std::vector<TestChangedFile> changed = {
            {fs::path(L"core.dll"), true},
            {fs::path(L"locked") / L"new_locked.dll", false},
        };
        std::vector<std::wstring> logs;
        const bool ok = testRollbackFiles(sTarget, sBackup, changed, logs);

#ifdef _WIN32
        if (lockHandle != INVALID_HANDLE_VALUE) CloseHandle(lockHandle);
#else
        ec.clear();
        fs::permissions(lockedDir, fs::perms::owner_all, fs::perm_options::replace, ec);
#endif

        CHECK(!ok, "13b-3. locked newly added file triggers partial rollback failure (returns false)");
        CHECK(diagnosticStatusKey(ok) == "updater.err_rollback_partial",
              "13b-3. partial removal failure selects updater.err_rollback_partial");
        CHECK(readTextFile(sTarget / L"core.dll") == "v1-core",
              "13b-3. best-effort rollback still restores core.dll after removal failure");
        ec.clear();
        CHECK(fs::exists(lockedNewFile, ec), "13b-3. locked new_locked.dll still exists on disk");
        bool sawRemoveFailLog = false;
        for (const auto& entry : logs) {
            if (entry.find(L"回滚删除失败") != std::wstring::npos &&
                entry.find(L"new_locked.dll") != std::wstring::npos) {
                sawRemoveFailLog = true;
            }
        }
        CHECK(sawRemoveFailLog, "13b-3. diagnostic log explicitly records removal failure for new_locked.dll");
    }

    fs::remove_all(root, ec);
}

} // namespace

int main() {
    // 1. Cleartext HTTP rejection in production
    {
        CHECK(!isAllowedUpdateUrl(
                  L"http://github.com/Heiamer/DotIsle/releases/download/v5.6.3/LyricIsland-5.6.3-Portable.zip", false),
              "1. reject http://github.com in production");
        CHECK(!isAllowedUpdateUrl(L"http://api.gitcode.com/api/v5/repos/Heiamer/Dotisle/releases", false),
              "1. reject http://api.gitcode.com in production");
        CHECK(!isAllowedUpdateUrl(L"http://gitee.com/api/v5/repos/heiamer/abc/releases", false),
              "1. reject http://gitee.com in production");
        CHECK(!isAllowedUpdateUrl(L"http://127.0.0.1:8080/releases", false),
              "1. reject http://127.0.0.1 when test endpoint is not configured");
        CHECK(!isAllowedUpdateUrl(L"https://127.0.0.1:8443/releases", false),
              "1. reject https://127.0.0.1 when test endpoint is not configured");
        CHECK(!isAllowedUpdateUrl(L"ftp://github.com/Heiamer/DotIsle/releases", false), "1. reject non-HTTP(S) scheme");
    }

    // 2. Preserved http://127.0.0.1 loopback support when testEndpoint is active,
    //    while still blocking cleartext non-loopback hosts.
    {
        ParsedUpdateUrl parsed;
        CHECK(isAllowedUpdateUrl(L"http://127.0.0.1:18080/releases", true, &parsed),
              "2. allow http://127.0.0.1:<port> in test mode");
        CHECK(!parsed.isHttps && parsed.host == L"127.0.0.1" && parsed.port == 18080 && parsed.path == L"/releases",
              "2. parsed loopback components match");
        CHECK(!isAllowedUpdateUrl(L"http://github.com/Heiamer/DotIsle/releases", true),
              "2. reject cleartext non-loopback host even in test mode");
        CHECK(!isAllowedUpdateUrl(L"http://127.0.0.1:18080@evil.example/releases", true),
              "2. reject userinfo smuggling on loopback URL");
        CHECK(!isAllowedUpdateUrl(L"http://localhost:18080/releases", true),
              "2. reject non-127.0.0.1 hostname over HTTP in test mode");
    }

    // 3. Official mirror and CDN host allowlist
    {
        CHECK(isAllowedUpdateUrl(L"https://api.github.com/repos/Heiamer/DotIsle/releases?per_page=10", false),
              "3. allow api.github.com");
        CHECK(isAllowedUpdateUrl(
                  L"https://github.com/Heiamer/DotIsle/releases/download/v5.6.3/LyricIsland-5.6.3-Portable.zip", false),
              "3. allow github.com");
        CHECK(isAllowedUpdateUrl(
                  L"https://objects.githubusercontent.com/github-production-release-asset-2e65be/test.zip", false),
              "3. allow objects.githubusercontent.com");
        CHECK(isAllowedUpdateUrl(
                  L"https://release-assets.githubusercontent.com/github-production-release-asset/test.zip", false),
              "3. allow release-assets.githubusercontent.com");
        CHECK(isAllowedUpdateUrl(L"https://api.gitcode.com/api/v5/repos/Heiamer/Dotisle/releases", false),
              "3. allow api.gitcode.com");
        CHECK(
            isAllowedUpdateUrl(
                L"https://gitcode.com/Heiamer/Dotisle/releases/download/v5.6.3/LyricIsland-5.6.3-Portable.zip", false),
            "3. allow gitcode.com");
        CHECK(isAllowedUpdateUrl(L"https://gitee.com/api/v5/repos/heiamer/abc/releases", false), "3. allow gitee.com");
        CHECK(isAllowedUpdateUrl(L"https://foruda.gitee.com/attach_file/test.zip", false), "3. allow foruda.gitee.com");
        CHECK(isAllowedUpdateUrl(L"HTTPS://Objects.GitHubUserContent.com./asset.zip", false),
              "3. normalize uppercase host and trailing dot");
    }

    // 4. Disallowed download hosts and authority tricks
    {
        CHECK(!isAllowedUpdateUrl(L"https://evil.example.com/LyricIsland-5.6.3-Portable.zip", false),
              "4. reject arbitrary host");
        CHECK(!isAllowedUpdateUrl(L"https://github.com.evil.example/LyricIsland-5.6.3-Portable.zip", false),
              "4. reject suffix-spoofed host");
        CHECK(!isAllowedUpdateUrl(L"https://evil-github.com/LyricIsland-5.6.3-Portable.zip", false),
              "4. reject prefix-spoofed host");
        CHECK(!isAllowedUpdateUrl(L"https://github.com@evil.example/LyricIsland-5.6.3-Portable.zip", false),
              "4. reject userinfo in HTTPS URL");
        CHECK(!isAllowedUpdateUrl(L"https://github.com\\@evil.example/a", false), "4. reject backslash in authority");
        CHECK(!isAllowedUpdateUrl(L"https://evil.example.com/LyricIsland-5.6.3-Portable.zip", true),
              "4. reject arbitrary host even in test mode");
    }

    // 5. Redirect policy: allow HTTPS->HTTPS to allowlisted CDN, block HTTPS->HTTP downgrade and evil host
    {
        CHECK(isAllowedRedirect(
                  L"https://github.com/Heiamer/DotIsle/releases/download/v5.6.3/LyricIsland-5.6.3-Portable.zip",
                  L"https://objects.githubusercontent.com/github-production-release-asset/foo", false),
              "5. allow HTTPS redirect from github.com to objects.githubusercontent.com");
        CHECK(!isAllowedRedirect(
                  L"https://github.com/Heiamer/DotIsle/releases/download/v5.6.3/LyricIsland-5.6.3-Portable.zip",
                  L"http://objects.githubusercontent.com/github-production-release-asset/foo", false),
              "5. reject HTTPS-to-HTTP downgrade redirect in production");
        CHECK(!isAllowedRedirect(L"https://127.0.0.1:8443/package", L"http://127.0.0.1:8080/package", true),
              "5. reject HTTPS-to-HTTP downgrade redirect even in test mode");
        CHECK(!isAllowedRedirect(
                  L"https://github.com/Heiamer/DotIsle/releases/download/v5.6.3/LyricIsland-5.6.3-Portable.zip",
                  L"https://attacker.example/payload.zip", false),
              "5. reject HTTPS redirect to disallowed host");
        CHECK(isAllowedRedirect(L"http://127.0.0.1:18080/package", L"http://127.0.0.1:18080/package-final", true),
              "5. allow loopback-to-loopback redirect in test mode");
        CHECK(!isAllowedRedirect(L"http://127.0.0.1:18080/package", L"http://attacker.example/package", true),
              "5. reject loopback redirect to external host in test mode");
    }

    // 6. Detached signature parsing & key-rotation slot selection
    const std::string sampleManifest =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  LyricIsland-5.6.3-Portable.zip\n";
    const std::string primaryHex = "8021c00d05291734b25856d2dbf10ad38731138a7426539dad92815f173118f0"
                                   "675a8d327bec404a3dcfad662c70ce0fa75796f234f83ea4fbc605a8671e7e04";
    const std::string nextHex = "fcd09269fbbd84a943a312bc2c706f82e1b9419b14123829963f5057357628dd"
                                "800f859588775447f8465a9043d718c367fc6362159acdbe1dcb664e3b9ebde2";
    const std::string sigPrimary =
        "dotisle-sig-v1\n"
        "alg=ecdsa-p256-sha256\n"
        "key=dotisle-test-primary\n"
        "sig=bpgKAh6DnJrwbkmaUlEohAkCqy0JbmKcrkSTIHrGtZCFFFUS7mHkmXhCznDlkgpT/p4oUQYzaBoScKr1oEyn7w==\n";
    const std::string sigNext =
        "dotisle-sig-v1\r\n"
        "alg=ecdsa-p256-sha256\r\n"
        "key=dotisle-test-next\r\n"
        "sig=8uVTKzXZg2NzU8yqOkIYzr1+ys80F8/PdLExkSoqcXyyVoPFsEndWpjDgtagzE1jfETqPJSoIRgGRDU4+gfo8Q==\r\n";

    {
        DetachedSignature parsed;
        CHECK(parseDetachedSignature(sigPrimary, parsed), "6. parse valid LF detached signature");
        CHECK(parsed.keyId == "dotisle-test-primary", "6. keyId matches");
        CHECK(parseDetachedSignature(sigNext, parsed), "6. parse valid CRLF detached signature");
        CHECK(parsed.keyId == "dotisle-test-next", "6. rollover keyId matches");

        CHECK(!parseDetachedSignature("", parsed), "6. reject empty signature");
        CHECK(!parseDetachedSignature("bad-header\nalg=ecdsa-p256-sha256\nkey=k\nsig=AAAA\n", parsed),
              "6. reject wrong header");
        CHECK(!parseDetachedSignature("dotisle-sig-v1\nalg=rsa-pkcs1\nkey=k\nsig=AAAA\n", parsed),
              "6. reject unsupported alg");
        CHECK(!parseDetachedSignature("dotisle-sig-v1\nalg=ecdsa-p256-sha256\nkey=k\nsig=not-base64!!\n", parsed),
              "6. reject invalid base64");
        CHECK(!parseDetachedSignature("dotisle-sig-v1\nalg=ecdsa-p256-sha256\nkey=k\nsig=AAAA\n", parsed),
              "6. reject non-64-byte signature");

        // Manifest SHA-256 extraction
        CHECK(extractShaForAssetUtf8(sampleManifest, "LyricIsland-5.6.3-Portable.zip") ==
                  "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef",
              "6. extract SHA-256 for matching asset");
        CHECK(extractShaForAssetUtf8(sampleManifest, "Other.zip").empty(), "6. return empty for missing asset");

        // Key-rotation slot ordering and inactive slot filtering
        CHECK(isPinnedKeyActive(kPinnedManifestKeys[0]), "6. primary pinned key slot is active");
        CHECK(!isPinnedKeyActive(kPinnedManifestKeys[1]), "6. default rollover slot is inactive");
        const auto defaultKeys = selectVerificationKeys("dotisle-ota-2026-primary", kPinnedManifestKeys);
        CHECK(defaultKeys.size() == 1 && defaultKeys[0].keyId == "dotisle-ota-2026-primary",
              "6. only active pinned slot returned when rollover slot is zero");

        std::vector<uint8_t> nextBytes;
        CHECK(decodeHexBytes(nextHex, nextBytes) && nextBytes.size() == 64, "6. decode rollover pubkey hex");
        std::array<PinnedPublicKey, 2> rolloverPinned = kPinnedManifestKeys;
        rolloverPinned[0].keyId = "dotisle-test-primary";
        rolloverPinned[1].keyId = "dotisle-test-next";
        std::copy_n(nextBytes.begin(), 64, rolloverPinned[1].xy.begin());

        const auto ordered = selectVerificationKeys("dotisle-test-next", rolloverPinned);
        CHECK(ordered.size() == 2 && ordered[0].keyId == "dotisle-test-next" &&
                  ordered[1].keyId == "dotisle-test-primary",
              "6. matching rollover keyId prioritized first with fallback to primary");

        CHECK(selectVerificationKeys("any", kPinnedManifestKeys, "not-valid-hex").empty(),
              "6. invalid test public key hex fails closed");
        const auto testKeys = selectVerificationKeys("any", kPinnedManifestKeys, primaryHex);
        CHECK(testKeys.size() == 1 && testKeys[0].keyId == "dotisle-test-key",
              "6. valid test public key override returns only the test key");
    }

#ifdef _WIN32
    // 7. Live Windows CNG BCrypt ECDSA P-256 verification (primary, rollover, tampered)
    {
        std::vector<uint8_t> nextBytes;
        CHECK(decodeHexBytes(nextHex, nextBytes) && nextBytes.size() == 64, "7. decode next pubkey");
        std::array<PinnedPublicKey, 2> rolloverPinned = kPinnedManifestKeys;
        rolloverPinned[0].keyId = "dotisle-test-primary";
        rolloverPinned[1].keyId = "dotisle-test-next";
        std::copy_n(nextBytes.begin(), 64, rolloverPinned[1].xy.begin());

        CHECK(verifyManifestSignature(sampleManifest, sigPrimary, {}, rolloverPinned),
              "7. BCrypt verifies valid signature with primary pinned key");
        CHECK(verifyManifestSignature(sampleManifest, sigNext, {}, rolloverPinned),
              "7. BCrypt verifies valid signature with rollover pinned key");
        CHECK(verifyManifestSignature(sampleManifest, sigPrimary, primaryHex),
              "7. BCrypt verifies valid signature with test public key override");
        CHECK(!verifyManifestSignature(sampleManifest, sigPrimary, nextHex),
              "7. BCrypt rejects signature signed by different key");

        const std::string tamperedManifest =
            "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff  LyricIsland-5.6.3-Portable.zip\n";
        CHECK(!verifyManifestSignature(tamperedManifest, sigPrimary, primaryHex),
              "7. BCrypt rejects tampered manifest");

        std::string tamperedSig = sigPrimary;
        const size_t sigPos = tamperedSig.find("sig=");
        tamperedSig[sigPos + 4] = (tamperedSig[sigPos + 4] == 'A') ? 'B' : 'A';
        CHECK(!verifyManifestSignature(sampleManifest, tamperedSig, primaryHex),
              "7. BCrypt rejects tampered signature");
    }
#endif

    // 8-12. Version tag allowlist, path containment, arg escaping, compile-time test-hook gating, and pipe validation
    testValidVersionTags();
    testInvalidVersionTags();
    testDirectChildPathContainment();
    testQuoteWindowsArgAndRoundTrip();
    testCompileTimeTestHookGating(sampleManifest, nextHex, sigNext);
    testPipeNameValidation();
    testTempUpdaterCopyAndRollbackStatus();

    if (g_failures > 0) {
        std::fprintf(stderr, "updater_security_test FAILED (%d failures)\n", g_failures);
        return 1;
    }
    std::printf("updater_security_test PASSED\n");
    return 0;
}
