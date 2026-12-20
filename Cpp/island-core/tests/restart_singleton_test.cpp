#include "singleton_retry.h"
#include <windows.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace island;

constexpr DWORD kTestMaxPipeInstances = 4;

void expect(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void expect(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

std::wstring uniqueKernelSuffix(const wchar_t* tag) {
    static std::atomic<uint32_t> counter{0};
    const uint32_t seq = ++counter;
    return std::wstring(tag) + L"." + std::to_wstring(GetCurrentProcessId()) + L"." +
           std::to_wstring(GetTickCount64()) + L"." + std::to_wstring(seq);
}

void testReleaseBeforeSpawnOrdering() {
    const std::wstring suffix = uniqueKernelSuffix(L"release_order");
    const std::wstring mutexName = L"Local\\DotIsle.Test.Mutex." + suffix;
    const std::wstring pipeName = L"LyricIsland.Settings.test.restart." + suffix;
    const std::wstring pipePath = L"\\\\.\\pipe\\" + pipeName;

    std::vector<std::string> timeline;
    bool shouldRestart = false;

    struct ScopedHostSim {
        HANDLE mutexHandle = nullptr;
        HANDLE stopEvent = nullptr;
        std::atomic<bool> restartRequested{false};
        std::vector<std::string>& trace;
        std::jthread worker;

        ScopedHostSim(const std::wstring& mtxName, const std::wstring& path, std::vector<std::string>& t) : trace(t) {
            mutexHandle = CreateMutexW(nullptr, FALSE, mtxName.c_str());
            expect(mutexHandle != nullptr && GetLastError() != ERROR_ALREADY_EXISTS,
                   "failed to create initial test mutex");
            stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            expect(stopEvent != nullptr, "failed to create stop event");

            HANDLE readyEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            expect(readyEvent != nullptr, "failed to create ready event");
            std::atomic<bool> pipeCreated{false};

            worker = std::jthread([path, stop = stopEvent, ready = readyEvent, &pipeCreated, tracePtr = &trace]() {
                HANDLE pipe = CreateNamedPipeW(
                    path.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
                    PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, kTestMaxPipeInstances,
                    4096, 4096, 0, nullptr);
                if (pipe != INVALID_HANDLE_VALUE) {
                    pipeCreated.store(true, std::memory_order_release);
                    SetEvent(ready);
                    WaitForSingleObject(stop, 5000);
                    CloseHandle(pipe);
                    tracePtr->push_back("pipe_closed");
                } else {
                    SetEvent(ready);
                }
            });

            const DWORD waitRes = WaitForSingleObject(readyEvent, 5000);
            CloseHandle(readyEvent);
            expect(waitRes == WAIT_OBJECT_0, "worker pipe startup timed out");
            expect(pipeCreated.load(std::memory_order_acquire), "worker failed to create first-instance pipe");
        }

        ~ScopedHostSim() {
            if (stopEvent) SetEvent(stopEvent);
            if (worker.joinable()) {
                worker.join();
                trace.push_back("worker_joined");
            }
            if (stopEvent) {
                CloseHandle(stopEvent);
                stopEvent = nullptr;
            }
            if (mutexHandle) {
                CloseHandle(mutexHandle);
                mutexHandle = nullptr;
                trace.push_back("mutex_closed");
            }
        }
    };

    {
        ScopedHostSim host(mutexName, pipePath, timeline);
        // Simulate tray/IPC restart request: only set flag, do not spawn yet.
        host.restartRequested.store(true, std::memory_order_release);

        // While host is still alive, both mutex and first-instance pipe are held.
        const MutexAcquireResult contendedMutex = acquireSingleInstanceMutexWithRetry(mutexName, false);
        expect(!contendedMutex.acquired && contendedMutex.alreadyExists,
               "mutex should still be held before host teardown");
        const PipeCreateResult contendedPipe = createFirstInstancePipeWithRetry(
            pipePath, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, kTestMaxPipeInstances, 4096,
            4096, 0, nullptr, RetryBudget{0, 1, 1});
        expect(!contendedPipe.created &&
                   (contendedPipe.lastError == ERROR_ACCESS_DENIED || contendedPipe.lastError == ERROR_PIPE_BUSY),
               "first-instance pipe should still be held before host teardown (lastError=" +
                   std::to_string(contendedPipe.lastError) + ")");

        shouldRestart = host.restartRequested.load(std::memory_order_acquire);
    }

    expect(shouldRestart, "restartRequested should have been captured before Host destruction");
    timeline.push_back("spawn_started");

    // Verify exact release-before-spawn ordering.
    expect(timeline.size() == 4, "unexpected lifecycle timeline length");
    expect(timeline[0] == "pipe_closed", "pipe must close before worker join finishes");
    expect(timeline[1] == "worker_joined", "worker must join before mutex release");
    expect(timeline[2] == "mutex_closed", "mutex must close before spawn");
    expect(timeline[3] == "spawn_started", "spawn must happen last after full teardown");

    // Verify restart command line includes both --restarting and --wait-pid=<pid>.
    const DWORD fakeParentPid = GetCurrentProcessId() + 1;
    const std::wstring cmdLine = buildRestartCommandLine(L"C:\\DotIsle\\LyricIsland.exe", fakeParentPid);
    expect(cmdLine.find(L"--restarting") != std::wstring::npos, "restart command line missing --restarting");
    expect(cmdLine.find(L"--wait-pid=" + std::to_wstring(fakeParentPid)) != std::wstring::npos,
           "restart command line missing --wait-pid");

    const std::wstring waitArg = L"--wait-pid=" + std::to_wstring(fakeParentPid);
    const wchar_t* parsedArgv[] = {L"LyricIsland.exe", L"--restarting", waitArg.c_str()};
    const RestartLaunchArgs parsed = parseRestartArgsFromArgv(3, parsedArgv, GetCurrentProcessId());
    expect(parsed.restarting && parsed.waitPid == fakeParentPid && parsed.isRestartMode(),
           "parseRestartArgsFromArgv failed to parse restart flags");

    // Replacement startup immediately after teardown acquires mutex and first-instance pipe on first attempt.
    const MutexAcquireResult nextMutex =
        acquireSingleInstanceMutexWithRetry(mutexName, true, RetryBudget{1000, 10, 40});
    expect(nextMutex.acquired && nextMutex.handle != nullptr && nextMutex.attempts == 1,
           "replacement mutex acquisition should succeed immediately after release");
    const PipeCreateResult nextPipe = createFirstInstancePipeWithRetry(
        pipePath, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, kTestMaxPipeInstances, 4096, 4096,
        0, nullptr, RetryBudget{1000, 10, 40});
    expect(nextPipe.created && nextPipe.handle != INVALID_HANDLE_VALUE && nextPipe.attempts == 1,
           "replacement first-instance pipe creation should succeed immediately after release (lastError=" +
               std::to_string(nextPipe.lastError) + ")");
    CloseHandle(nextPipe.handle);
    CloseHandle(nextMutex.handle);
}

void testMutexRetrySucceedsAfterDelayedRelease() {
    const std::wstring mutexName = L"Local\\DotIsle.Test.DelayedMutex." + uniqueKernelSuffix(L"delay_mtx");
    HANDLE holderMutex = CreateMutexW(nullptr, FALSE, mutexName.c_str());
    expect(holderMutex != nullptr && GetLastError() != ERROR_ALREADY_EXISTS, "failed to create holder mutex");

    std::jthread releaser([holderMutex]() {
        Sleep(120);
        CloseHandle(holderMutex);
    });

    const MutexAcquireResult res = acquireSingleInstanceMutexWithRetry(mutexName, true, RetryBudget{2500, 20, 80});
    releaser.join();

    expect(res.acquired && res.handle != nullptr, "restart mutex retry should succeed after delayed release");
    expect(!res.timedOut, "restart mutex retry should not report timeout on success");
    expect(res.attempts >= 2, "restart mutex retry should have retried at least once");
    CloseHandle(res.handle);
}

void testMutexRetryTimesOutWhenHeld() {
    const std::wstring mutexName = L"Local\\DotIsle.Test.HeldMutex." + uniqueKernelSuffix(L"held_mtx");
    HANDLE holderMutex = CreateMutexW(nullptr, FALSE, mutexName.c_str());
    expect(holderMutex != nullptr && GetLastError() != ERROR_ALREADY_EXISTS, "failed to create held mutex");

    const auto start = std::chrono::steady_clock::now();
    const MutexAcquireResult res = acquireSingleInstanceMutexWithRetry(mutexName, true, RetryBudget{180, 20, 60});
    const auto elapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();

    expect(!res.acquired && res.handle == nullptr, "held mutex retry must not acquire");
    expect(res.alreadyExists, "held mutex retry should report alreadyExists");
    expect(res.timedOut, "held mutex retry should report timedOut");
    expect(res.lastError == ERROR_ALREADY_EXISTS, "held mutex retry lastError should be ERROR_ALREADY_EXISTS");
    expect(res.attempts >= 2, "held mutex retry should attempt multiple times before timing out");
    expect(elapsedMs >= 140 && elapsedMs < 3000, "held mutex retry timeout duration out of expected bounds");

    // Verify unified startup helper treats restart timeout as a real error (non-zero status).
    const RestartLaunchArgs restartArgs{.restarting = true, .waitPid = 0};
    const SingletonStartupResult startup =
        acquireOrWakeSingleInstance(mutexName, L"LyricIsland.Settings.test.unused." + uniqueKernelSuffix(L"unused"),
                                    restartArgs, RetryBudget{100, 20, 40}, 100);
    expect(startup.outcome == SingletonStartupOutcome::Failed, "restart timeout must return Failed outcome");
    expect(startup.timedOut, "restart timeout must set timedOut=true");
    expect(startup.toRunStatus() == kRunStatusFailed, "restart timeout must map to kRunStatusFailed");
    expect(!isNonErrorRunStatus(startup.toRunStatus()), "restart timeout must not be treated as non-error");

    CloseHandle(holderMutex);
}

void testFirstInstancePipeRetryAfterDelayedClose() {
    const std::wstring pipeName = L"LyricIsland.Settings.test.delaypipe." + uniqueKernelSuffix(L"delay_pipe");
    const std::wstring pipePath = L"\\\\.\\pipe\\" + pipeName;

    constexpr DWORD kOpenMode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE;
    constexpr DWORD kPipeMode = PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS;

    HANDLE oldPipe =
        CreateNamedPipeW(pipePath.c_str(), kOpenMode, kPipeMode, kTestMaxPipeInstances, 4096, 4096, 0, nullptr);
    expect(oldPipe != INVALID_HANDLE_VALUE, "failed to create initial first-instance pipe");

    std::jthread closer([oldPipe]() {
        Sleep(120);
        CloseHandle(oldPipe);
    });

    const PipeCreateResult res = createFirstInstancePipeWithRetry(pipePath, kOpenMode, kPipeMode, kTestMaxPipeInstances,
                                                                  4096, 4096, 0, nullptr, RetryBudget{2500, 20, 80});
    closer.join();

    expect(res.created && res.handle != INVALID_HANDLE_VALUE,
           "first-instance pipe retry should succeed after old pipe closes (lastError=" +
               std::to_string(res.lastError) + ")");
    expect(!res.timedOut, "first-instance pipe retry should not report timeout on success");
    expect(res.attempts >= 2, "first-instance pipe retry should have retried at least once");
    CloseHandle(res.handle);
}

void testSecondaryLaunchWakesExistingInstanceSilently() {
    const std::wstring suffix = uniqueKernelSuffix(L"secondary_wake");
    const std::wstring mutexName = L"Local\\DotIsle.Test.SecondaryMutex." + suffix;
    const std::wstring pipeName = L"LyricIsland.Settings.test.secondary." + suffix;
    const std::wstring pipePath = L"\\\\.\\pipe\\" + pipeName;

    HANDLE existingMutex = CreateMutexW(nullptr, FALSE, mutexName.c_str());
    expect(existingMutex != nullptr && GetLastError() != ERROR_ALREADY_EXISTS, "failed to create existing mutex");

    // 5A: Normal secondary launch (no --restarting / --wait-pid) notifies live pipe and returns AlreadyRunningWoken.
    HANDLE pipeReady = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    expect(pipeReady != nullptr, "failed to create pipeReady event");
    std::string receivedCommand;
    std::atomic<bool> serverSawClient{false};

    std::jthread pipeServer([pipePath, pipeReady, &receivedCommand, &serverSawClient]() {
        HANDLE pipe = CreateNamedPipeW(pipePath.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
                                       PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS, 1,
                                       4096, 4096, 0, nullptr);
        SetEvent(pipeReady);
        if (pipe == INVALID_HANDLE_VALUE) return;

        BOOL connected = ConnectNamedPipe(pipe, nullptr);
        if (!connected && GetLastError() == ERROR_PIPE_CONNECTED) connected = TRUE;
        if (connected) {
            serverSawClient.store(true, std::memory_order_release);
            char buf[256]{};
            DWORD readBytes = 0;
            if (ReadFile(pipe, buf, sizeof(buf) - 1, &readBytes, nullptr) && readBytes > 0) {
                receivedCommand.assign(buf, readBytes);
            }
            constexpr char kReply[] = "{\"success\":true,\"woken\":true}\n";
            DWORD written = 0;
            WriteFile(pipe, kReply, static_cast<DWORD>(sizeof(kReply) - 1), &written, nullptr);
            FlushFileBuffers(pipe);
            DisconnectNamedPipe(pipe);
        }
        CloseHandle(pipe);
    });

    const DWORD readyWait = WaitForSingleObject(pipeReady, 5000);
    CloseHandle(pipeReady);
    expect(readyWait == WAIT_OBJECT_0, "mock pipe server did not become ready");

    const wchar_t* normalArgv[] = {L"LyricIsland.exe"};
    const RestartLaunchArgs normalArgs = parseRestartArgsFromArgv(1, normalArgv, GetCurrentProcessId());
    expect(!normalArgs.isRestartMode(), "normal launch args must not be in restart mode");

    const SingletonStartupResult wakeRes =
        acquireOrWakeSingleInstance(mutexName, pipeName, normalArgs, RetryBudget{500, 20, 50}, 1500);
    pipeServer.join();

    expect(wakeRes.outcome == SingletonStartupOutcome::AlreadyRunningWoken,
           "normal secondary launch must return AlreadyRunningWoken");
    expect(wakeRes.mutexHandle == nullptr, "normal secondary launch must not retain duplicate mutex handle");
    expect(wakeRes.wakePipeNotified, "normal secondary launch should notify existing pipe server");
    expect(wakeRes.attempts == 1, "normal secondary launch should not spin in restart retry loop");
    expect(wakeRes.toRunStatus() == kRunStatusAlreadyRunningWoken,
           "normal secondary launch should map to kRunStatusAlreadyRunningWoken");
    expect(isNonErrorRunStatus(wakeRes.toRunStatus()),
           "AlreadyRunningWoken must be treated as non-error (launcher exit 0 without error dialog)");
    expect(serverSawClient.load(std::memory_order_acquire), "existing pipe server did not receive client connection");
    expect(receivedCommand.find("\"command\":\"refresh\"") != std::string::npos,
           "existing pipe server did not receive refresh wake command");

    // 5B: Pipe temporarily unreachable must still return AlreadyRunningWoken promptly without hanging.
    const std::wstring missingPipeName = L"LyricIsland.Settings.test.missing." + suffix;
    const auto startMissing = std::chrono::steady_clock::now();
    const SingletonStartupResult unreachableRes =
        acquireOrWakeSingleInstance(mutexName, missingPipeName, normalArgs, RetryBudget{500, 20, 50}, 200);
    const auto missingElapsedMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startMissing).count();
    expect(unreachableRes.outcome == SingletonStartupOutcome::AlreadyRunningWoken,
           "secondary launch with unreachable pipe must still return AlreadyRunningWoken");
    expect(!unreachableRes.wakePipeNotified, "unreachable pipe should report wakePipeNotified=false");
    expect(isNonErrorRunStatus(unreachableRes.toRunStatus()),
           "secondary launch with unreachable pipe must still map to silent exit 0");
    expect(missingElapsedMs < 1500, "secondary launch with unreachable pipe must not hang");

    CloseHandle(existingMutex);
}

} // namespace

int main() {
    try {
        testReleaseBeforeSpawnOrdering();
        testMutexRetrySucceedsAfterDelayedRelease();
        testMutexRetryTimesOutWhenHeld();
        testFirstInstancePipeRetryAfterDelayedClose();
        testSecondaryLaunchWakesExistingInstanceSilently();
        std::puts("restart_singleton_test: all 5 scenarios passed");
        return 0;
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "restart_singleton_test failed: %s\n", ex.what());
        return 1;
    }
}
