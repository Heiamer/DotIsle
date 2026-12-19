#include "updater_security.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace {

int g_failures = 0;

#define CHECK(cond, msg)                                                     \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, (msg));   \
            ++g_failures;                                                    \
        }                                                                    \
    } while (0)

// Faithful implementation of Windows CommandLineToArgvW argument parsing
// (argv[1..] rules, where backslashes before quotes are special) for round-trip testing.
std::vector<std::wstring> parseWindowsArgs(std::wstring_view cmdLine) {
    std::vector<std::wstring> args;
    std::size_t i = 0;
    const std::size_t n = cmdLine.size();

    while (i < n) {
        while (i < n && (cmdLine[i] == L' ' || cmdLine[i] == L'\t')) ++i;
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
    CHECK(island::isValidVersionTag(L"5.6.2"), "stable version 5.6.2");
    CHECK(island::isValidVersionTag(L"0.0.0"), "zero version 0.0.0");
    CHECK(island::isValidVersionTag(L"10.20.300"), "multi-digit stable version");
    CHECK(island::isValidVersionTag(L"5.7.0-rc1"), "prerelease 5.7.0-rc1");
    CHECK(island::isValidVersionTag(L"5.7.0-beta.1"), "prerelease with dot 5.7.0-beta.1");
    CHECK(island::isValidVersionTag(L"5.7.0-Alpha.2.RC3"), "prerelease mixed case and dots");

    const std::wstring exact32 = L"1.2.3-" + std::wstring(26, L'a');
    CHECK(exact32.size() == 32, "exact 32-char setup");
    CHECK(island::isValidVersionTag(exact32), "exact 32-char version accepted");
}

void testInvalidVersionTags() {
    CHECK(!island::isValidVersionTag(L""), "empty version rejected");
    CHECK(!island::isValidVersionTag(L"5.6"), "missing patch rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2.1"), "four numeric segments rejected");
    CHECK(!island::isValidVersionTag(L"v5.6.2"), "leading v rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2-"), "empty prerelease rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2-.rc1"), "leading dot in prerelease rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2-rc1."), "trailing dot in prerelease rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2-rc..1"), "consecutive dots in prerelease rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2-.."), "parent segment in prerelease rejected");
    CHECK(!island::isValidVersionTag(L".."), "bare parent segment rejected");
    CHECK(!island::isValidVersionTag(L".1.2"), "leading dot rejected");
    CHECK(!island::isValidVersionTag(L"1..2"), "empty minor rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2/../evil"), "forward slash traversal rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2\\..\\evil"), "backslash traversal rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2/evil"), "forward slash rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2\\evil"), "backslash rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2\\"), "trailing backslash rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2\" --target C:\\evil"), "quote injection rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2'"), "single quote rejected");
    CHECK(!island::isValidVersionTag(L" 5.6.2"), "leading space rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2 "), "trailing space rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2 -rc1"), "embedded space rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2\t"), "tab rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2\n"), "newline rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2-rc_1"), "underscore rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2-rc-1"), "second hyphen rejected");
    CHECK(!island::isValidVersionTag(L"5.6.2:stream"), "colon rejected");

    const std::wstring over32 = L"1.2.3-" + std::wstring(27, L'a');
    CHECK(over32.size() == 33, "over 32-char setup");
    CHECK(!island::isValidVersionTag(over32), "33-char version rejected");

    const std::wstring withNul(L"5.6.2\0evil", 10);
    CHECK(!island::isValidVersionTag(withNul), "embedded NUL rejected");
}

void testDirectChildPathContainment() {
    namespace fs = std::filesystem;
    const fs::path base = fs::path(L"/tmp/dotisle/cache");
    const fs::path baseSlash = fs::path(L"/tmp/dotisle/cache/");

    CHECK(island::isDirectChildPath(base, base / L"DotIsle-5.6.2-update.zip"), "valid direct child file");
    CHECK(island::isDirectChildPath(baseSlash, baseSlash / L"stage-5.7.0-rc1"), "valid direct child with trailing slash on base");
    CHECK(!island::isDirectChildPath(base, base / L"../evil.zip"), "parent traversal rejected");
    CHECK(!island::isDirectChildPath(base, base / L"sub" / L"nested.zip"), "nested grandchild rejected");
    CHECK(!island::isDirectChildPath(base, base), "same directory rejected");
    CHECK(!island::isDirectChildPath(base, base / L"."), "dot child rejected");
    CHECK(!island::isDirectChildPath(base, base / L".."), "dotdot child rejected");
    CHECK(!island::isDirectChildPath(base, base / L"..\\evil.zip"), "backslash traversal in filename rejected");
    CHECK(!island::isDirectChildPath(base, base / L"pkg.zip:ads"), "colon ADS in filename rejected");
    CHECK(!island::isDirectChildPath(base, fs::path(L"/tmp/other/file.zip")), "unrelated directory rejected");
    CHECK(!island::isDirectChildPath(fs::path(), fs::path(L"stage-5.6.2")), "empty base rejected");
    CHECK(!island::isDirectChildPath(base, fs::path()), "empty candidate rejected");
}

void testQuoteWindowsArgAndRoundTrip() {
    CHECK(island::quoteWindowsArg(L"5.6.2") == L"5.6.2", "simple version unquoted");
    CHECK(island::quoteWindowsArg(L"--apply") == L"--apply", "simple flag unquoted");
    CHECK(island::quoteWindowsArg(L"") == L"\"\"", "empty arg quoted");
    CHECK(island::quoteWindowsArg(L"C:\\DotIsle\\") == L"C:\\DotIsle\\", "simple Windows dir with trailing backslash preserved");
    CHECK(island::quoteWindowsArg(L"C:\\Program Files\\DotIsle\\") == L"\"C:\\Program Files\\DotIsle\\\\\"",
          "spaced Windows dir with trailing backslash doubled");
    CHECK(island::quoteWindowsArg(L"C:\\Program Files\\DotIsle\\\\") == L"\"C:\\Program Files\\DotIsle\\\\\\\\\"",
          "spaced Windows dir with double trailing backslash quadrupled");
    CHECK(island::quoteWindowsArg(L"a\"b") == L"\"a\\\"b\"", "embedded quote escaped");
    CHECK(island::quoteWindowsArg(L"a\\\"b") == L"\"a\\\\\\\"b\"", "backslash before quote doubled and quote escaped");
    CHECK(island::quoteWindowsArg(L"a\\\\\"b") == L"\"a\\\\\\\\\\\"b\"", "two backslashes before quote quadrupled and quote escaped");
    CHECK(island::quoteWindowsArg(L"hello\\ \"world\"") == L"\"hello\\ \\\"world\\\"\"",
          "backslash not before quote stays single");

    // Round-trip verification for realistic updater and tar command lines + adversarial edge cases.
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
    CHECK(parsed.size() == vectors.size(), "round-trip arg count matches");
    if (parsed.size() == vectors.size()) {
        for (std::size_t i = 0; i < vectors.size(); ++i) {
            CHECK(parsed[i] == vectors[i], "round-trip arg matches exact original");
        }
    }

    const std::wstring joined = island::joinWindowsArgs({
        L"C:\\Windows\\System32\\tar.exe",
        L"-xf", L"C:\\My Dir\\pkg.zip",
        L"-C", L"C:\\My Dir\\stage-5.6.2\\",
    });
    const auto tarParsed = parseWindowsArgs(joined);
    CHECK(tarParsed.size() == 5, "joinWindowsArgs tar arg count");
    if (tarParsed.size() == 5) {
        CHECK(tarParsed[0] == L"C:\\Windows\\System32\\tar.exe", "tar exe");
        CHECK(tarParsed[1] == L"-xf", "tar -xf");
        CHECK(tarParsed[2] == L"C:\\My Dir\\pkg.zip", "tar package path");
        CHECK(tarParsed[3] == L"-C", "tar -C");
        CHECK(tarParsed[4] == L"C:\\My Dir\\stage-5.6.2\\", "tar stage path with trailing backslash");
    }
}

} // namespace

int main() {
    testValidVersionTags();
    testInvalidVersionTags();
    testDirectChildPathContainment();
    testQuoteWindowsArgAndRoundTrip();

    if (g_failures == 0) {
        std::puts("[PASS] All updater security checks passed.");
        return 0;
    }
    std::fprintf(stderr, "[SUMMARY] %d check(s) failed.\n", g_failures);
    return 1;
}
