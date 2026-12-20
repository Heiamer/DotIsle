#include "model.h"
#include "persistent.h"
#include "store.h"

#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>

using namespace island;

namespace {

void expect(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

struct TempDirGuard {
    Path path;
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

struct TestStoreEnvGuard {
    TestStoreEnvGuard() { SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", L"1"); }
    ~TestStoreEnvGuard() { SetEnvironmentVariableW(L"DOTISLE_TEST_STORE", nullptr); }
};

struct HostWindowGuard {
    HWND hwnd = nullptr;
    HostWindowGuard() {
        hwnd = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr),
                               nullptr);
    }
    ~HostWindowGuard() {
        if (hwnd) DestroyWindow(hwnd);
    }
};

void checkIdleDefaultConfigHidesMainIsland(const Path& root, HWND host) {
    Settings server;
    server.name = L"LyricIsland.Settings.test.idle_default";
    server.data = root / L"fresh_idle";
    server.inputReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    server.wake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));

    Model model(server, host);
    Object state;
    model.snapshot(state);
    auto cfg = state.GetNamedObject(L"settings");

    // 1. Default config must not force keep-visible / AlwaysOn persistent bar.
    expect(!cfg.GetNamedBoolean(L"IslandKeepVisibleEnabled", true),
           "fresh default config must set IslandKeepVisibleEnabled=false");

    auto act = server.activity.load();
    expect(act != nullptr, "fresh Model must publish initial Activity");
    expect(!act->keepVisible, "idle default Activity must have keepVisible=false");
    expect(act->persistent.mode == persistent::Mode::ActiveOnly,
           "idle default Activity must use persistent::Mode::ActiveOnly");

    // 2. With no media / no notifications / no active tasks, primary card must fall back to quiet music
    //    (not clipboard or resident), so host.cpp quiet auto-hide collapses/hides the main island.
    expect(act->card == Card::music,
           "idle default Activity with no media/notifications/tasks must fall back to Card::music (not clipboard)");
    const bool residentEnabled = act->keepVisible && (act->persistent.mode != persistent::Mode::ActiveOnly);
    expect(!residentEnabled, "residentEnabled must be false in default idle configuration");

    // 3. Verify persistent frame-state solver explicitly resolves to Shape::Hidden & Pacing::Stopped when idle.
    persistent::RuntimeInputs idleIn{};
    idleIn.fullscreenSuppressed = false;
    idleIn.userManuallyHidden = false;
    idleIn.isExpanded = false;
    idleIn.isPointerPeeking = false;
    const persistent::FramePlan plan = persistent::resolveIslandFrameState(10000, idleIn, act->persistent);
    expect(plan.shape == persistent::Shape::Hidden,
           "idle default config with no media/notifications/tasks must resolve to Shape::Hidden");
    expect(plan.pacing == persistent::Pacing::Stopped,
           "idle default config with no media/notifications/tasks must resolve to Pacing::Stopped");

    // 4. No empty/detached satellite pill on idle.
    expect(!act->hasSatellite() && act->secondary.empty(),
           "idle default Activity must not trigger minimal/detached satellite pill");
}

void checkNoEmptySatellitePillWhenUnconfiguredOrSingleActivity(const Path& root, HWND host) {
    // Case A: Explicit IslandKeepVisibleEnabled=true (resident mode) with no other active modules
    //         must NEVER emit a resident or empty satellite pill.
    {
        const Path residentDir = root / L"resident_only";
        std::filesystem::create_directories(residentDir);
        saveJson(residentDir / L"settings.json", Object::Parse(LR"({
            "IslandKeepVisibleEnabled":true,
            "IslandDualSatellite":true,
            "ClipboardEnabled":true
        })"));

        Settings server;
        server.name = L"LyricIsland.Settings.test.resident_no_sat";
        server.data = residentDir;
        server.inputReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        server.wake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));

        Model model(server, host);
        auto act = server.activity.load();
        expect(act != nullptr, "resident-only Model must publish Activity");
        expect(act->keepVisible && act->persistent.mode == persistent::Mode::AlwaysOn,
               "upgrade with explicit IslandKeepVisibleEnabled=true must preserve AlwaysOn resident mode");
        expect(!act->hasSatellite() && act->secondary.empty(),
               "resident-only config with no secondary activity must not show empty satellite pill");
    }

    // Case B: Single active task (one timer) while clipboard/inbox/quota are empty/unconfigured
    //         must activate the primary timer card without spawning an empty detached satellite pill.
    {
        const Path singleDir = root / L"single_timer";
        std::filesystem::create_directories(singleDir);
        Settings server;
        server.name = L"LyricIsland.Settings.test.single_no_sat";
        server.data = singleDir;
        server.inputReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
        server.wake.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));

        Model model(server, host);
        Object reply;
        model.dispatch(L"timerCreate", Object::Parse(LR"({"mode":"countdown","duration":180})"), reply);

        auto act = server.activity.load();
        expect(act != nullptr, "single-timer Model must publish Activity");
        expect(act->card == Card::timer, "single active timer must become primary island card");
        expect(!act->hasSatellite() && act->secondary.empty(),
               "single active timer with empty clipboard/inbox/quota must NOT show empty satellite pill");

        // Positive control: adding a second real active activity (a todo) legitimately activates the satellite pill.
        Object todoReply;
        model.dispatch(L"todoSave", Object::Parse(LR"({"title":"验证卫星岛","date":"2028-02-28","time":"23:55"})"),
                       todoReply);
        auto dualAct = server.activity.load();
        expect(dualAct != nullptr, "dual-activity Model must publish Activity");
        expect(dualAct->hasSatellite() && !dualAct->secondary.empty() && !dualAct->satelliteLabel.empty(),
               "two real active activities (timer + todo) must activate satellite pill with non-empty label");
    }

    // Case C: Direct Activity::hasSatellite() invariants for Minimal / detached satellite pill.
    {
        for (const wchar_t* emptyCandidate :
             {L"", L"resident", L"clipboard", L"inbox", L"quota", L"shelf", L"todos", L"aiSession", L"im"}) {
            Activity a;
            a.satelliteEnabled = true;
            a.mini = false;
            a.secondary = emptyCandidate;
            a.satelliteLabel.clear();
            a.satellitePercent = -1;
            expect(!a.hasSatellite(), "empty or unconfigured secondary candidate must never trigger hasSatellite()");
        }
    }
}

} // namespace

int main() {
    winrt::init_apartment();
    try {
        TempDirGuard temp{std::filesystem::temp_directory_path() / uniqueId(L"dotisle-idle-sat-test-")};
        std::filesystem::create_directories(temp.path);
        TestStoreEnvGuard envGuard;
        HostWindowGuard hostGuard;
        expect(hostGuard.hwnd != nullptr, "test message-only host window creation");

        checkIdleDefaultConfigHidesMainIsland(temp.path, hostGuard.hwnd);
        checkNoEmptySatellitePillWhenUnconfiguredOrSingleActivity(temp.path, hostGuard.hwnd);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[FAIL] %s\n", error.what());
        winrt::uninit_apartment();
        return 1;
    } catch (const winrt::hresult_error& error) {
        std::fprintf(stderr, "[FAIL] %s\n", winrt::to_string(error.message()).c_str());
        winrt::uninit_apartment();
        return 1;
    } catch (const wchar_t* error) {
        std::fwprintf(stderr, L"[FAIL] %ls\n", error);
        winrt::uninit_apartment();
        return 1;
    }
    winrt::uninit_apartment();
    std::puts("[PASS] Island idle auto-hide and empty satellite suppression Windows CTest passed.");
    return 0;
}
