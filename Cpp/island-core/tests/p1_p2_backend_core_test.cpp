#include "calendar_sync.h"
#include "clipboard_core.h"
#include "expanded_card_dispatch_core.h"
#include "file_shelf_core.h"
#include "hotkey_engine.h"
#include "settings_merge.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

int g_failures = 0;

#define CHECK(cond)                                                          \
  do {                                                                       \
    if (!(cond)) {                                                           \
      std::fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      ++g_failures;                                                          \
    }                                                                        \
  } while (0)

std::vector<uint8_t> makeValidDib(uint32_t width, uint32_t height, uint16_t bpp = 32) {
  const uint32_t headerSize = 40;
  const uint64_t rowBytes = ((static_cast<uint64_t>(width) * bpp + 31u) / 32u) * 4u;
  const uint64_t pixelBytes = rowBytes * height;
  std::vector<uint8_t> dib(headerSize + pixelBytes, 0);
  auto writeU32 = [&](size_t off, uint32_t v) {
    dib[off] = static_cast<uint8_t>(v & 0xFFu);
    dib[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    dib[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    dib[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
  };
  auto writeU16 = [&](size_t off, uint16_t v) {
    dib[off] = static_cast<uint8_t>(v & 0xFFu);
    dib[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
  };
  writeU32(0, headerSize);
  writeU32(4, width);
  writeU32(8, height);
  writeU16(12, 1);    // planes
  writeU16(14, bpp);  // bitCount
  writeU32(16, 0);    // BI_RGB
  writeU32(20, static_cast<uint32_t>(pixelBytes));
  for (size_t i = headerSize; i < dib.size(); ++i) {
    dib[i] = static_cast<uint8_t>((i * 31u) & 0xFFu);
  }
  return dib;
}

void testClipboardCoreBlacklistAndMultimodal() {
  using namespace island::clipboard_core;

  // 1. Default password manager blacklist & custom process normalization
  CHECK(normalizeProcessName("C:\\Program Files\\1Password\\1Password.exe") == "1password.exe");
  CHECK(normalizeProcessName("  /usr/bin/KeePassXC  ") == "keepassxc");
  CHECK(isProcessBlacklisted("KeePass.exe", {}));
  CHECK(isProcessBlacklisted("C:\\Tools\\Bitwarden.exe", {}));
  CHECK(isProcessBlacklisted("enpass", {}));
  CHECK(!isProcessBlacklisted("notepad.exe", {}));
  CHECK(isProcessBlacklisted("C:\\Work\\MyVault.exe", {"myvault"}));

  // 2. Valid DIB -> BMP -> DIB round-trip + stable hash
  const auto dib = makeValidDib(4, 3, 32);
  const auto parsed = parseDibBuffer(dib.data(), dib.size());
  CHECK(parsed.valid);
  CHECK(parsed.width == 4 && parsed.height == 3 && parsed.bitCount == 32);
  CHECK(!parsed.hash.empty());

  std::vector<uint8_t> bmp;
  CHECK(buildBmpFromDib(dib.data(), dib.size(), bmp));
  CHECK(bmp.size() == 14 + dib.size());
  CHECK(bmp[0] == 'B' && bmp[1] == 'M');
  std::vector<uint8_t> roundTripDib;
  CHECK(extractDibFromBmp(bmp.data(), bmp.size(), roundTripDib));
  CHECK(roundTripDib == dib);

  // 3. Adversarial DIB rejection: truncated, zero dims, integer overflow dims
  CHECK(!parseDibBuffer(nullptr, 0).valid);
  CHECK(!parseDibBuffer(dib.data(), 12).valid);
  auto badDimDib = dib;
  badDimDib[4] = 0xFF; badDimDib[5] = 0xFF; badDimDib[6] = 0xFF; badDimDib[7] = 0x7F;
  badDimDib[8] = 0xFF; badDimDib[9] = 0xFF; badDimDib[10] = 0xFF; badDimDib[11] = 0x7F;
  CHECK(!parseDibBuffer(badDimDib.data(), badDimDib.size()).valid);
  std::vector<uint8_t> badBmp;
  CHECK(!buildBmpFromDib(badDimDib.data(), badDimDib.size(), badBmp));
  CHECK(badBmp.empty());

  // 4. File list sanitization & search matching
  const auto files = sanitizeFileList({"  C:\\a\\b.txt ", "C:\\a\\b.txt", "", "C:\\a\\c.png"});
  CHECK(files.size() == 2);
  CHECK(files[0] == "C:\\a\\b.txt");
  CHECK(files[1] == "C:\\a\\c.png");

  SearchableEntry textEntry;
  textEntry.kind = "text";
  textEntry.text = "Meeting Notes 2026";
  textEntry.preview = "meeting notes";
  CHECK(matchesSearchQuery(textEntry, SearchQuery{"notes", "text", false, 50, 0}));
  CHECK(!matchesSearchQuery(textEntry, SearchQuery{"notes", "image", false, 50, 0}));

  SearchableEntry fileEntry;
  fileEntry.kind = "files";
  fileEntry.preview = "report.pdf";
  fileEntry.files = {"C:\\Docs\\report.pdf"};
  CHECK(matchesSearchQuery(fileEntry, SearchQuery{"REPORT", "all", false, 50, 0}));
}

void testFileShelfCoreTtlMissingAndHDrop() {
  using namespace island::file_shelf_core;

  // 1. TTL clamp & real-timestamp expiration (0 disables TTL)
  CHECK(clampTtlHours(-5) == 0);
  CHECK(clampTtlHours(0) == 0);
  CHECK(clampTtlHours(24) == 24);
  CHECK(clampTtlHours(9999) == kMaxTtlHours);

  const int64_t nowSec = 1781514000LL;
  CHECK(!isItemExpired(nowSec - 10LL * 3600LL, nowSec, 0));
  CHECK(!isItemExpired(nowSec - 2LL * 3600LL, nowSec, 4));
  CHECK(isItemExpired(nowSec - 4LL * 3600LL, nowSec, 4));
  CHECK(!isItemExpired(0, nowSec, 4));  // invalid/missing timestamp never fabricates expiry

  std::vector<ShelfMeta> items = {
      {"id-fresh", nowSec - 10, false},
      {"id-expired", nowSec - 5LL * 3600LL, false},
      {"id-missing", nowSec - 10, true},
  };
  const auto expired = collectExpiredIds(items, nowSec, 4);
  CHECK(expired.size() == 1 && expired[0] == "id-expired");
  const auto missing = collectMissingIds(items);
  CHECK(missing.size() == 1 && missing[0] == "id-missing");

  // 2. CF_HDROP DROPFILES binary round-trip (UTF-16LE + double NUL)
  const std::vector<std::u16string> paths = {
      u"C:\\Users\\Demo\\report.pdf",
      u"D:\\Work\\notes.txt",
  };
  const auto payload = buildHDropPayloadBytes(paths);
  CHECK(payload.size() > 20);
  std::vector<std::u16string> decoded;
  CHECK(parseHDropPayloadBytes(payload.data(), payload.size(), decoded));
  CHECK(decoded == paths);

  // Corrupted / truncated DROPFILES rejected cleanly
  std::vector<std::u16string> badDecoded;
  CHECK(!parseHDropPayloadBytes(payload.data(), 10, badDecoded));
  CHECK(buildHDropPayloadBytes({}).empty());
}

void testCalendarTestSourceDryRunStages() {
  using namespace island::calendar;
  const int64_t nowSec = 1781514000;  // 2026-06-15 09:00:00Z

  auto makeSource = [](std::string id, std::string name, std::string url, SourceKind kind) {
    CalendarSource src;
    src.id = std::move(id);
    src.name = std::move(name);
    src.url = std::move(url);
    src.kind = kind;
    src.enabled = true;
    return src;
  };

  auto okDns = [](const std::string&, std::string*) -> std::vector<std::string> {
    return {"93.184.216.34"};
  };
  auto noopHttp = [](const std::string&, const ParsedUrl&, const std::string&,
                     const std::vector<std::pair<std::string, std::string>>&, const std::string&, size_t) {
    return HttpResponse{200, "", "", ""};
  };

  // 1. Invalid URL -> fails at config stage
  {
    auto src = makeSource("s1", "Bad", "http://example.com/a.ics", SourceKind::Ics);
    auto r = testCalendarSourceDryRun(src, "", nowSec, okDns, noopHttp);
    CHECK(!r.ok);
    CHECK(r.stage == "config");
    CHECK(!r.message.empty() && !r.remediation.empty());
  }

  // 2. SSRF private IP in DNS -> fails at dns stage
  {
    auto src = makeSource("s2", "SSRF", "https://rebind.example.com/a.ics", SourceKind::Ics);
    auto badDns = [](const std::string&, std::string*) -> std::vector<std::string> {
      return {"169.254.169.254"};
    };
    auto r = testCalendarSourceDryRun(src, "", nowSec, badDns, noopHttp);
    CHECK(!r.ok);
    CHECK(r.stage == "dns");
    CHECK(r.code == "ssrf_blocked");
  }

  // 3. TLS certificate error -> fails at tls stage
  {
    auto src = makeSource("s3", "BadTLS", "https://cal.example.com/a.ics", SourceKind::Ics);
    auto tlsHttp = [](const std::string&, const ParsedUrl&, const std::string&,
                      const std::vector<std::pair<std::string, std::string>>&, const std::string&, size_t) {
      return HttpResponse{0, "", "", "TLS 证书校验失败 (ERROR_WINHTTP_SECURE_FAILURE)"};
    };
    auto r = testCalendarSourceDryRun(src, "", nowSec, okDns, tlsHttp);
    CHECK(!r.ok);
    CHECK(r.stage == "tls");
  }

  // 4. HTTP 401 -> fails at auth stage
  {
    auto src = makeSource("s4", "AuthFail", "https://caldav.example.com/dav/", SourceKind::CalDav);
    auto authHttp = [](const std::string&, const ParsedUrl&, const std::string&,
                       const std::vector<std::pair<std::string, std::string>>&, const std::string&, size_t) {
      return HttpResponse{401, "", "", ""};
    };
    auto r = testCalendarSourceDryRun(src, "Basic dXNlcjp3cm9uZw==", nowSec, okDns, authHttp);
    CHECK(!r.ok);
    CHECK(r.stage == "auth");
    CHECK(r.httpStatus == 401);
  }

  // 5. Corrupted ICS -> fails at parse stage
  {
    auto src = makeSource("s5", "CorruptICS", "https://cal.example.com/bad.ics", SourceKind::Ics);
    auto badIcsHttp = [](const std::string&, const ParsedUrl&, const std::string&,
                         const std::vector<std::pair<std::string, std::string>>&, const std::string&, size_t) {
      return HttpResponse{200, "<html>not a calendar</html>", "", ""};
    };
    auto r = testCalendarSourceDryRun(src, "", nowSec, okDns, badIcsHttp);
    CHECK(!r.ok);
    CHECK(r.stage == "parse");
    CHECK(r.httpStatus == 200);
  }

  // 6. Valid ICS -> succeeds with all stages passed and accurate eventCount
  {
    auto src = makeSource("s6", "GoodICS", "https://cal.example.com/good.ics", SourceKind::Ics);
    const std::string validIcs =
        "BEGIN:VCALENDAR\r\nVERSION:2.0\r\n"
        "BEGIN:VEVENT\r\nUID:dry-1\r\nSUMMARY:Sync\r\nDTSTART:20260615T091500Z\r\nDTEND:20260615T094500Z\r\nEND:VEVENT\r\n"
        "END:VCALENDAR\r\n";
    auto goodHttp = [&](const std::string&, const ParsedUrl&, const std::string&,
                        const std::vector<std::pair<std::string, std::string>>&, const std::string&, size_t) {
      return HttpResponse{200, validIcs, "", ""};
    };
    auto r = testCalendarSourceDryRun(src, "", nowSec, okDns, goodHttp);
    CHECK(r.ok);
    CHECK(r.stage == "ok");
    CHECK(r.httpStatus == 200);
    CHECK(r.eventCount == 1);
    CHECK(r.stages.size() == 6);
  }

  // 7. Valid CalDAV -> succeeds with REPORT 207
  {
    auto src = makeSource("s7", "GoodCalDAV", "https://caldav.example.com/dav/", SourceKind::CalDav);
    const std::string xml =
        "<D:multistatus xmlns:D=\"DAV:\" xmlns:C=\"urn:ietf:params:xml:ns:caldav\">"
        "<D:response><D:propstat><D:prop><C:calendar-data>"
        "BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nUID:cd-1\r\nSUMMARY:Review\r\n"
        "DTSTART:20260615T100000Z\r\nDTEND:20260615T103000Z\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n"
        "</C:calendar-data></D:prop></D:propstat></D:response></D:multistatus>";
    auto davHttp = [&](const std::string& method, const ParsedUrl&, const std::string&,
                       const std::vector<std::pair<std::string, std::string>>&, const std::string&, size_t) {
      CHECK(method == "REPORT");
      return HttpResponse{207, xml, "", ""};
    };
    auto r = testCalendarSourceDryRun(src, "", nowSec, okDns, davHttp);
    CHECK(r.ok);
    CHECK(r.httpStatus == 207);
    CHECK(r.eventCount == 1);
  }
}

void testSettingsMergeDefaultsAndClamp() {
  using namespace island::settings_merge;
  auto defs = canonicalDefaultSettingsObject();
  const auto& obj = defs.asObject();
  CHECK(obj.contains("FileShelfTtlHours"));
  CHECK(obj.contains("FileShelfAutoClearAfterDrag"));
  CHECK(obj.contains("ClipboardIgnoredProcesses"));
  CHECK(obj.at("IslandHotkeys").asObject().contains("openClipboard"));
  CHECK(obj.at("IslandHotkeys").asObject().contains("joinActiveMeeting"));

  island::backup::JsonValue input;
  CHECK(island::backup::parseJsonStrict(R"({"FileShelfTtlHours":9999,"FileShelfAutoClearAfterDrag":true})", input, nullptr));
  auto merged = normalizeSettingsJsonValue(input, false);
  CHECK(merged.asObject().at("FileShelfTtlHours").asNumber() == 720.0);
  CHECK(merged.asObject().at("FileShelfAutoClearAfterDrag").asBool() == true);
}

void testExpandedSurfaceAndShelfDispatch() {
  using namespace island::expanded_dispatch;

  // Issue #15: 中转站单击松手路由为 OpenItem；拖拽取消/移出卡片后不触发误打开
  ShelfPressState press{};
  press.pressedItemIndex = 1;
  const auto openAct = resolveShelfReleaseAction(press, {ShelfHitKind::ItemCard, 1}, 3);
  CHECK(openAct.kind == ShelfReleaseActionKind::OpenItem && openAct.itemIndex == 1 && openAct.consumed);

  const auto missAct = resolveShelfReleaseAction(press, {ShelfHitKind::ItemCard, 2}, 3);
  CHECK(missAct.kind == ShelfReleaseActionKind::None && missAct.consumed);

  // Issue #16: 主岛/任务栏/侧边停靠收起态与展开态表面点击路由
  // 1. 任务栏收起态点击 AI 会话胶囊 -> 必须展开（ToggleExpand），不得直接切焦点
  CHECK(resolveSurfaceClickAction(false, false, true, L"ai_session:abc", L"") ==
        SurfaceClickActionKind::ToggleExpand);
  // 2. 展开态但点击落在胶囊而非卡片内 -> 必须收起（ToggleExpand）
  CHECK(resolveSurfaceClickAction(true, false, true, L"ai_session:abc", L"") ==
        SurfaceClickActionKind::ToggleExpand);
  // 3. 展开态且点击在卡片内：ai_session:* 触发聚焦
  CHECK(resolveSurfaceClickAction(true, true, true, L"ai_session:abc", L"") ==
        SurfaceClickActionKind::AiSessionFocus);
  // 4. 展开态且点击在卡片内：带 displayLink 的 api:* 触发打开外链
  CHECK(resolveSurfaceClickAction(true, true, true, L"api:ext1", L"https://example.com") ==
        SurfaceClickActionKind::ApiDisplayOpen);
  // 5. 不带 displayLink 的 api:* 或非扩展卡 -> 正常切换展开/收起
  CHECK(resolveSurfaceClickAction(true, true, true, L"api:ext1", L"") ==
        SurfaceClickActionKind::ToggleExpand);
  CHECK(resolveSurfaceClickAction(true, true, false, L"api:ext1", L"https://example.com") ==
        SurfaceClickActionKind::ToggleExpand);
}

}  // namespace

int main() {
  testClipboardCoreBlacklistAndMultimodal();
  testFileShelfCoreTtlMissingAndHDrop();
  testCalendarTestSourceDryRunStages();
  testSettingsMergeDefaultsAndClamp();
  testExpandedSurfaceAndShelfDispatch();

  if (g_failures > 0) {
    std::fprintf(stderr, "p1_p2_backend_core_test FAILED (%d failures)\n", g_failures);
    return 1;
  }
  std::printf("p1_p2_backend_core_test PASSED (all 5 suites)\n");
  return 0;
}
