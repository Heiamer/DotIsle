#include "extensions_parser.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

int g_failures = 0;

void checkImpl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] extensions_loader_test.cpp:%d: %s\n", line, expr);
        ++g_failures;
    }
}

#define CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __LINE__)

void testIconSpecValid() {
    using namespace island::extensions_parser;

    // Empty and builtin icon names.
    CHECK(iconSpecValid(L""));
    CHECK(iconSpecValid(L"check"));
    CHECK(iconSpecValid(L"builtin:rocket"));
    CHECK(!iconSpecValid(L"builtin:not-a-real-icon"));

    // Valid data:image/...;base64 URIs.
    CHECK(iconSpecValid(L"data:image/png;base64,iVBORw0KGgoAAAANSUhEUg=="));
    CHECK(iconSpecValid(L"data:image/jpeg;base64,AAAA\r\nBBBB"));
    CHECK(iconSpecValid(L"data:image/x-icon;base64,AAABAAE="));

    // Disallowed MIME types (e.g. SVG), missing comma, empty payload, illegal base64 chars, oversized URI.
    CHECK(!iconSpecValid(L"data:image/svg+xml;base64,PHN2Zz4="));
    CHECK(!iconSpecValid(L"data:image/png;base64"));
    CHECK(!iconSpecValid(L"data:image/png;base64,"));
    CHECK(!iconSpecValid(L"data:image/png,raw-not-base64"));
    CHECK(!iconSpecValid(L"data:image/png;base64,invalid!@#chars"));
    CHECK(!iconSpecValid(L"https://example.com/icon.png"));
    CHECK(!iconSpecValid(L"javascript:alert(1)"));

    const std::wstring oversized = L"data:image/png;base64," + std::wstring(40001u, L'A');
    CHECK(!iconSpecValid(oversized));

    // Non-existent local path or disallowed extension must fail.
    CHECK(!iconSpecValid(L"C:\\nonexistent\\icon.png"));
    CHECK(!iconSpecValid(L"C:\\Windows\\System32\\cmd.exe"));
    CHECK(!iconSpecValid(L"..\\relative\\icon.png"));
}

void testIdentifiersAndBindings() {
    using namespace island::extensions_parser;
    CHECK(identifier(L"com.dotisle.demo-1"));
    CHECK(!identifier(L""));
    CHECK(!identifier(L".leading"));
    CHECK(!identifier(L"trailing."));
    CHECK(!identifier(L"a..b"));
    CHECK(!identifier(L"UPPER"));
    CHECK(!identifier(std::wstring(65u, L'a')));

    CHECK(bindingValid(L"metrics.cpu_usage.v1"));
    CHECK(!bindingValid(L""));
    CHECK(!bindingValid(L"a..b"));
    CHECK(!bindingValid(L"bad-char"));
}

void testRegistryLoader() {
    using namespace island::extensions_parser;
    const auto baseDir = std::filesystem::temp_directory_path() / "dotisle_extensions_loader_test";
    std::error_code ec;
    std::filesystem::remove_all(baseDir, ec);

    // 1. Missing directory / missing extensions-v1.json -> ok=true, filePresent=false, 0 entries.
    const auto missingRes = loadExtensionsRegistry(baseDir / "does_not_exist");
    CHECK(missingRes.ok && !missingRes.filePresent && missingRes.entries.empty());

    // 2. Valid extensions-v1.json with UTF-8 BOM.
    std::filesystem::create_directories(baseDir, ec);
    {
        std::ofstream f(baseDir / "extensions-v1.json", std::ios::binary | std::ios::trunc);
        f << "\xEF\xBB\xBF" << R"({"plugins":[{"id":"com.example.clock","path":"C:\\Plugins\\Clock","enabled":true},)"
          << R"({"id":"com.example.notes","path":"D:/Plugins/Notes","enabled":false}]})";
    }
    const auto okRes = loadExtensionsRegistry(baseDir);
    CHECK(okRes.ok && okRes.filePresent && okRes.entries.size() == 2u);
    CHECK(okRes.entries[0].id == L"com.example.clock" && okRes.entries[0].enabled);
    CHECK(okRes.entries[1].id == L"com.example.notes" && !okRes.entries[1].enabled);

    // 3. Corrupted JSON.
    {
        std::ofstream f(baseDir / "extensions-v1.json", std::ios::binary | std::ios::trunc);
        f << "{not valid json";
    }
    const auto badJsonRes = loadExtensionsRegistry(baseDir);
    CHECK(!badJsonRes.ok && badJsonRes.entries.empty() && !badJsonRes.error.empty());

    // 4. Duplicate plugin IDs must be rejected.
    {
        std::ofstream f(baseDir / "extensions-v1.json", std::ios::binary | std::ios::trunc);
        f << R"({"plugins":[{"id":"dup.id","path":"C:\\A","enabled":true},{"id":"dup.id","path":"C:\\B","enabled":false}]})";
    }
    const auto dupRes = loadExtensionsRegistry(baseDir);
    CHECK(!dupRes.ok && dupRes.entries.empty());

    // 5. Invalid relative path in registry must be rejected.
    {
        std::ofstream f(baseDir / "extensions-v1.json", std::ios::binary | std::ios::trunc);
        f << R"({"plugins":[{"id":"bad.path","path":"..\\relative","enabled":true}]})";
    }
    const auto badPathRes = loadExtensionsRegistry(baseDir);
    CHECK(!badPathRes.ok && badPathRes.entries.empty());

    // 6. Chinese (UTF-8 multi-byte) path in extensions-v1.json must decode accurately without mojibake.
    {
        std::ofstream f(baseDir / "extensions-v1.json", std::ios::binary | std::ios::trunc);
        f << R"({"plugins":[{"id":"com.dotisle.cn","path":"C:\\)"
          << "\xE6\x8F\x92\xE4\xBB\xB6\\\\\xE7\x82\xB9\xE5\xB1\xBF\xE5\xB7\xA5\xE5\x85\xB7" << R"(","enabled":true}]})";
    }
    const auto cnRes = loadExtensionsRegistry(baseDir);
    CHECK(cnRes.ok && cnRes.filePresent && cnRes.entries.size() == 1u);
    CHECK(cnRes.entries[0].id == L"com.dotisle.cn");
    CHECK(cnRes.entries[0].path == L"C:\\插件\\点屿工具");
    CHECK(cnRes.entries[0].enabled);

    // 7. utf8ToWide handles 4-byte emoji (UTF-16 surrogate pair / UTF-32) and replaces invalid sequences safely.
    const std::wstring emoji = utf8ToWide("\xF0\x9F\x8E\xB5");
    if constexpr (sizeof(wchar_t) == 2) {
        CHECK(emoji.size() == 2u && emoji[0] == static_cast<wchar_t>(0xD83Du) &&
              emoji[1] == static_cast<wchar_t>(0xDFB5u));
    } else {
        CHECK(emoji.size() == 1u && emoji[0] == static_cast<wchar_t>(0x1F3B5u));
    }
    const std::wstring badUtf8 = utf8ToWide(std::string_view("\xFF\xFE"
                                                             "ok",
                                                             4u));
    CHECK(badUtf8 == L"\uFFFD\uFFFDok");

    std::filesystem::remove_all(baseDir, ec);
}

} // namespace

int main() {
    testIconSpecValid();
    testIdentifiersAndBindings();
    testRegistryLoader();
    if (g_failures != 0) {
        std::fprintf(stderr, "extensions_loader_test: %d failure(s)\n", g_failures);
        return 1;
    }
    std::puts("extensions_loader_test: PASS");
    return 0;
}
