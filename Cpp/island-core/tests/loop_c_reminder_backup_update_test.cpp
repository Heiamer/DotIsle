#include "quick_reminder_parser.h"
#include "focus_timer_core.h"
#include "calendar_reminder_core.h"
#include "config_backup.h"
#include "settings_merge.h"
#include "updater_core.h"

#include <cassert>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int gPassed = 0;
int gFailed = 0;

#define EXPECT_TRUE(cond)                                                     \
  do {                                                                        \
    if (!(cond)) {                                                            \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " EXPECT_TRUE(" \
                << #cond << ")\n";                                            \
      ++gFailed;                                                              \
    } else {                                                                  \
      ++gPassed;                                                              \
    }                                                                         \
  } while (0)

#define EXPECT_EQ(a, b)                                                       \
  do {                                                                        \
    const auto _va = (a);                                                     \
    const auto _vb = (b);                                                     \
    if (!(_va == _vb)) {                                                      \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << " EXPECT_EQ("  \
                << #a << ", " << #b << ")\n";                                 \
      ++gFailed;                                                              \
    } else {                                                                  \
      ++gPassed;                                                              \
    }                                                                         \
  } while (0)

fs::path makeTempDir(const std::string& tag) {
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const fs::path dir =
      fs::temp_directory_path() / ("dotisle_loop_c_" + tag + "_" + std::to_string(stamp));
  std::error_code ec;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  return dir;
}

void writeTextFile(const fs::path& p, const std::string& content) {
  std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
  ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
}

std::string readTextFile(const fs::path& p) {
  std::ifstream ifs(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(ifs)),
                     std::istreambuf_iterator<char>());
}

// ============================================================================
// Suite 1: Pure C++23 Natural Language Quick Reminder Parser
// ============================================================================
void testQuickReminderParser() {
  using namespace island::quick_reminder;

  // Baseline: 2026-03-10 10:00
  constexpr std::wstring_view kToday = L"2026-03-10";
  constexpr std::wstring_view kNow = L"10:00";

  // 1. Regression: space after "明天" / "今天"
  {
    const auto r = parseQuickReminder(L"明天 9:00 开会", kToday, kNow);
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.date, L"2026-03-11");
    EXPECT_EQ(r.time, L"09:00");
    EXPECT_EQ(r.title, L"开会");
  }
  {
    const auto r = parseQuickReminder(L"今天   14:30   产品复盘", kToday, kNow);
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.date, L"2026-03-10");
    EXPECT_EQ(r.time, L"14:30");
    EXPECT_EQ(r.title, L"产品复盘");
  }

  // 2. Bare clock time: future today vs past -> auto rollover to tomorrow
  {
    const auto r = parseQuickReminder(L"14:30 提交方案", kToday, kNow);
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.date, L"2026-03-10");
    EXPECT_EQ(r.time, L"14:30");
    EXPECT_EQ(r.title, L"提交方案");
    EXPECT_TRUE(!r.rolledOverNextDay);
  }
  {
    const auto r = parseQuickReminder(L"09:00 晨会", kToday, kNow);
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.date, L"2026-03-11");
    EXPECT_EQ(r.time, L"09:00");
    EXPECT_EQ(r.title, L"晨会");
    EXPECT_TRUE(r.rolledOverNextDay);
  }

  // 3. Full-width colon, full-width digits, full-width ideographic space
  {
    const auto r = parseQuickReminder(L"９：００　站会", kToday, L"08:00");
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.date, L"2026-03-10");
    EXPECT_EQ(r.time, L"09:00");
    EXPECT_EQ(r.title, L"站会");
  }
  {
    const auto r = parseQuickReminder(L"明天　１８：４５　健身", kToday, kNow);
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.date, L"2026-03-11");
    EXPECT_EQ(r.time, L"18:45");
    EXPECT_EQ(r.title, L"健身");
  }

  // 4. Relative expressions (CN & EN) + midnight / year-end rollover
  {
    const auto r = parseQuickReminder(L"15分钟后 喝水", kToday, kNow);
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.date, L"2026-03-10");
    EXPECT_EQ(r.time, L"10:15");
    EXPECT_EQ(r.title, L"喝水");
  }
  {
    const auto r = parseQuickReminder(L"半小时后 休息", kToday, kNow);
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.date, L"2026-03-10");
    EXPECT_EQ(r.time, L"10:30");
    EXPECT_EQ(r.title, L"休息");
  }
  {
    const auto r = parseQuickReminder(L"in 20m stretch", kToday, kNow);
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.date, L"2026-03-10");
    EXPECT_EQ(r.time, L"10:20");
    EXPECT_EQ(r.title, L"stretch");
  }
  {
    const auto r = parseQuickReminder(L"in 2h deploy", kToday, kNow);
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.date, L"2026-03-10");
    EXPECT_EQ(r.time, L"12:00");
    EXPECT_EQ(r.title, L"deploy");
  }
  {
    // Midnight + year-end rollover: 2026-12-31 23:50 + 20m -> 2027-01-01 00:10
    const auto r = parseQuickReminder(L"20分钟后 跨年倒计时", L"2026-12-31", L"23:50");
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.date, L"2027-01-01");
    EXPECT_EQ(r.time, L"00:10");
    EXPECT_EQ(r.title, L"跨年倒计时");
  }

  // 5. Natural CN/EN expressions: 今晚 / tomorrow 9am / afternoon
  {
    const auto r = parseQuickReminder(L"今晚 8点半 看书", kToday, kNow);
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.date, L"2026-03-10");
    EXPECT_EQ(r.time, L"20:30");
    EXPECT_EQ(r.title, L"看书");
  }
  {
    const auto r = parseQuickReminder(L"tomorrow 9am standup", kToday, kNow);
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.date, L"2026-03-11");
    EXPECT_EQ(r.time, L"09:00");
    EXPECT_EQ(r.title, L"standup");
  }
  {
    const auto r = parseQuickReminder(L"tomorrow 3:30pm sync", kToday, kNow);
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.date, L"2026-03-11");
    EXPECT_EQ(r.time, L"15:30");
    EXPECT_EQ(r.title, L"sync");
  }

  // 6. Flexible word order (time suffix)
  {
    const auto r = parseQuickReminder(L"开会 14:30", kToday, kNow);
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.date, L"2026-03-10");
    EXPECT_EQ(r.time, L"14:30");
    EXPECT_EQ(r.title, L"开会");
  }
  {
    const auto r = parseQuickReminder(L"提交周报 15分钟后", kToday, kNow);
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.date, L"2026-03-10");
    EXPECT_EQ(r.time, L"10:15");
    EXPECT_EQ(r.title, L"提交周报");
  }

  // 7. Leap year & month-end boundaries
  {
    const auto r = parseQuickReminder(L"明天 8:00 闰日晨跑", L"2028-02-28", L"10:00");
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.date, L"2028-02-29");
    EXPECT_EQ(r.time, L"08:00");
  }
  {
    const auto r = parseQuickReminder(L"2028-02-29 10:00 闰年合法", L"2028-02-28", L"10:00");
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.date, L"2028-02-29");
  }
  {
    const auto r = parseQuickReminder(L"2026-02-29 10:00 非闰年非法", L"2026-02-28", L"10:00");
    EXPECT_TRUE(!r.ok);
    EXPECT_TRUE(r.errorLiteral != nullptr);
  }
  {
    const auto r = parseQuickReminder(L"明天 9:00 月初计划", L"2026-01-31", L"10:00");
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.date, L"2026-02-01");
  }

  // 8. Invalid & edge cases
  EXPECT_TRUE(!parseQuickReminder(L"", kToday, kNow).ok);
  EXPECT_TRUE(!parseQuickReminder(L"   \t　 ", kToday, kNow).ok);
  EXPECT_TRUE(!parseQuickReminder(L"明天 9:00", kToday, kNow).ok);
  EXPECT_TRUE(!parseQuickReminder(L"25:00 非法小时", kToday, kNow).ok);
  EXPECT_TRUE(!parseQuickReminder(L"12:60 非法分钟", kToday, kNow).ok);
  EXPECT_TRUE(!parseQuickReminder(L"2026-03-10 09:00 已过期", kToday, kNow).ok);
}

// ============================================================================
// Suite 2: Focus Timer Recovery, Phase Transition Queue & Sound Routing
// ============================================================================
void testFocusTimerCore() {
  using namespace island::focus_timer;

  const int64_t t0 = 1773000000000LL;

  // 1. Countdown unexpired across restart -> stays running with accurate elapsed
  {
    TimerPersistedState st;
    st.mode = TimerMode::Countdown;
    st.running = true;
    st.durationSec = 300.0; // 5 min = 300000 ms
    st.elapsedMs = 60000.0; // 1 min elapsed
    st.hasDeadlineEpochMs = true;
    st.deadlineEpochMs = computeDeadlineEpochMs(st, t0);
    st.hasLastSavedEpochMs = true;
    st.lastSavedEpochMs = t0;

    // App restarts 90s later -> 150s elapsed, 150s remaining
    const auto out = recoverTimerOnLoad(st, t0 + 90000LL);
    EXPECT_TRUE(out.stillRunning);
    EXPECT_TRUE(!out.transitionOccurred);
    EXPECT_TRUE(st.running);
    EXPECT_TRUE(!st.finished);
    EXPECT_EQ(static_cast<int64_t>(st.elapsedMs), 150000LL);
  }

  // 2. Countdown expired during restart -> truthfully settled as finished
  {
    TimerPersistedState st;
    st.mode = TimerMode::Countdown;
    st.running = true;
    st.durationSec = 300.0;
    st.elapsedMs = 100000.0;
    st.hasDeadlineEpochMs = true;
    st.deadlineEpochMs = computeDeadlineEpochMs(st, t0); // t0 + 200s
    st.hasLastSavedEpochMs = true;
    st.lastSavedEpochMs = t0;

    const auto out = recoverTimerOnLoad(st, t0 + 250000LL);
    EXPECT_TRUE(!out.stillRunning);
    EXPECT_TRUE(out.transitionOccurred);
    EXPECT_EQ(out.phasesSettled, 1u);
    EXPECT_TRUE(!st.running);
    EXPECT_TRUE(st.finished);
    EXPECT_EQ(static_cast<int64_t>(st.elapsedMs), 300000LL);
  }

  // 3. Pomodoro expired across 1 phase -> enters rest phase with remaining overdue
  {
    TimerPersistedState st;
    st.mode = TimerMode::Pomodoro;
    st.running = true;
    st.focusSec = 1500.0; // 25 min
    st.restSec = 300.0;   // 5 min
    st.round = 1;
    st.rounds = 2;
    st.isRestPhase = false;
    st.elapsedMs = 1400000.0; // 100s left in focus
    st.hasDeadlineEpochMs = true;
    st.deadlineEpochMs = computeDeadlineEpochMs(st, t0);
    st.hasLastSavedEpochMs = true;
    st.lastSavedEpochMs = t0;

    // Restart 160s later -> focus finished, 60s into rest phase
    const auto out = recoverTimerOnLoad(st, t0 + 160000LL);
    EXPECT_TRUE(out.stillRunning);
    EXPECT_TRUE(out.transitionOccurred);
    EXPECT_EQ(out.phasesSettled, 1u);
    EXPECT_TRUE(st.isRestPhase);
    EXPECT_EQ(st.round, 1u);
    EXPECT_EQ(static_cast<int64_t>(st.elapsedMs), 60000LL);
  }

  // 4. Pomodoro expired across all rounds -> truthfully finished
  {
    TimerPersistedState st;
    st.mode = TimerMode::Pomodoro;
    st.running = true;
    st.focusSec = 60.0;
    st.restSec = 30.0;
    st.round = 1;
    st.rounds = 2;
    st.isRestPhase = false;
    st.elapsedMs = 0.0;
    st.hasDeadlineEpochMs = true;
    st.deadlineEpochMs = computeDeadlineEpochMs(st, t0);

    // 10 minutes later -> all 2 rounds (60 + 30 + 60 = 150s) expired
    const auto out = recoverTimerOnLoad(st, t0 + 600000LL);
    EXPECT_TRUE(!out.stillRunning);
    EXPECT_TRUE(out.transitionOccurred);
    EXPECT_TRUE(st.finished);
    EXPECT_TRUE(!st.running);
    EXPECT_EQ(out.phasesSettled, 3u);
  }

  // 5. Workflow expired during restart -> waiting state
  {
    TimerPersistedState st;
    st.mode = TimerMode::Workflow;
    st.running = true;
    st.workflowStageSec = 120.0;
    st.elapsedMs = 100000.0;
    st.hasDeadlineEpochMs = true;
    st.deadlineEpochMs = computeDeadlineEpochMs(st, t0);

    const auto out = recoverTimerOnLoad(st, t0 + 30000LL);
    EXPECT_TRUE(!out.stillRunning);
    EXPECT_TRUE(out.transitionOccurred);
    EXPECT_TRUE(st.workflowWaiting);
    EXPECT_TRUE(!st.running);
  }

  // 6. Stopwatch running across restart -> advances elapsedMs and stays running
  {
    TimerPersistedState st;
    st.mode = TimerMode::Stopwatch;
    st.running = true;
    st.elapsedMs = 10000.0;
    st.hasLastSavedEpochMs = true;
    st.lastSavedEpochMs = t0;

    const auto out = recoverTimerOnLoad(st, t0 + 45000LL);
    EXPECT_TRUE(out.stillRunning);
    EXPECT_EQ(static_cast<int64_t>(st.elapsedMs), 55000LL);
  }

  // 7. Legacy timer without timestamps -> safely paused
  {
    TimerPersistedState st;
    st.mode = TimerMode::Countdown;
    st.running = true;
    st.durationSec = 300.0;
    st.elapsedMs = 50000.0;
    const auto out = recoverTimerOnLoad(st, t0);
    EXPECT_TRUE(!out.stillRunning);
    EXPECT_TRUE(!st.running);
    EXPECT_EQ(st.pauseReason, L"manual");
  }

  // 8. PhaseTransitionQueue retention during fullscreen / notice busy + preferred pop
  {
    struct FakeCard {
      std::wstring id;
      std::wstring title;
    };
    PhaseTransitionQueue<FakeCard> q;
    q.enqueue({L"t1", L"First"});
    q.enqueue({L"t2", L"Second"});
    q.enqueue({L"t1", L"FirstUpdated"}); // dedupe by id
    EXPECT_EQ(q.size(), 2u);

    FakeCard popped;
    // Suppressed in fullscreen -> retained
    EXPECT_TRUE(!q.popReady(false, false, L"t2", popped));
    EXPECT_EQ(q.size(), 2u);
    // Occupied by another notice -> retained
    EXPECT_TRUE(!q.popReady(true, true, L"t2", popped));
    EXPECT_EQ(q.size(), 2u);
    // Ready -> prefers selected timer id "t2"
    EXPECT_TRUE(q.popReady(true, false, L"t2", popped));
    EXPECT_EQ(popped.id, L"t2");
    EXPECT_TRUE(q.popReady(true, false, L"", popped));
    EXPECT_EQ(popped.id, L"t1");
    EXPECT_EQ(popped.title, L"FirstUpdated");
    EXPECT_TRUE(q.empty());
  }

  // 9. Independent Timer sound routing
  EXPECT_EQ(soundCategoryForKind(L"timer"), L"Timer");
  EXPECT_EQ(soundCategoryForKind(L"device"), L"Device");
  EXPECT_EQ(soundCategoryForKind(L"notice"), L"Notification");
  EXPECT_EQ(soundCategoryForKind(L"todo"), L"Todo");
}

// ============================================================================
// Suite 3: Calendar Pre-Meeting Proactive Reminder & Dedupe Engine
// ============================================================================
void testCalendarReminderEngine() {
  using namespace island::calendar;
  using namespace island::calendar_reminder;

  const fs::path dir = makeTempDir("cal_rem");
  const int64_t nowSec = 1773000000LL;

  CalendarEvent evSoon;
  evSoon.uid = "mtg-1";
  evSoon.sourceId = "work";
  evSoon.sourceName = "Work";
  evSoon.summary = "Architecture Review";
  evSoon.location = "Room 301";
  evSoon.startSec = nowSec + 600; // 10 min from now
  evSoon.endSec = nowSec + 4200;

  CalendarEvent evFar = evSoon;
  evFar.uid = "mtg-far";
  evFar.startSec = nowSec + 3600; // 60 min from now (outside 15m window)
  evFar.endSec = nowSec + 7200;

  CalendarEvent evCancelled = evSoon;
  evCancelled.uid = "mtg-cancel";
  evCancelled.cancelled = true;

  CalendarEvent evAllDay = evSoon;
  evAllDay.uid = "mtg-allday";
  evAllDay.allDay = true;

  CalendarEvent evStarted = evSoon;
  evStarted.uid = "mtg-started";
  evStarted.startSec = nowSec - 60;

  const std::vector<CalendarEvent> events{evSoon, evFar, evCancelled, evAllDay, evStarted};

  // First evaluation -> fires once for evSoon only
  CalendarReminderEngine eng1;
  EXPECT_TRUE(eng1.load(dir, nowSec));
  const auto due1 = eng1.evaluate(events, nowSec, 15);
  EXPECT_EQ(due1.size(), 1u);
  EXPECT_EQ(due1[0].uid, std::string("mtg-1"));
  EXPECT_TRUE(eng1.hasReminded("work", "mtg-1", evSoon.startSec));

  // Second evaluation -> memory dedupe prevents spam
  const auto due2 = eng1.evaluate(events, nowSec + 10, 15);
  EXPECT_TRUE(due2.empty());

  // Restarted engine loads calendar_reminders.json -> disk dedupe prevents spam
  CalendarReminderEngine eng2;
  EXPECT_TRUE(eng2.load(dir, nowSec + 20));
  EXPECT_TRUE(eng2.hasReminded("work", "mtg-1", evSoon.startSec));
  const auto due3 = eng2.evaluate(events, nowSec + 20, 15);
  EXPECT_TRUE(due3.empty());

  // Corrupted disk file is preserved untouched while memory dedupe still functions
  const fs::path stateFile = dir / std::string(kReminderStateFileName);
  const std::string brokenRaw = "{broken json!!!";
  writeTextFile(stateFile, brokenRaw);
  CalendarReminderEngine eng3;
  EXPECT_TRUE(!eng3.load(dir, nowSec + 30));
  EXPECT_TRUE(eng3.isDiskCorrupted());
  const auto due4 = eng3.evaluate({evSoon}, nowSec + 30, 15);
  EXPECT_EQ(due4.size(), 1u);
  const auto due5 = eng3.evaluate({evSoon}, nowSec + 35, 15);
  EXPECT_TRUE(due5.empty());
  EXPECT_EQ(readTextFile(stateFile), brokenRaw);

  std::error_code ec;
  fs::remove_all(dir, ec);
}

// ============================================================================
// Suite 4: Full Config Backup Coverage (10 Whitelisted Subsystem Files + Rollback)
// ============================================================================
void testFullConfigBackupCoverage() {
  using namespace island::backup;

  const fs::path srcDir = makeTempDir("backup_src");
  const fs::path dstDir = makeTempDir("backup_dst");

  // Populate settings.json + all 10 whitelisted subsystem data files
  writeTextFile(srcDir / "settings.json", serializePrettyJson(defaultSettingsObject()));
  writeTextFile(srcDir / "todos.json", R"([{"id":"td1","title":"Review PR","done":false}])");
  writeTextFile(srcDir / "timers.json", R"([{"id":"tm1","title":"Deep Work","mode":"countdown","duration":1500}])");
  writeTextFile(srcDir / "workflows.json", R"([{"id":"wf1","name":"Morning Flow"}])");
  writeTextFile(srcDir / "focus-stats.json", R"({"2026-03-10":{"focusMs":3600000}})");
  writeTextFile(srcDir / "screen-time.json", R"({"2026-03-10":{"activeMs":7200000}})");
  writeTextFile(srcDir / "rules.json", R"([{"id":"r1","process":"code.exe","limitMinutes":90}])");
  writeTextFile(srcDir / "usage.json", R"({"code.exe":120000})");
  writeTextFile(srcDir / "extensions-v1.json", R"([{"id":"ext.demo","enabled":true,"apiKey":"sk-secret-123456"}])");
  writeTextFile(srcDir / "history.json", R"([{"id":"h1","kind":"timer","title":"Done"}])");
  writeTextFile(srcDir / "notification_inbox.json", R"([{"id":"ni1","title":"Meeting soon"}])");
  writeTextFile(srcDir / "center-layout.json", R"({"sidebar":"expanded","disabledModules":{"shelf":true}})");
  // Non-whitelisted secret file must NEVER be exported
  writeTextFile(srcDir / "mail-account.dpapi", "BINARY_DPAPI_SECRET");

  const auto exp = exportConfigBackup(srcDir);
  EXPECT_TRUE(exp.success);
  EXPECT_EQ(exp.dataFileCount, std::size(kAllowedSubsystemDataFiles));
  EXPECT_TRUE(exp.bundle.dataFiles.has_value());
  EXPECT_TRUE(exp.json.find("sk-secret-123456") == std::string::npos);
  EXPECT_TRUE(exp.json.find("BINARY_DPAPI_SECRET") == std::string::npos);

  // Import into fresh destination directory -> all subsystem files (including center-layout.json) restored
  const auto imp = importConfigBackupBytes(dstDir, exp.json);
  EXPECT_TRUE(imp.success);
  EXPECT_EQ(imp.dataFilesRestoredCount, std::size(kAllowedSubsystemDataFiles));
  for (std::string_view fileName : kAllowedSubsystemDataFiles) {
    EXPECT_TRUE(fs::exists(dstDir / std::string(fileName)));
  }
  EXPECT_TRUE(!fs::exists(dstDir / "mail-account.dpapi"));
  EXPECT_TRUE(readTextFile(dstDir / "todos.json").find("Review PR") != std::string::npos);
  EXPECT_TRUE(readTextFile(dstDir / "timers.json").find("Deep Work") != std::string::npos);
  EXPECT_TRUE(readTextFile(dstDir / "extensions-v1.json").find("sk-secret-123456") == std::string::npos);
  EXPECT_TRUE(readTextFile(dstDir / "center-layout.json").find("disabledModules") != std::string::npos);

  // Factory reset must remove stale center-layout.json so old DisabledModules cannot lock modules
  const auto resetRes = factoryResetConfig(dstDir, true);
  EXPECT_TRUE(resetRes.success);
  EXPECT_TRUE(!fs::exists(dstDir / "center-layout.json"));

  // 布局路径无法清理时，恢复出厂设置必须报错且保留原配置。
  const auto blockedDir = makeTempDir("reset-blocked-layout");
  const std::string originalSettings = R"({"Language":"en-US","MediaEnabled":false})";
  writeTextFile(blockedDir / "settings.json", originalSettings);
  fs::create_directory(blockedDir / "center-layout.json");
  writeTextFile(blockedDir / "center-layout.json" / "keep.txt", "必须保留");
  const auto blockedReset = factoryResetConfig(blockedDir, true);
  EXPECT_TRUE(!blockedReset.success);
  EXPECT_TRUE(readTextFile(blockedDir / "settings.json") == originalSettings);
  EXPECT_TRUE(fs::exists(blockedDir / "center-layout.json" / "keep.txt"));

  // 损坏布局在清理前仍须留下精确原文副本。
  const auto corruptDir = makeTempDir("reset-corrupt-layout");
  writeTextFile(corruptDir / "settings.json", originalSettings);
  const std::string corruptLayout = "{损坏布局";
  writeTextFile(corruptDir / "center-layout.json", corruptLayout);
  EXPECT_TRUE(factoryResetConfig(corruptDir, true).success);
  bool preservedCorruptLayout = false;
  for (const auto& entry : fs::directory_iterator(corruptDir / "backups")) {
    if (entry.path().filename().string().starts_with("center-layout-before-reset-") && readTextFile(entry.path()) == corruptLayout) {
      preservedCorruptLayout = true;
    }
  }
  EXPECT_TRUE(preservedCorruptLayout);

  // Reject disallowed file names in dataFiles
  {
    JsonValue badDf = JsonValue::Object{
        {"mail-account.dpapi", JsonValue::Object{{"raw", "bad"}}}};
    JsonValue settings = defaultSettingsObject();
    JsonValue::Object root;
    root["schemaVersion"] = JsonValue(1);
    root["appVersion"] = JsonValue("6.0.0");
    root["exportedAt"] = JsonValue("2026-03-10T10:00:00Z");
    root["settings"] = settings;
    root["dataFiles"] = badDf;
    root["checksum"] = JsonValue(computePayloadChecksum(settings, std::nullopt, std::nullopt, badDf));

    BackupBundle b;
    BackupError err;
    EXPECT_TRUE(!validateBackupBytes(serializePrettyJson(JsonValue(std::move(root))), b, err));
    EXPECT_EQ(err.code, std::string("DISALLOWED_DATA_FILE"));
  }

  // Backward compatibility: v1 backup without dataFiles validates & imports cleanly
  {
    JsonValue settings = defaultSettingsObject();
    JsonValue::Object root;
    root["schemaVersion"] = JsonValue(1);
    root["appVersion"] = JsonValue("6.0.0");
    root["exportedAt"] = JsonValue("2026-03-10T10:00:00Z");
    root["settings"] = settings;
    root["checksum"] = JsonValue(computePayloadChecksum(settings, std::nullopt, std::nullopt));
    const std::string v1Json = serializePrettyJson(JsonValue(std::move(root)));
    BackupBundle b;
    BackupError err;
    EXPECT_TRUE(validateBackupBytes(v1Json, b, err));
    EXPECT_TRUE(!b.dataFiles.has_value());
  }

  // Atomic rollback on mid-transaction failure preserves existing subsystem files
  {
    const fs::path rbDir = makeTempDir("backup_rb");
    const std::string origTodos = R"([{"id":"orig","title":"Original Todo"}])";
    const std::string origSettings = serializePrettyJson(defaultSettingsObject());
    writeTextFile(rbDir / "settings.json", origSettings);
    writeTextFile(rbDir / "todos.json", origTodos);

    const auto failImp = importConfigBackupBytes(rbDir, exp.json, 2);
    EXPECT_TRUE(!failImp.success);
    EXPECT_TRUE(failImp.transactionRolledBack);
    EXPECT_EQ(readTextFile(rbDir / "todos.json"), origTodos);
    EXPECT_EQ(readTextFile(rbDir / "settings.json"), origSettings);

    std::error_code ec;
    fs::remove_all(rbDir, ec);
  }

  std::error_code ec;
  fs::remove_all(srcDir, ec);
  fs::remove_all(dstDir, ec);
}

// ============================================================================
// Suite 5: Auto-Update Default, 6-Hour Periodic Scheduler & Reminder State
// ============================================================================
void testAutoUpdateDefaultsAndScheduler() {
  using namespace island::backup;
  using namespace island::updater_core;

  // 1. AutoCheckUpdatesEnabled default must be true
  const auto def = defaultSettingsObject();
  EXPECT_TRUE(def.isObject());
  const auto it = def.asObject().find("AutoCheckUpdatesEnabled");
  EXPECT_TRUE(it != def.asObject().end());
  EXPECT_TRUE(it->second.isBool());
  EXPECT_TRUE(it->second.asBool(false));

  // 2. 6-hour periodic monotonic scheduler
  AutoUpdateScheduler sched;
  EXPECT_EQ(sched.intervalMs(), kAutoUpdateCheckIntervalMs);
  static_assert(kAutoUpdateCheckIntervalMs == 6ULL * 60ULL * 60ULL * 1000ULL);

  // Disabled or busy -> never triggers
  EXPECT_TRUE(!sched.shouldTrigger(1000ULL, false, false));
  EXPECT_TRUE(!sched.shouldTrigger(1000ULL, true, true));

  // First enabled & idle tick -> triggers immediately
  EXPECT_TRUE(sched.shouldTrigger(1000ULL, true, false));
  sched.markChecked(1000ULL);

  // Before 6h -> does NOT trigger
  EXPECT_TRUE(!sched.shouldTrigger(1000ULL + kAutoUpdateCheckIntervalMs - 1ULL, true, false));

  // Monotonic clock regression -> safe no-op
  EXPECT_TRUE(!sched.shouldTrigger(500ULL, true, false));

  // At 6h -> triggers again
  EXPECT_TRUE(sched.shouldTrigger(1000ULL + kAutoUpdateCheckIntervalMs, true, false));
  sched.markChecked(1000ULL + kAutoUpdateCheckIntervalMs);
  EXPECT_TRUE(!sched.shouldTrigger(1000ULL + kAutoUpdateCheckIntervalMs + 1000ULL, true, false));

  // 3. Available-update proactive reminder state
  {
    const auto rAvail = computeUpdateReminderState(L"available", L"6.1.0", L"");
    EXPECT_TRUE(rAvail.updateAvailable);
    EXPECT_TRUE(rAvail.reminderActive);
    EXPECT_TRUE(!rAvail.transferring);

    const auto rReady = computeUpdateReminderState(L"ready", L"6.1.0", L"");
    EXPECT_TRUE(rReady.updateAvailable);
    EXPECT_TRUE(rReady.reminderActive);

    const auto rDl = computeUpdateReminderState(L"downloading", L"6.1.0", L"");
    EXPECT_TRUE(!rDl.updateAvailable);
    EXPECT_TRUE(!rDl.reminderActive);
    EXPECT_TRUE(rDl.transferring);

    const auto rSkipped = computeUpdateReminderState(L"available", L"6.1.0", L"6.1.0");
    EXPECT_TRUE(rSkipped.updateAvailable);
    EXPECT_TRUE(!rSkipped.reminderActive);

    const auto rIdle = computeUpdateReminderState(L"idle", L"", L"");
    EXPECT_TRUE(!rIdle.updateAvailable);
    EXPECT_TRUE(!rIdle.reminderActive);
    EXPECT_TRUE(!rIdle.transferring);
  }
}

} // namespace

int main() {
  testQuickReminderParser();
  testFocusTimerCore();
  testCalendarReminderEngine();
  testFullConfigBackupCoverage();
  testAutoUpdateDefaultsAndScheduler();

  std::cout << "loop_c_reminder_backup_update_test: passed=" << gPassed
            << " failed=" << gFailed << "\n";
  return gFailed == 0 ? 0 : 1;
}
