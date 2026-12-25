#include "desktop_widget_sync.h"
#include "diagnostics_core.h"

#include <atomic>
#include <cassert>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

using namespace island::desktop_widget;
using namespace island::diagnostics;

namespace {

int g_failed = 0;

void check(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        ++g_failed;
    }
}

void testDebouncedPersistQueueAndDuplicateCollision() {
    WidgetPositionPersistQueue queue(250);
    check(queue.empty(), "new persist queue should be empty");
    check(!queue.nextWaitMs(1000).has_value(), "empty queue should have no wait");

    // Simulate two widgets initially at duplicate coordinates (24, 24).
    // Widget w2 is shifted by collision avoidance to (200, 24) and must be persisted.
    check(shouldPersistPlacedPosition(200, 24, 24, 24, true, "disp-1", "disp-1"),
          "shifted coordinate from duplicate collision must require persistence");
    check(!shouldPersistPlacedPosition(24, 24, 24, 24, true, "disp-1", "disp-1"),
          "unchanged coordinate on same display must not trigger redundant save");
    check(shouldPersistPlacedPosition(24, 24, 24, 24, false, "disp-1", ""),
          "missing saved coordinates (autoPlace) must persist even if landing at default");
    check(shouldPersistPlacedPosition(24, 24, 24, 24, true, "disp-2", "disp-1"),
          "resolved display change must persist");

    queue.enqueue("w2", 180, 24, "disp-1", 1000);
    // Rapid re-layout deduplicates to latest coordinates and resets debounce window.
    queue.enqueue("w2", 200, 24, "disp-1", 1100);
    check(queue.size() == 1, "duplicate enqueue for same widget id must deduplicate");

    auto wait = queue.nextWaitMs(1200);
    check(wait.has_value() && *wait == 150, "nextWaitMs should return remaining debounce time (150ms)");

    auto early = queue.collectDue(1349);
    check(early.empty(), "entry must not flush before debounce window elapses");
    check(queue.size() == 1, "pending entry must stay queued before debounce elapses");

    auto due = queue.collectDue(1350);
    check(due.size() == 1, "entry must flush once debounce window elapses");
    if (due.size() == 1) {
        check(due[0].id == "w2" && due[0].x == 200 && due[0].y == 24 && due[0].displayId == "disp-1",
              "flushed entry must carry latest collision-resolved coordinates and displayId");
    }
    check(queue.empty(), "queue must be empty after collectDue");

    // Acknowledge saved clears pending entry when snapshot catches up.
    queue.enqueue("w3", 300, 120, "disp-1", 2000);
    queue.acknowledgeSaved("w3", 300, 120, "disp-1");
    check(queue.empty(), "acknowledgeSaved matching coordinates must clear pending write");

    // Shutdown flushAll emits pending coordinates immediately without waiting for debounce.
    queue.enqueue("w4", 420, 88, "disp-2", 5000);
    queue.enqueue("w1", 24, 24, "disp-1", 5010);
    auto flushed = queue.flushAll();
    check(flushed.size() == 2, "flushAll must drain all pending coordinates on shutdown");
    check(flushed[0].id == "w1" && flushed[1].id == "w4", "flushAll must return deterministic id-sorted order");
    check(queue.empty(), "queue must be empty after flushAll");
}

void testTargetMonitorResolutionAndProjection() {
    std::vector<WidgetDisplayDescriptor> displays = {
        {"mon-primary", "\\\\.\\DISPLAY1", {0, 0, 1920, 1040}, {0, 0, 1920, 1080}, true, 96},
        {"mon-external", "\\\\.\\DISPLAY2", {1920, 0, 3840, 1040}, {1920, 0, 3840, 1080}, false, 144},
    };

    auto byId = resolveTargetMonitor(displays, "MON-EXTERNAL", 100, 100);
    check(byId.has_value() && byId->id == "mon-external" && byId->dpi == 144,
          "target monitor lookup by id should match case-insensitively");

    auto byDevice = resolveTargetMonitor(displays, "\\\\.\\display2", 100, 100);
    check(byDevice.has_value() && byDevice->id == "mon-external",
          "target monitor lookup by device name should match case-insensitively");

    auto fallbackPoint = resolveTargetMonitor(displays, "non-existent-id", 2100, 200);
    check(fallbackPoint.has_value() && fallbackPoint->id == "mon-external",
          "missing target monitor id should fall back to monitor containing current point");

    auto fallbackPrimary = resolveTargetMonitor(displays, "", -5000, -5000);
    check(fallbackPrimary.has_value() && fallbackPrimary->primary,
          "out-of-bounds point with empty display id should fall back to primary monitor");

    int x = 100, y = 100;
    projectPointIntoWorkArea(x, y, 200, 200, byId->workArea);
    check(x == 1920 && y == 100, "widget from primary monitor should project into external monitor workArea");
}

void testMonitorPinningAndDisconnectedSavedDisplay() {
    std::vector<WidgetDisplayDescriptor> displays = {
        {"mon-primary", "\\\\.\\DISPLAY1", {0, 0, 1920, 1040}, {0, 0, 1920, 1080}, true, 96},
        {"mon-external", "\\\\.\\DISPLAY2", {1920, 0, 3840, 1040}, {1920, 0, 3840, 1080}, false, 144},
    };

    // Cross-monitor drag with empty targetDisplay must not pin the widget to the
    // monitor resolved during the first placement.
    auto emptyMatch = resolveTargetMonitorMatch(displays, "", 100, 100);
    check(emptyMatch.monitor.has_value() && emptyMatch.monitor->id == "mon-primary",
          "empty targetDisplay still resolves a fallback monitor for placement");
    check(!emptyMatch.matchedSavedDisplay, "empty targetDisplay must not count as a saved-monitor match");
    check(persistableDisplayId("", emptyMatch).empty(),
          "empty targetDisplay must persist an unset display id");
    check(!shouldProjectOntoSavedMonitor("", emptyMatch),
          "empty targetDisplay must not project/snap the widget onto the resolved monitor");
    check(!shouldPersistPlacedPosition(2100, 80, 2100, 80, true, persistableDisplayId("", emptyMatch), ""),
          "unchanged coords with empty display must not rewrite a pinned monitor id");

    auto draggedMatch = resolveTargetMonitorMatch(displays, "", 2100, 80);
    check(draggedMatch.monitor.has_value() && draggedMatch.monitor->id == "mon-external",
          "after a cross-monitor drag the fallback monitor follows the current point");
    check(persistableDisplayId("", draggedMatch).empty(),
          "cross-monitor drag with empty targetDisplay must keep display unset");
    check(shouldPersistPlacedPosition(2100, 80, 100, 100, true, persistableDisplayId("", draggedMatch), ""),
          "cross-monitor drag must persist the new coordinates");

    // Temporarily disconnected saved monitor: keep the original id, do not overwrite
    // with the fallback/primary monitor.
    std::vector<WidgetDisplayDescriptor> primaryOnly = {displays.front()};
    auto missingMatch = resolveTargetMonitorMatch(primaryOnly, "mon-external", 2100, 80);
    check(missingMatch.monitor.has_value() && missingMatch.monitor->primary,
          "missing saved monitor falls back to the remaining primary monitor");
    check(!missingMatch.matchedSavedDisplay, "disconnected saved monitor must not report a match");
    check(persistableDisplayId("mon-external", missingMatch) == "mon-external",
          "fallback placement must not overwrite the saved targetDisplay");
    check(!shouldProjectOntoSavedMonitor("mon-external", missingMatch),
          "disconnected saved monitor must not project using the fallback monitor as if it matched");
    check(!shouldPersistPlacedPosition(100, 100, 100, 100, true,
                                       persistableDisplayId("mon-external", missingMatch), "mon-external"),
          "preserving the saved display id must not trigger a fallback-monitor rewrite");

    auto restored = resolveTargetMonitorMatch(displays, persistableDisplayId("mon-external", missingMatch), 100, 100);
    check(restored.matchedSavedDisplay && restored.monitor && restored.monitor->id == "mon-external",
          "reconnecting the external monitor must restore the original saved targetDisplay");

    check(!widgetOccupiesCollisionSlot(false), "hidden smart-stack members must be skipped in collision sets");
    check(widgetOccupiesCollisionSlot(true), "visible widgets occupy collision slots");
    check(!persistWriteCommitted(false), "failed IPC writes must not be treated as persisted");
    check(persistWriteCommitted(true), "successful IPC writes may proceed to snapshot confirmation");
}

void testSmartStackVisibilityAndOrdering() {
    std::vector<SmartStackMember> members = {
        {"w-clock", "stack-A", 2, false},
        {"w-weather", "stack-A", 0, false},
        {"w-todo", "stack-A", 1, false},
        {"w-hidden", "stack-A", -1, true},
        {"w-solo", "stack-B", 0, false},
        {"w-plain", "", 0, false},
    };

    auto decisions = resolveSmartStackVisibility(members);
    check(decisions["w-weather"].visible && decisions["w-weather"].inStack && decisions["w-weather"].stackSize == 3,
          "lowest stackOrder non-hidden member must be active visible card in smart stack");
    check(!decisions["w-todo"].visible && decisions["w-todo"].inStack && decisions["w-todo"].activeMemberId == "w-weather",
          "non-active smart stack peer must be hidden to avoid duplicate collision slots");
    check(!decisions["w-clock"].visible && decisions["w-clock"].inStack,
          "third smart stack peer must be hidden");
    check(!decisions["w-hidden"].visible,
          "explicitly hidden member must remain hidden and excluded from active selection");
    check(decisions["w-solo"].visible && !decisions["w-solo"].inStack,
          "single-member stack must behave as normal visible widget");
    check(decisions["w-plain"].visible && !decisions["w-plain"].inStack,
          "unstacked widget must remain visible");

    // Override active card in stack-A
    auto overridden = resolveSmartStackVisibility(members, {{"stack-A", "w-todo"}});
    check(overridden["w-todo"].visible && !overridden["w-weather"].visible,
          "active stack override must switch visible member cleanly");
}

void testAppFolderGridSideParsing() {
    check(resolveAppFolderGridSide(std::string_view("9")) == 3, "caption '9' must resolve to 3x3 grid");
    check(resolveAppFolderGridSide(std::string_view(" 3x3 ")) == 3, "caption ' 3x3 ' must resolve to 3x3 grid");
    check(resolveAppFolderGridSide(std::string_view("3X3")) == 3, "caption '3X3' must resolve to 3x3 grid");
    check(resolveAppFolderGridSide(std::string_view("3\xC3\x97" "3")) == 3, "UTF-8 '3×3' must resolve to 3x3 grid");
    check(resolveAppFolderGridSide(std::wstring_view(L"9")) == 3, "wide '9' must resolve to 3x3 grid");
    check(resolveAppFolderGridSide(std::wstring_view(L"3\u00D73")) == 3, "wide '3×3' must resolve to 3x3 grid");
    check(resolveAppFolderGridSide(std::string_view("4")) == 2, "caption '4' must resolve to 2x2 grid");
    check(resolveAppFolderGridSide(std::string_view("")) == 2, "empty caption must default to 2x2 grid");
    check(resolveAppFolderGridSide(std::string_view("invalid")) == 2, "invalid caption must default to 2x2 grid");
}

void testErrorRingBufferOverflowAndConcurrency() {
    ErrorRingBuffer ring(4);
    for (int i = 1; i <= 10; ++i) {
        ring.push(ErrorCategory::Config, "ERR_" + std::to_string(i), "msg " + std::to_string(i), "ctx", 1000 + i);
    }
    auto snap = ring.snapshot();
    check(snap.capacity == 4, "ring capacity must match configured value");
    check(snap.totalRecorded == 10, "totalRecorded must count all pushed errors");
    check(snap.droppedCount == 6, "droppedCount must equal totalRecorded - capacity");
    check(snap.entries.size() == 4, "retained entries must be bounded by capacity");
    if (snap.entries.size() == 4) {
        check(snap.entries.front().code == "ERR_7" && snap.entries.back().code == "ERR_10",
              "ring buffer must evict oldest entries FIFO");
    }

    // Multi-threaded stress test under ASan/UBSan
    ErrorRingBuffer mtRing(32);
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&mtRing, t] {
            for (int i = 0; i < 100; ++i) {
                mtRing.push(ErrorCategory::Ipc, "IPC_FAIL", "pipe err", "thread-" + std::to_string(t), 10000 + i);
            }
        });
    }
    for (auto& th : threads) th.join();
    auto mtSnap = mtRing.snapshot();
    check(mtSnap.totalRecorded == 400, "concurrent pushes must not lose total count");
    check(mtSnap.entries.size() == 32 && mtSnap.droppedCount == 368,
          "concurrent pushes must respect capacity and dropped count");
}

void testDiagnosticsRedactionAndUtf8Safety() {
    const std::string raw =
        "Authorization: Bearer eyJhbGciOiJIUzI1NiJ9.secretpayload.sig "
        "api_key=sk-1234567890abcdef123456 password=\"mySuperSecret!\" "
        "contact=alice.dev@example.com path=C:\\Users\\AlicePrivate\\AppData\\Roaming\\DotIsle";
    const std::string safe = redactSensitiveText(raw, 1024);

    check(safe.find("secretpayload") == std::string::npos, "Bearer token must be redacted");
    check(safe.find("sk-1234567890abcdef123456") == std::string::npos, "sk- API key must be redacted");
    check(safe.find("mySuperSecret!") == std::string::npos, "password value must be redacted");
    check(safe.find("alice.dev@example.com") == std::string::npos, "email address must be redacted");
    check(safe.find("AlicePrivate") == std::string::npos, "Windows username in path must be redacted");
    check(safe.find("[REDACTED]") != std::string::npos, "redacted marker must be present");

    const std::string jsonSecrets =
        R"({"password":"json-secret-pw","token": "json-token-val","apiKey": "json-api-key","authorization": "Bearer json-auth"})";
    const std::string jsonSafe = redactSensitiveText(jsonSecrets, 1024);
    check(jsonSafe.find("json-secret-pw") == std::string::npos, "JSON quoted password key must be redacted");
    check(jsonSafe.find("json-token-val") == std::string::npos, "JSON quoted token key must be redacted");
    check(jsonSafe.find("json-api-key") == std::string::npos, "JSON quoted apiKey must be redacted");
    check(jsonSafe.find("json-auth") == std::string::npos, "JSON quoted authorization key must be redacted");
    check(jsonSafe.find("[REDACTED]") != std::string::npos, "JSON redaction must emit the redacted marker");

    check(isSensitiveKey("apiToken"), "apiToken must be classified sensitive");
    check(isSensitiveKey("imapPassword"), "imapPassword must be classified sensitive");
    check(isSensitiveKey("CookieHeader"), "CookieHeader must be classified sensitive");
    check(!isSensitiveKey("TaskbarModeEnabled"), "TaskbarModeEnabled must not be sensitive");

    // UTF-8 safe truncation must never cut in the middle of a 3-byte Chinese character
    const std::string zh = "\xE4\xB8\xAD\xE6\x96\x87\xE6\xB5\x8B\xE8\xAF\x95"; // "中文测试" (12 bytes)
    const std::string cut = truncateUtf8Safe(zh, 5);
    check(cut.size() == 3 && cut == "\xE4\xB8\xAD", "truncateUtf8Safe must cut cleanly at UTF-8 char boundary");

    // Full diagnostics JSON serialization redacts sensitive config keys and log lines
    DiagnosticsBundleData bundle;
    bundle.processId = 4321;
    bundle.generatedAtMs = 1700000000000LL;
    bundle.dataDirectory = "C:\\Users\\BobSecret\\AppData\\Roaming\\DotIsle";
    bundle.configEntries = {
        {"TaskbarModeEnabled", "true"},
        {"ImapPassword", "top-secret-pw"},
        {"AiApiToken", "ghp_1234567890abcdefghij"},
    };
    bundle.logLines = {"failed auth Bearer tok_secret_99999999 for bob@corp.com"};
    const std::string json = serializeDiagnosticsJson(bundle);
    check(json.find("top-secret-pw") == std::string::npos, "sensitive config value must not appear in bundle JSON");
    check(json.find("ghp_1234567890abcdefghij") == std::string::npos, "sensitive token must not appear in bundle JSON");
    check(json.find("BobSecret") == std::string::npos, "username in dataDirectory must be redacted");
    check(json.find("tok_secret_99999999") == std::string::npos, "token in logSummary must be redacted");
    check(json.find("bob@corp.com") == std::string::npos, "email in logSummary must be redacted");
    check(json.find("\"TaskbarModeEnabled\":\"true\"") != std::string::npos, "non-sensitive config must be preserved");
}

} // namespace

int main() {
    testDebouncedPersistQueueAndDuplicateCollision();
    testTargetMonitorResolutionAndProjection();
    testMonitorPinningAndDisconnectedSavedDisplay();
    testSmartStackVisibilityAndOrdering();
    testAppFolderGridSideParsing();
    testErrorRingBufferOverflowAndConcurrency();
    testDiagnosticsRedactionAndUtf8Safety();

    if (g_failed != 0) {
        std::cerr << "backend_persistence_diagnostics_test FAILED with " << g_failed << " error(s)\n";
        return 1;
    }
    std::cout << "backend_persistence_diagnostics_test PASSED (7/7 suites)\n";
    return 0;
}
