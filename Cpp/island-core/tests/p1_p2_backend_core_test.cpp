#include "calendar_sync.h"
#include "clipboard_core.h"
#include "crash_dump_core.h"
#include "file_shelf_core.h"
#include "hotkey_engine.h"
#include "settings_merge.h"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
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
  CHECK(obj.contains("ClipboardAutoPaste"));
  CHECK(obj.contains("ClipboardIgnoredProcesses"));
  CHECK(obj.at("IslandHotkeys").asObject().contains("openClipboard"));
  CHECK(obj.at("IslandHotkeys").asObject().contains("joinActiveMeeting"));

  island::backup::JsonValue input;
  CHECK(island::backup::parseJsonStrict(
      R"({"FileShelfTtlHours":9999,"FileShelfAutoClearAfterDrag":true,"ClipboardAutoPaste":true})",
      input, nullptr));
  auto merged = normalizeSettingsJsonValue(input, false);
  CHECK(merged.asObject().at("FileShelfTtlHours").asNumber() == 720.0);
  CHECK(merged.asObject().at("FileShelfAutoClearAfterDrag").asBool() == true);
  CHECK(merged.asObject().at("ClipboardAutoPaste").asBool() == true);
}

void testShelfPinMoveAndCancelDragBoundaries() {
  using namespace island::file_shelf_core;

  // 1. Allowed drop effects support MOVE alongside COPY and LINK
  const uint32_t withMove = allowedDropEffects(true);
  CHECK((withMove & kDropEffectCopy) != 0u);
  CHECK((withMove & kDropEffectMove) != 0u);
  CHECK((withMove & kDropEffectLink) != 0u);
  const uint32_t copyOnly = allowedDropEffects(false);
  CHECK((copyOnly & kDropEffectCopy) != 0u);
  CHECK((copyOnly & kDropEffectMove) == 0u);

  // 2. Strict HRESULT + dropEffect verification: cancelled or failed drag never auto-clears
  CHECK(isSuccessfulDrop(kDragDropSDrop, kDropEffectCopy));
  CHECK(isSuccessfulDrop(kDragDropSDrop, kDropEffectMove));
  CHECK(isSuccessfulDrop(kDragDropSDrop, kDropEffectLink));
  CHECK(!isSuccessfulDrop(kDragDropSCancel, kDropEffectCopy));
  CHECK(!isSuccessfulDrop(kDragDropSCancel, kDropEffectMove));
  CHECK(!isSuccessfulDrop(kDragDropSDrop, kDropEffectNone));
  CHECK(!isSuccessfulDrop(0L /* S_OK */, kDropEffectCopy));
  CHECK(!isSuccessfulDrop(-1L /* E_FAIL */, kDropEffectMove));

  CHECK(shouldAutoClearAfterDrag(kDragDropSDrop, kDropEffectMove, true));
  CHECK(!shouldAutoClearAfterDrag(kDragDropSDrop, kDropEffectMove, false));
  CHECK(!shouldAutoClearAfterDrag(kDragDropSCancel, kDropEffectMove, true));
  CHECK(!shouldAutoClearAfterDrag(kDragDropSDrop, kDropEffectNone, true));

  // 3. Pinned items protected across TTL expiration, batch clear, capacity eviction, and post-drag auto-clear
  const int64_t now = 1766700000LL;
  std::vector<ShelfMeta> items = {
      {"sh-pinned", now - 48LL * 3600LL, false, true, "C:\\Work\\Spec.pdf"},
      {"sh-normal-1", now - 48LL * 3600LL, false, false, "C:\\Work\\Draft.txt"},
      {"sh-normal-2", now - 2LL * 3600LL, false, false, "C:\\Work\\Image.png"},
  };

  auto expired = collectExpiredIds(items, now, 24u);
  CHECK(expired.size() == 1 && expired[0] == "sh-normal-1");

  auto clearUnpinned = collectClearIds(items, false);
  CHECK(clearUnpinned.size() == 2);
  CHECK(clearUnpinned[0] == "sh-normal-1" && clearUnpinned[1] == "sh-normal-2");
  auto clearAll = collectClearIds(items, true);
  CHECK(clearAll.size() == 3);

  auto evicted = collectEvictionIds(items, 2u);
  CHECK(evicted.size() == 1 && evicted[0] == "sh-normal-2");

  // Post-drag auto-clear on MOVE: clears sh-normal-1 (case-insensitive path match), protects sh-pinned
  auto autoClearMove = collectAutoClearIdsAfterDrag(
      items,
      {"c:\\work\\spec.pdf", "c:\\work\\draft.txt"},
      kDragDropSDrop,
      kDropEffectMove,
      true);
  CHECK(autoClearMove.size() == 1 && autoClearMove[0] == "sh-normal-1");

  // All-pinned full shelf must reject new unpinned additions (no ghost IDs)
  std::vector<ShelfMeta> allPinnedFull = {
      {"sh-pin-1", 1000, false, true, "C:\\a.txt"},
      {"sh-pin-2", 2000, false, true, "C:\\b.txt"},
      {"sh-pin-3", 3000, false, true, "C:\\c.txt"},
  };
  CHECK(!canAcceptNewUnpinnedItem(allPinnedFull, 3u));
  CHECK(!canAcceptNewUnpinnedItem(allPinnedFull, 2u));
  CHECK(canAcceptNewUnpinnedItem(allPinnedFull, 4u));
  CHECK(canAcceptNewUnpinnedItem(items, 4u)); // has unpinned items that can be evicted
  CHECK(!canAcceptNewUnpinnedItem(items, 0u));

  // DragCompletionSummary distinguishes removals vs availability-only changes
  CHECK(!(DragCompletionSummary{0u, false}).changed());
  CHECK((DragCompletionSummary{0u, true}).changed());
  CHECK((DragCompletionSummary{1u, false}).changed());

  // Cancelled drag clears NOTHING
  auto autoClearCancel = collectAutoClearIdsAfterDrag(
      items,
      {"c:\\work\\draft.txt"},
      kDragDropSCancel,
      kDropEffectMove,
      true);
  CHECK(autoClearCancel.empty());

  // 4. Windows Explorer optimized move (CFSTR_PERFORMEDDROPEFFECT = DROPEFFECT_MOVE while DoDragDrop outEffect = DROPEFFECT_NONE)
  CHECK(resolveEffectiveDropEffect(kDragDropSDrop, kDropEffectNone, kDropEffectMove) == kDropEffectMove);
  CHECK(isSuccessfulDrop(kDragDropSDrop, kDropEffectNone, kDropEffectMove));
  CHECK(isMoveDropEffect(kDragDropSDrop, kDropEffectNone, kDropEffectMove));
  CHECK(shouldAutoClearAfterDrag(kDragDropSDrop, kDropEffectNone, true, kDropEffectMove));
  CHECK(!shouldAutoClearAfterDrag(kDragDropSDrop, kDropEffectNone, false, kDropEffectMove));

  // Cancelled drag MUST ignore any stale performedDropEffect
  CHECK(resolveEffectiveDropEffect(kDragDropSCancel, kDropEffectNone, kDropEffectMove) == kDropEffectNone);
  CHECK(!isSuccessfulDrop(kDragDropSCancel, kDropEffectNone, kDropEffectMove));
  CHECK(!isMoveDropEffect(kDragDropSCancel, kDropEffectNone, kDropEffectMove));
  CHECK(!shouldAutoClearAfterDrag(kDragDropSCancel, kDropEffectNone, true, kDropEffectMove));

  // Optimized move auto-clear clears unpinned item and protects pinned item
  auto autoClearOptMove = collectAutoClearIdsAfterDrag(
      items,
      {"c:\\work\\spec.pdf", "c:\\work\\draft.txt"},
      kDragDropSDrop,
      kDropEffectNone,
      true,
      kDropEffectMove);
  CHECK(autoClearOptMove.size() == 1 && autoClearOptMove[0] == "sh-normal-1");
}

void testClipboardEntrySelectionAndAutoPasteStateMachine() {
  using namespace island::clipboard_core;

  // 1. Arbitrary entry selection by ID (not limited to index 0)
  struct DummyEntry { std::string id; };
  std::vector<DummyEntry> list = {{"cb-3"}, {"cb-2"}, {"cb-1"}};
  auto idxOld = selectEntryIndexById(list, "cb-1");
  CHECK(idxOld.has_value() && *idxOld == 2u);
  auto idxMid = selectEntryIndexById(list, "cb-2");
  CHECK(idxMid.has_value() && *idxMid == 1u);
  CHECK(!selectEntryIndexById(list, "cb-missing").has_value());
  CHECK(!selectEntryIndexById(list, "").has_value());

  // 2. Shell class detection & FocusWindowTracker
  CHECK(isShellWindowClassName("Shell_TrayWnd"));
  CHECK(isShellWindowClassName("Progman"));
  CHECK(isShellWindowClassName("WorkerW"));
  CHECK(!isShellWindowClassName("Notepad"));

  FocusWindowTracker tracker;
  const uint32_t selfPid = 4242u;
  tracker.observeForeground(0x1001u, 9001u, selfPid, false, false);
  CHECK(tracker.lastExternalHwnd() == 0x1001u && tracker.lastExternalPid() == 9001u);

  // Focusing own process window or shell window must NOT overwrite lastExternalHwnd
  tracker.observeForeground(0x2002u, selfPid, selfPid, true, false);
  CHECK(tracker.lastExternalHwnd() == 0x1001u);
  tracker.observeForeground(0x3003u, 888u, selfPid, false, true);
  CHECK(tracker.lastExternalHwnd() == 0x1001u);

  // Focusing another external app updates lastExternalHwnd
  tracker.observeForeground(0x4004u, 7777u, selfPid, false, false);
  CHECK(tracker.lastExternalHwnd() == 0x4004u && tracker.lastExternalPid() == 7777u);

  // 3. Auto-paste policy validation (including HWND + PID handle-reuse protection)
  const auto tracked = tracker.lastExternalTarget();
  CHECK(tracked.valid() && tracked.hwnd == 0x4004u && tracked.pid == 7777u);
  PasteTargetCandidate validTarget{0x4004u, 7777u, true, true, false, false, false, 7777u};
  auto ok = evaluateAutoPaste(true, true, validTarget, selfPid);
  CHECK(ok.shouldPaste && ok.targetHwnd == 0x4004u);

  // PID mismatch (OS reused the HWND for a different process) MUST be rejected
  PasteTargetCandidate reusedHwndTarget{0x4004u, 8888u, true, true, false, false, false, 7777u};
  auto reusedDecision = evaluateAutoPaste(true, true, reusedHwndTarget, selfPid);
  CHECK(!reusedDecision.shouldPaste);

  // Physical modifier key safety check
  CHECK(!hasConflictingModifierHeld(ModifierKeyState{false, false, false, false}));
  CHECK(!hasConflictingModifierHeld(ModifierKeyState{false, false, false, true}));
  CHECK(hasConflictingModifierHeld(ModifierKeyState{true, false, false, false}));
  CHECK(hasConflictingModifierHeld(ModifierKeyState{false, true, false, false}));
  CHECK(hasConflictingModifierHeld(ModifierKeyState{false, false, true, false}));

  CHECK(!evaluateAutoPaste(false, true, validTarget, selfPid).shouldPaste);
  CHECK(!evaluateAutoPaste(true, false, validTarget, selfPid).shouldPaste);

  PasteTargetCandidate selfTarget{0x2002u, selfPid, true, true, false, false, false};
  CHECK(!evaluateAutoPaste(true, true, selfTarget, selfPid).shouldPaste);

  PasteTargetCandidate selfFlagTarget{0x5005u, 7777u, true, true, false, true, false};
  CHECK(!evaluateAutoPaste(true, true, selfFlagTarget, selfPid).shouldPaste);

  PasteTargetCandidate shellTarget{0x3003u, 888u, true, true, false, false, true};
  CHECK(!evaluateAutoPaste(true, true, shellTarget, selfPid).shouldPaste);

  PasteTargetCandidate minimizedTarget{0x4004u, 7777u, true, true, true, false, false};
  CHECK(!evaluateAutoPaste(true, true, minimizedTarget, selfPid).shouldPaste);

  PasteTargetCandidate hiddenTarget{0x4004u, 7777u, true, false, false, false, false};
  CHECK(!evaluateAutoPaste(true, true, hiddenTarget, selfPid).shouldPaste);

  // 4. Local drag path safety validation for clipboard CF_HDROP drag-out
  // Legitimate Windows filenames containing '&' or '\'' must be allowed,
  // while UNC, device prefixes, ADS, illegal Windows chars, control chars, and '..' traversal are blocked.
  CHECK(isSafeLocalDragPath("C:\\Users\\Demo\\report.pdf"));
  CHECK(isSafeLocalDragPath("C:\\Users\\R&D\\O'Reilly's Guide (v2).pdf"));
  CHECK(isSafeLocalDragPath("D:\\Work\\A&B\\don't-drop.txt"));
  CHECK(!isSafeLocalDragPath("\\\\server\\share\\file.txt"));
  CHECK(!isSafeLocalDragPath("\\\\.\\PhysicalDrive0"));
  CHECK(!isSafeLocalDragPath("C:\\Temp\\file.txt:ads"));
  CHECK(!isSafeLocalDragPath("C:\\Temp\\..\\Windows\\win.ini"));
  CHECK(!isSafeLocalDragPath("C:\\Temp\\.."));
  CHECK(!isSafeLocalDragPath("C:\\Temp\\bad|pipe.txt"));
  CHECK(!isSafeLocalDragPath("C:\\Temp\\bad\nnewline.txt"));
  CHECK(!isSafeLocalDragPath("relative\\path.txt"));
}

void testCrashDumpRotationSummaryAndScan() {
  using namespace island::crash_dump_core;

  // 1. Filename safety validation
  CHECK(isSafeCrashFileName("dotisle-crash-20261226-101500-pid1234.dmp"));
  CHECK(isSafeCrashFileName("dotisle-crash-20261226-101500-pid1234.json"));
  CHECK(!isSafeCrashFileName("../escape.dmp"));
  CHECK(!isSafeCrashFileName("sub/file.dmp"));
  CHECK(!isSafeCrashFileName("bad\\file.dmp"));
  CHECK(!isSafeCrashFileName("not-a-dump.exe"));
  CHECK(!isSafeCrashFileName(""));

  // 2. Summary JSON redaction & formatting
  CrashContext ctx{};
  ctx.timestampEpoch = 1766700000LL;
  ctx.processId = 1234u;
  ctx.threadId = 5678u;
  ctx.exceptionCode = 0xC0000005u;
  ctx.exceptionAddress = 0x00007FF612345678ULL;
  ctx.dumpFileName = "dotisle-crash-20261226-101500-pid1234.dmp";
  ctx.dumpBytes = 65536u;
  ctx.dumpWritten = true;
  ctx.note = "Bearer sk-secretToken99999 at C:\\Users\\AliceSecret\\DotIsle";
  const std::string json = buildCrashSummaryJson(ctx);
  CHECK(json.find("EXCEPTION_ACCESS_VIOLATION") != std::string::npos);
  CHECK(json.find("0xC0000005") != std::string::npos);
  CHECK(json.find("sk-secretToken99999") == std::string::npos);
  CHECK(json.find("AliceSecret") == std::string::npos);

  // 3. Rotation policy: enforce both maxDumpFiles and maxTotalBytes + clean orphaned summaries
  std::vector<CrashFileEntry> entries = {
      {"dotisle-crash-20261226-100001-pid1.dmp", 1000u, 1001LL, true, false},
      {"dotisle-crash-20261226-100001-pid1.json", 200u, 1001LL, false, true},
      {"dotisle-crash-20261226-100002-pid2.dmp", 1000u, 1002LL, true, false},
      {"dotisle-crash-20261226-100002-pid2.json", 200u, 1002LL, false, true},
      {"dotisle-crash-20261226-100003-pid3.dmp", 1000u, 1003LL, true, false},
      {"dotisle-crash-20261226-100003-pid3.json", 200u, 1003LL, false, true},
      {"dotisle-crash-20261226-100004-pid4.dmp", 1000u, 1004LL, true, false},
      {"dotisle-crash-20261226-100004-pid4.json", 200u, 1004LL, false, true},
  };
  RotationPolicy countPolicy{2u, 100000u};
  auto doomedByCount = planCrashRotation(entries, countPolicy);
  CHECK(std::ranges::find(doomedByCount, "dotisle-crash-20261226-100001-pid1.dmp") != doomedByCount.end());
  CHECK(std::ranges::find(doomedByCount, "dotisle-crash-20261226-100002-pid2.dmp") != doomedByCount.end());
  CHECK(std::ranges::find(doomedByCount, "dotisle-crash-20261226-100004-pid4.dmp") == doomedByCount.end());
  CHECK(std::ranges::find(doomedByCount, "dotisle-crash-20261226-100003-pid3.dmp") == doomedByCount.end());

  RotationPolicy sizePolicy{5u, 2500u}; // fits at most 2 dumps (2000B) + summaries (400B)
  auto doomedBySize = planCrashRotation(entries, sizePolicy);
  CHECK(std::ranges::find(doomedBySize, "dotisle-crash-20261226-100001-pid1.dmp") != doomedBySize.end());
  CHECK(std::ranges::find(doomedBySize, "dotisle-crash-20261226-100002-pid2.dmp") != doomedBySize.end());
  CHECK(std::ranges::find(doomedBySize, "dotisle-crash-20261226-100004-pid4.dmp") == doomedBySize.end());

  // 4. Real filesystem scan & rotation: empty dir never fabricates crashes
  const auto tmpDir = std::filesystem::temp_directory_path() / "dotisle-crash-core-test";
  std::error_code ec;
  std::filesystem::remove_all(tmpDir, ec);
  std::filesystem::create_directories(tmpDir, ec);

  auto emptyScan = scanCrashDirectory(tmpDir);
  CHECK(emptyScan.count == 0u && emptyScan.latestCrashEpoch == 0 && emptyScan.latestDumpFile.empty());

  for (int i = 1; i <= 4; ++i) {
    const std::string stem = "dotisle-crash-20261226-10000" + std::to_string(i) + "-pid" + std::to_string(i);
    {
      std::ofstream out(tmpDir / (stem + ".dmp"), std::ios::binary);
      out << "MDMP" << std::string(1024, 'X');
    }
    {
      std::ofstream out(tmpDir / (stem + ".json"), std::ios::binary);
      out << "{\"exceptionCode\":\"0xC0000005\"}\n";
    }
    const auto ts = std::filesystem::file_time_type::clock::now() - std::chrono::seconds(100 - i * 10);
    std::filesystem::last_write_time(tmpDir / (stem + ".dmp"), ts, ec);
    std::filesystem::last_write_time(tmpDir / (stem + ".json"), ts, ec);
  }
  const std::size_t deleted = rotateCrashDirectory(tmpDir, RotationPolicy{2u, 1024u * 1024u});
  CHECK(deleted >= 2u);
  auto afterScan = scanCrashDirectory(tmpDir);
  CHECK(afterScan.count == 2u);
  CHECK(afterScan.latestDumpFile == "dotisle-crash-20261226-100004-pid4.dmp");
  CHECK(afterScan.latestSummaryFile == "dotisle-crash-20261226-100004-pid4.json");
  CHECK(afterScan.latestCrashEpoch > 0);
  std::filesystem::remove_all(tmpDir, ec);
}

}  // namespace

int main() {
  testClipboardCoreBlacklistAndMultimodal();
  testFileShelfCoreTtlMissingAndHDrop();
  testCalendarTestSourceDryRunStages();
  testSettingsMergeDefaultsAndClamp();
  testShelfPinMoveAndCancelDragBoundaries();
  testClipboardEntrySelectionAndAutoPasteStateMachine();
  testCrashDumpRotationSummaryAndScan();

  if (g_failures > 0) {
    std::fprintf(stderr, "p1_p2_backend_core_test FAILED (%d failures)\n", g_failures);
    return 1;
  }
  std::printf("p1_p2_backend_core_test PASSED (all 7 suites)\n");
  return 0;
}
