#include "model.h"
#include "sources.h"
#include <winrt/base.h>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>

using namespace island;

static void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

static void populateModel(Model& model) {
    for (int i = 0; i < 12; ++i) {
        Object payload, response;
        payload.SetNamedValue(L"title", str(L"待办事项 " + std::to_wstring(i)));
        payload.SetNamedValue(L"content", str(L"测试内容 " + std::to_wstring(i)));
        payload.SetNamedValue(L"date", str(L"2026-12-20"));
        payload.SetNamedValue(L"time", str(L"09:30"));
        payload.SetNamedValue(L"daily", flag((i % 3) == 0));
        model.dispatch(L"todoSave", payload, response);
    }
    for (int i = 0; i < 6; ++i) {
        Object payload, response;
        payload.SetNamedValue(L"name", str(L"规则 " + std::to_wstring(i)));
        payload.SetNamedValue(L"message", str(L"请休息一下 " + std::to_wstring(i)));
        payload.SetNamedValue(L"executablePath", str(L"C:\\Apps\\Tool" + std::to_wstring(i) + L".exe"));
        payload.SetNamedValue(L"trigger", str((i % 2) == 0 ? L"enter" : L"foregroundDaily"));
        payload.SetNamedValue(L"cooldownMinutes", num(15));
        payload.SetNamedValue(L"thresholdMinutes", num(30));
        payload.SetNamedValue(L"enabled", flag(true));
        model.dispatch(L"appRuleSave", payload, response);
    }
    for (int i = 0; i < 3; ++i) {
        Object payload, response;
        payload.SetNamedValue(L"mode", str(L"countdown"));
        payload.SetNamedValue(L"name", str(L"计时器 " + std::to_wstring(i)));
        payload.SetNamedValue(L"duration", num(60));
        payload.SetNamedValue(L"startPaused", flag(true));
        model.dispatch(L"timerCreate", payload, response);
    }
    for (int i = 0; i < 200; ++i) {
        Activity card;
        card.card = Card::notice;
        card.id = L"com.example.app" + std::to_wstring(i % 5);
        card.title = L"通知标题 " + std::to_wstring(i);
        card.detail = L"通知正文内容 " + std::to_wstring(i);
        model.recordNotification(L"notice", card);
    }
}

static void runUnitTests(Settings& server, Model& model) {
    // Warm the caches with an initial snapshot.
    Object s1;
    model.snapshot(s1);
    const auto baselineJson = s1.Stringify();
    const auto stats0 = model.cacheStats();
    const auto rev0 = model.domainRevisions();

    // Repeated unchanged snapshots must produce identical JSON with zero domain array rebuilds.
    for (int i = 0; i < 20; ++i) {
        Object sNext;
        model.snapshot(sNext);
        expect(sNext.Stringify() == baselineJson, "unchanged snapshot JSON diverged");
    }
    const auto statsAfterUnchanged = model.cacheStats();
    expect(statsAfterUnchanged.todosRebuilds == stats0.todosRebuilds, "Tasks::list rebuilt on unchanged snapshot");
    expect(statsAfterUnchanged.appRulesRebuilds == stats0.appRulesRebuilds,
           "Rules::list rebuilt on unchanged snapshot");
    expect(statsAfterUnchanged.timersRebuilds == stats0.timersRebuilds, "Focus::list rebuilt on unchanged snapshot");
    expect(statsAfterUnchanged.notificationsRebuilds == stats0.notificationsRebuilds,
           "Notifications::list rebuilt on unchanged snapshot");
    expect(statsAfterUnchanged.themeQueries == stats0.themeQueries, "RegGetValueW called on unchanged snapshot");
    expect(statsAfterUnchanged.centerStatChecks == stats0.centerStatChecks,
           "centerFrontend stat called on unchanged snapshot");
    expect(model.stateRevision() == rev0.state, "stateRevision changed on unchanged snapshots");

    // renderFrames must NEVER increment stateRevision or trigger a full reply.
    server.frames.fetch_add(123);
    expect(model.refreshStateRevision() == rev0.state, "renderFrames incremented stateRevision");
    bool exitRequested = false;
    const std::string unchangedReq =
        "{\"version\":1,\"command\":\"state\",\"value\":{\"sinceRevision\":" + std::to_string(rev0.state) + "}}";
    const std::string unchangedReply = handleSettingsRequest(server, model, unchangedReq, exitRequested);
    expect(!exitRequested, "state request should not request exit");
    auto parsedUnchanged = Object::Parse(winrt::to_hstring(unchangedReply));
    expect(parsedUnchanged.GetNamedBoolean(L"success", false), "unchanged reply success=false");
    expect(parsedUnchanged.GetNamedBoolean(L"unchanged", false), "expected unchanged:true when sinceRevision matches");
    expect(static_cast<uint64_t>(parsedUnchanged.GetNamedNumber(L"stateRevision", 0)) == rev0.state,
           "unchanged reply stateRevision mismatch");

    // Legacy clients omitting sinceRevision still get the full snapshot shape.
    const std::string fullReply =
        handleSettingsRequest(server, model, "{\"version\":1,\"command\":\"state\",\"value\":null}", exitRequested);
    auto parsedFull = Object::Parse(winrt::to_hstring(fullReply));
    expect(parsedFull.GetNamedBoolean(L"success", false), "full reply success=false");
    expect(!parsedFull.HasKey(L"unchanged"), "legacy request without sinceRevision should return full state");
    expect(parsedFull.HasKey(L"todos") && parsedFull.HasKey(L"appRules") && parsedFull.HasKey(L"timers") &&
               parsedFull.HasKey(L"notificationHistory"),
           "full reply missing expected domain arrays");
    expect(static_cast<uint64_t>(parsedFull.GetNamedNumber(L"stateRevision", 0)) == rev0.state,
           "full reply stateRevision mismatch");

    // 1. todoSave invalidates only todos and advances stateRevision.
    {
        const auto beforeStats = model.cacheStats();
        const auto beforeRev = model.domainRevisions();
        Object payload, response;
        payload.SetNamedValue(L"title", str(L"新增待办校验"));
        payload.SetNamedValue(L"date", str(L"2026-12-21"));
        payload.SetNamedValue(L"time", str(L"10:00"));
        model.dispatch(L"todoSave", payload, response);
        const auto afterRev = model.domainRevisions();
        expect(afterRev.todos > beforeRev.todos, "todoSave failed to advance todos revision");
        expect(afterRev.state > beforeRev.state, "todoSave failed to advance stateRevision");
        Object nextState;
        model.snapshot(nextState);
        const auto afterStats = model.cacheStats();
        expect(afterStats.todosRebuilds == beforeStats.todosRebuilds + 1, "todoSave should rebuild todos cache once");
        expect(afterStats.appRulesRebuilds == beforeStats.appRulesRebuilds,
               "todoSave unexpectedly rebuilt appRules cache");
        expect(afterStats.timersRebuilds == beforeStats.timersRebuilds, "todoSave unexpectedly rebuilt timers cache");
        expect(afterStats.notificationsRebuilds == beforeStats.notificationsRebuilds,
               "todoSave unexpectedly rebuilt notifications cache");
        expect(nextState.GetNamedArray(L"todos").Size() == 13, "todoSave not reflected in snapshot");

        // Old sinceRevision must now receive full state, not unchanged.
        const std::string staleReply = handleSettingsRequest(server, model, unchangedReq, exitRequested);
        auto parsedStale = Object::Parse(winrt::to_hstring(staleReply));
        expect(!parsedStale.HasKey(L"unchanged"), "stale sinceRevision should return full state after todoSave");
        expect(static_cast<uint64_t>(parsedStale.GetNamedNumber(L"stateRevision", 0)) == afterRev.state,
               "updated stateRevision not returned");
    }

    // 2. appRuleSave invalidates only appRules and advances stateRevision.
    {
        const auto beforeStats = model.cacheStats();
        const auto beforeRev = model.domainRevisions();
        Object payload, response;
        payload.SetNamedValue(L"name", str(L"新规则校验"));
        payload.SetNamedValue(L"message", str(L"提醒内容"));
        payload.SetNamedValue(L"executablePath", str(L"C:\\Apps\\NewRule.exe"));
        payload.SetNamedValue(L"trigger", str(L"enter"));
        payload.SetNamedValue(L"cooldownMinutes", num(15));
        payload.SetNamedValue(L"thresholdMinutes", num(30));
        payload.SetNamedValue(L"enabled", flag(true));
        model.dispatch(L"appRuleSave", payload, response);
        const auto afterRev = model.domainRevisions();
        expect(afterRev.appRules > beforeRev.appRules, "appRuleSave failed to advance appRules revision");
        expect(afterRev.state > beforeRev.state, "appRuleSave failed to advance stateRevision");
        Object nextState;
        model.snapshot(nextState);
        const auto afterStats = model.cacheStats();
        expect(afterStats.appRulesRebuilds == beforeStats.appRulesRebuilds + 1,
               "appRuleSave should rebuild appRules cache once");
        expect(afterStats.todosRebuilds == beforeStats.todosRebuilds, "appRuleSave unexpectedly rebuilt todos cache");
        expect(afterStats.timersRebuilds == beforeStats.timersRebuilds,
               "appRuleSave unexpectedly rebuilt timers cache");
        expect(afterStats.notificationsRebuilds == beforeStats.notificationsRebuilds,
               "appRuleSave unexpectedly rebuilt notifications cache");
        expect(nextState.GetNamedArray(L"appRules").Size() == 7, "appRuleSave not reflected in snapshot");
    }

    // 3. Timer tick transition invalidates only timers and advances stateRevision.
    {
        Object createPayload, createResponse;
        createPayload.SetNamedValue(L"mode", str(L"countdown"));
        createPayload.SetNamedValue(L"name", str(L"短倒计时"));
        createPayload.SetNamedValue(L"duration", num(1));
        createPayload.SetNamedValue(L"startPaused", flag(false));
        model.dispatch(L"timerCreate", createPayload, createResponse);
        Object warmState;
        model.snapshot(warmState);

        const auto beforeStats = model.cacheStats();
        const auto beforeRev = model.domainRevisions();
        bool transitioned = model.advanceTimersForTest(1500.0);
        expect(transitioned, "expected timer tick transition");
        const auto afterRev = model.domainRevisions();
        expect(afterRev.timers > beforeRev.timers, "timer tick failed to advance timers revision");
        expect(afterRev.state > beforeRev.state, "timer tick failed to advance stateRevision");
        Object nextState;
        model.snapshot(nextState);
        const auto afterStats = model.cacheStats();
        expect(afterStats.timersRebuilds == beforeStats.timersRebuilds + 1,
               "timer tick should rebuild timers cache once");
        expect(afterStats.todosRebuilds == beforeStats.todosRebuilds, "timer tick unexpectedly rebuilt todos cache");
        expect(afterStats.appRulesRebuilds == beforeStats.appRulesRebuilds,
               "timer tick unexpectedly rebuilt appRules cache");
        expect(afterStats.notificationsRebuilds == beforeStats.notificationsRebuilds,
               "timer tick unexpectedly rebuilt notifications cache");
    }

    // 4. Notifications::record() invalidates only notifications and advances stateRevision.
    {
        const auto beforeStats = model.cacheStats();
        const auto beforeRev = model.domainRevisions();
        Activity card;
        card.card = Card::notice;
        card.id = L"com.example.fresh";
        card.title = L"最新通知";
        card.detail = L"缓存失效验证";
        model.recordNotification(L"notice", card);
        const auto afterRev = model.domainRevisions();
        expect(afterRev.notifications > beforeRev.notifications,
               "Notifications::record failed to advance notifications revision");
        expect(afterRev.state > beforeRev.state, "Notifications::record failed to advance stateRevision");
        Object nextState;
        model.snapshot(nextState);
        const auto afterStats = model.cacheStats();
        expect(afterStats.notificationsRebuilds == beforeStats.notificationsRebuilds + 1,
               "Notifications::record should rebuild notifications cache once");
        expect(afterStats.todosRebuilds == beforeStats.todosRebuilds,
               "Notifications::record unexpectedly rebuilt todos cache");
        expect(afterStats.appRulesRebuilds == beforeStats.appRulesRebuilds,
               "Notifications::record unexpectedly rebuilt appRules cache");
        expect(afterStats.timersRebuilds == beforeStats.timersRebuilds,
               "Notifications::record unexpectedly rebuilt timers cache");
        auto hist = nextState.GetNamedArray(L"notificationHistory");
        expect(hist.Size() == 200 && field(hist.GetObjectAt(0), L"title") == L"最新通知",
               "latest notification missing at index 0");

        // historyDismiss must also invalidate notifications cache and advance stateRevision.
        const auto dismissedId = field(hist.GetObjectAt(0), L"id");
        expect(!dismissedId.empty(), "recorded notification missing id");
        const auto beforeDismissStats = model.cacheStats();
        const auto beforeDismissRev = model.domainRevisions();
        Object dismissPayload, dismissResponse;
        dismissPayload.SetNamedValue(L"id", str(dismissedId));
        model.dispatch(L"historyDismiss", dismissPayload, dismissResponse);
        const auto afterDismissRev = model.domainRevisions();
        expect(afterDismissRev.notifications > beforeDismissRev.notifications,
               "historyDismiss failed to advance notifications revision");
        expect(afterDismissRev.state > beforeDismissRev.state, "historyDismiss failed to advance stateRevision");
        Object afterDismissState;
        model.snapshot(afterDismissState);
        const auto afterDismissStats = model.cacheStats();
        expect(afterDismissStats.notificationsRebuilds == beforeDismissStats.notificationsRebuilds + 1,
               "historyDismiss should rebuild notifications cache once");
        expect(afterDismissState.GetNamedArray(L"notificationHistory").Size() == 199,
               "historyDismiss not reflected in snapshot");
    }

    // 5. Settings and widgets mutations advance their respective revisions and stateRevision.
    {
        const auto beforeRev = model.domainRevisions();
        Object payload, response;
        payload.SetNamedValue(L"key", str(L"FontSize"));
        payload.SetNamedValue(L"value", num(15));
        model.dispatch(L"update", payload, response);
        const auto afterSettingsRev = model.domainRevisions();
        expect(afterSettingsRev.settings > beforeRev.settings, "settings update failed to advance settings revision");
        expect(afterSettingsRev.state > beforeRev.state, "settings update failed to advance stateRevision");

        Object widgetPayload, widgetResponse;
        widgetPayload.SetNamedValue(L"kind", str(L"clock"));
        model.dispatch(L"widgetAdd", widgetPayload, widgetResponse);
        const auto afterWidgetsRev = model.domainRevisions();
        expect(afterWidgetsRev.widgets > afterSettingsRev.widgets, "widgetAdd failed to advance widgets revision");
        expect(afterWidgetsRev.state > afterSettingsRev.state, "widgetAdd failed to advance stateRevision");
    }

    // Batch C2: capabilities.moduleManagement == false, renderRetry/inbox/reloadSettings revision bumps,
    // NeteaseCdpPort hot-reload, and two-way taskbar dock sync.
    {
        Object snap;
        model.snapshot(snap);
        auto caps = snap.GetNamedObject(L"capabilities");
        expect(caps.HasKey(L"moduleManagement") && !caps.GetNamedBoolean(L"moduleManagement"),
               "capabilities.moduleManagement must be explicitly false");

        // renderRetry must bump stateRevision.
        const uint64_t revBeforeRetry = model.stateRevision();
        Object retryReq, retryResp;
        model.dispatch(L"renderRetry", retryReq, retryResp);
        expect(retryResp.GetNamedBoolean(L"retrying", false), "renderRetry should report retrying=true");
        expect(model.stateRevision() > revBeforeRetry, "renderRetry must bump stateRevision");

        // inbox* mutations must bump stateRevision.
        const uint64_t revBeforeInbox = model.stateRevision();
        Object inboxReq, inboxResp;
        model.dispatch(L"inboxMarkAllRead", inboxReq, inboxResp);
        expect(model.stateRevision() > revBeforeInbox, "inboxMarkAllRead must bump stateRevision");

        const uint64_t revBeforeClear = model.stateRevision();
        Object clearReq, clearResp;
        model.dispatch(L"inboxClearAll", clearReq, clearResp);
        expect(model.stateRevision() > revBeforeClear, "inboxClearAll must bump stateRevision");

        // reloadSettings must publish and refresh stateRevision before taking response snapshot.
        const uint64_t revBeforeReload = model.stateRevision();
        Object reloadReq, reloadResp;
        model.dispatch(L"reloadSettings", reloadReq, reloadResp);
        expect(reloadResp.GetNamedBoolean(L"reloaded", false), "reloadSettings should report reloaded=true");
        expect(model.stateRevision() > revBeforeReload, "reloadSettings must bump stateRevision");
        expect(reloadResp.HasKey(L"settings"), "reloadSettings response must include snapshot settings");

        // NeteaseCdpPort update must hot-reload server.mediaPolicy->neteaseCdpPort.
        Object cdpReq, cdpResp;
        cdpReq.SetNamedValue(L"key", str(L"NeteaseCdpPort"));
        cdpReq.SetNamedValue(L"value", str(L"9444"));
        model.dispatch(L"update", cdpReq, cdpResp);
        auto policy = server.mediaPolicy.load();
        expect(policy && policy->neteaseCdpPort == 9444, "NeteaseCdpPort update must hot-reload mediaPolicy");

        // Two-way taskbar sync: TaskbarDockAlign -> taskbar.alignMode, TaskbarPosition -> taskbar.positionPct + Free.
        Object alignReq, alignResp;
        alignReq.SetNamedValue(L"key", str(L"TaskbarDockAlign"));
        alignReq.SetNamedValue(L"value", str(L"Left"));
        model.dispatch(L"update", alignReq, alignResp);
        Object alignSnap;
        model.snapshot(alignSnap);
        auto tbAfterAlign = alignSnap.GetNamedObject(L"settings").GetNamedObject(L"taskbar");
        expect(field(tbAfterAlign, L"alignMode") == L"Left", "TaskbarDockAlign must mirror into taskbar.alignMode");

        Object posReq, posResp;
        posReq.SetNamedValue(L"key", str(L"TaskbarPosition"));
        posReq.SetNamedValue(L"value", num(42));
        model.dispatch(L"update", posReq, posResp);
        Object posSnap;
        model.snapshot(posSnap);
        auto settingsAfterPos = posSnap.GetNamedObject(L"settings");
        auto tbAfterPos = settingsAfterPos.GetNamedObject(L"taskbar");
        expect(field(settingsAfterPos, L"TaskbarDockAlign") == L"Free",
               "TaskbarPosition must set TaskbarDockAlign=Free");
        expect(field(tbAfterPos, L"alignMode") == L"Free", "TaskbarPosition must mirror alignMode=Free into taskbar");
        expect(static_cast<int>(tbAfterPos.GetNamedNumber(L"positionPct", -1)) == 42,
               "TaskbarPosition must mirror positionPct into taskbar");
    }
}

static void runBenchmark(Model& model) {
    constexpr int iterations = 1000;
    // Warm up
    {
        Object s;
        model.snapshot(s);
    }

    // Simulated baseline: force domain cache rebuild on every snapshot (equivalent to pre-fix Array::Parse(Stringify())).
    const auto baseStart = std::chrono::steady_clock::now();
    for (int i = 0; i < iterations; ++i) {
        model.invalidateDomainCaches();
        Object s;
        model.snapshot(s);
    }
    const auto baseMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - baseStart).count();

    // Post-fix: cached domain projections on unchanged polls.
    const auto beforeStats = model.cacheStats();
    const auto cachedStart = std::chrono::steady_clock::now();
    for (int i = 0; i < iterations; ++i) {
        Object s;
        model.snapshot(s);
    }
    const auto cachedMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - cachedStart).count();
    const auto afterStats = model.cacheStats();
    expect(afterStats.todosRebuilds == beforeStats.todosRebuilds &&
               afterStats.appRulesRebuilds == beforeStats.appRulesRebuilds &&
               afterStats.timersRebuilds == beforeStats.timersRebuilds &&
               afterStats.notificationsRebuilds == beforeStats.notificationsRebuilds,
           "cached benchmark performed unexpected domain rebuilds");

    std::printf("Model::snapshot() x%d benchmark:\n", iterations);
    std::printf("  baseline (uncached rebuilds): %.2f ms (%.3f ms/op)\n", baseMs, baseMs / iterations);
    std::printf("  cached (post-fix):            %.2f ms (%.3f ms/op)\n", cachedMs, cachedMs / iterations);
    if (cachedMs > 0) {
        std::printf("  speedup:                      %.2fx\n", baseMs / cachedMs);
    }
}

int main(int argc, char** argv) {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    int code = 0;
    try {
        Settings server;
        server.name = L"LyricIsland.Settings.test.snapshot_cache";
        server.inputReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        server.wake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        auto host = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr),
                                    nullptr);
        expect(host != nullptr, "snapshot_cache host window");
        Model model(server, host);
        populateModel(model);
        runUnitTests(server, model);
        if (argc > 1 && std::string_view(argv[1]) == "--bench") {
            runBenchmark(model);
        }
        DestroyWindow(host);
        std::puts("snapshot_cache_test passed");
    } catch (const std::exception& failure) {
        std::fprintf(stderr, "snapshot_cache_test failed: %s\n", failure.what());
        code = 1;
    } catch (const winrt::hresult_error& failure) {
        std::fprintf(stderr, "snapshot_cache_test failed: %s\n", winrt::to_string(failure.message()).c_str());
        code = 1;
    } catch (const wchar_t* message) {
        std::fprintf(stderr, "snapshot_cache_test failed: %ls\n", message);
        code = 1;
    } catch (...) {
        std::fputs("snapshot_cache_test failed: unknown exception\n", stderr);
        code = 1;
    }
    winrt::uninit_apartment();
    return code;
}
