#pragma once
// Reusable Win32 single-instance mutex & first-instance named pipe bounded retry helpers,
// restart CLI argument parsing, and secondary-launch IPC wake helper.
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace island {

inline constexpr int32_t kRunStatusOk = 0;
inline constexpr int32_t kRunStatusFailed = 1;
inline constexpr int32_t kRunStatusAlreadyRunningWoken = 2;

[[nodiscard]] inline bool isNonErrorRunStatus(int32_t status) noexcept {
    return status == kRunStatusOk || status == kRunStatusAlreadyRunningWoken;
}

struct RestartLaunchArgs {
    bool restarting = false;
    DWORD waitPid = 0;

    [[nodiscard]] bool isRestartMode() const noexcept { return restarting || waitPid != 0; }
};

[[nodiscard]] inline DWORD parsePidDigits(std::wstring_view raw) noexcept {
    if (raw.empty()) return 0;
    uint64_t value = 0;
    for (wchar_t ch : raw) {
        if (ch < L'0' || ch > L'9') return 0;
        value = value * 10 + static_cast<uint64_t>(ch - L'0');
        if (value > 0xFFFFFFFFull) return 0;
    }
    return static_cast<DWORD>(value);
}

[[nodiscard]] inline RestartLaunchArgs parseRestartArgsFromArgv(int argc, const wchar_t* const* argv,
                                                                DWORD selfPid) noexcept {
    RestartLaunchArgs result{};
    if (!argv || argc <= 1) return result;
    constexpr std::wstring_view kWaitPidPrefix = L"--wait-pid=";
    for (int index = 1; index < argc; ++index) {
        if (!argv[index]) continue;
        const std::wstring_view arg(argv[index]);
        if (arg == L"--restarting") {
            result.restarting = true;
            continue;
        }
        DWORD parsed = 0;
        if (arg.starts_with(kWaitPidPrefix)) {
            parsed = parsePidDigits(arg.substr(kWaitPidPrefix.size()));
        } else if (arg == L"--wait-pid" && index + 1 < argc && argv[index + 1]) {
            parsed = parsePidDigits(argv[index + 1]);
        }
        if (parsed != 0 && parsed != selfPid) {
            result.waitPid = parsed;
            result.restarting = true;
        }
    }
    return result;
}

[[nodiscard]] inline std::wstring buildRestartCommandLine(std::wstring_view exePath, DWORD currentPid) {
    return L"\"" + std::wstring(exePath) + L"\" --restarting --wait-pid=" + std::to_wstring(currentPid);
}

struct RetryBudget {
    DWORD totalTimeoutMs = 5000;
    DWORD initialBackoffMs = 25;
    DWORD maxBackoffMs = 200;
};

struct MutexAcquireResult {
    HANDLE handle = nullptr;
    DWORD lastError = ERROR_SUCCESS;
    bool acquired = false;
    bool alreadyExists = false;
    bool timedOut = false;
    uint32_t attempts = 0;
};

[[nodiscard]] inline MutexAcquireResult acquireSingleInstanceMutexWithRetry(const std::wstring& mutexName,
                                                                            bool retryOnAlreadyExists,
                                                                            RetryBudget budget = {}) noexcept {
    MutexAcquireResult result{};
    const ULONGLONG startTick = GetTickCount64();
    DWORD backoffMs = (std::max)(DWORD{1}, budget.initialBackoffMs);
    const DWORD maxBackoffMs = (std::max)(backoffMs, budget.maxBackoffMs);

    while (true) {
        ++result.attempts;
        SetLastError(ERROR_SUCCESS);
        HANDLE handle = CreateMutexW(nullptr, FALSE, mutexName.c_str());
        const DWORD err = GetLastError();
        if (handle && err != ERROR_ALREADY_EXISTS) {
            result.handle = handle;
            result.lastError = ERROR_SUCCESS;
            result.acquired = true;
            return result;
        }
        if (handle) {
            CloseHandle(handle);
        }
        result.lastError = err != ERROR_SUCCESS ? err : ERROR_ALREADY_EXISTS;
        result.alreadyExists = (result.lastError == ERROR_ALREADY_EXISTS);
        if (!retryOnAlreadyExists || !result.alreadyExists) {
            return result;
        }
        const ULONGLONG elapsed = GetTickCount64() - startTick;
        if (elapsed >= budget.totalTimeoutMs) {
            result.timedOut = true;
            return result;
        }
        const DWORD remaining = static_cast<DWORD>(budget.totalTimeoutMs - elapsed);
        Sleep((std::min)(backoffMs, remaining));
        backoffMs = (std::min)(maxBackoffMs, backoffMs <= (maxBackoffMs / 2) ? backoffMs * 2 : maxBackoffMs);
    }
}

struct PipeCreateResult {
    HANDLE handle = INVALID_HANDLE_VALUE;
    DWORD lastError = ERROR_SUCCESS;
    bool created = false;
    bool timedOut = false;
    uint32_t attempts = 0;
};

[[nodiscard]] inline PipeCreateResult
createFirstInstancePipeWithRetry(const std::wstring& pipePath, DWORD openMode, DWORD pipeMode, DWORD maxInstances,
                                 DWORD outBufferSize, DWORD inBufferSize, DWORD defaultTimeout,
                                 SECURITY_ATTRIBUTES* securityAttributes,
                                 RetryBudget budget = RetryBudget{3000, 25, 150}) noexcept {
    PipeCreateResult result{};
    const ULONGLONG startTick = GetTickCount64();
    DWORD backoffMs = (std::max)(DWORD{1}, budget.initialBackoffMs);
    const DWORD maxBackoffMs = (std::max)(backoffMs, budget.maxBackoffMs);

    while (true) {
        ++result.attempts;
        SetLastError(ERROR_SUCCESS);
        HANDLE handle = CreateNamedPipeW(pipePath.c_str(), openMode, pipeMode, maxInstances, outBufferSize,
                                         inBufferSize, defaultTimeout, securityAttributes);
        if (handle != INVALID_HANDLE_VALUE) {
            result.handle = handle;
            result.lastError = ERROR_SUCCESS;
            result.created = true;
            return result;
        }
        const DWORD err = GetLastError();
        result.lastError = err;
        const bool retryable = (err == ERROR_ACCESS_DENIED || err == ERROR_PIPE_BUSY);
        if (!retryable) {
            return result;
        }
        const ULONGLONG elapsed = GetTickCount64() - startTick;
        if (elapsed >= budget.totalTimeoutMs) {
            result.timedOut = true;
            return result;
        }
        const DWORD remaining = static_cast<DWORD>(budget.totalTimeoutMs - elapsed);
        Sleep((std::min)(backoffMs, remaining));
        backoffMs = (std::min)(maxBackoffMs, backoffMs <= (maxBackoffMs / 2) ? backoffMs * 2 : maxBackoffMs);
    }
}

[[nodiscard]] inline bool
notifyExistingInstanceViaPipe(const std::wstring& pipePath, DWORD timeoutMs = 300,
                              std::string_view payload = "{\"version\":1,\"command\":\"refresh\"}\n") noexcept {
    if (pipePath.empty() || payload.empty()) return false;
    const ULONGLONG startTick = GetTickCount64();
    auto remainingMs = [&]() noexcept -> DWORD {
        const ULONGLONG elapsed = GetTickCount64() - startTick;
        if (elapsed >= timeoutMs) return 0;
        return static_cast<DWORD>(timeoutMs - elapsed);
    };

    HANDLE pipe = INVALID_HANDLE_VALUE;
    while (true) {
        pipe = CreateFileW(pipePath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                           FILE_FLAG_OVERLAPPED, nullptr);
        if (pipe != INVALID_HANDLE_VALUE) break;
        const DWORD err = GetLastError();
        const DWORD rem = remainingMs();
        if (err == ERROR_PIPE_BUSY && rem > 0) {
            if (!WaitNamedPipeW(pipePath.c_str(), rem)) return false;
            continue;
        }
        return false;
    }

    HANDLE ioEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ioEvent) {
        CloseHandle(pipe);
        return false;
    }

    bool sent = false;
    {
        OVERLAPPED writeOv{};
        writeOv.hEvent = ioEvent;
        DWORD written = 0;
        BOOL writeOk = WriteFile(pipe, payload.data(), static_cast<DWORD>(payload.size()), nullptr, &writeOv);
        if (!writeOk && GetLastError() == ERROR_IO_PENDING) {
            const DWORD rem = remainingMs();
            if (rem > 0 && WaitForSingleObject(ioEvent, rem) == WAIT_OBJECT_0) {
                writeOk = GetOverlappedResult(pipe, &writeOv, &written, FALSE);
            } else {
                CancelIoEx(pipe, &writeOv);
                GetOverlappedResult(pipe, &writeOv, &written, TRUE);
                writeOk = FALSE;
            }
        } else if (writeOk) {
            writeOk = GetOverlappedResult(pipe, &writeOv, &written, FALSE);
        }
        sent = (writeOk != FALSE) && (written == static_cast<DWORD>(payload.size()));
    }

    if (sent) {
        const DWORD rem = remainingMs();
        if (rem > 0) {
            ResetEvent(ioEvent);
            OVERLAPPED readOv{};
            readOv.hEvent = ioEvent;
            char replyBuf[256]{};
            DWORD bytesRead = 0;
            BOOL readOk = ReadFile(pipe, replyBuf, sizeof(replyBuf), nullptr, &readOv);
            if (!readOk && GetLastError() == ERROR_IO_PENDING) {
                if (WaitForSingleObject(ioEvent, rem) == WAIT_OBJECT_0) {
                    GetOverlappedResult(pipe, &readOv, &bytesRead, FALSE);
                } else {
                    CancelIoEx(pipe, &readOv);
                    GetOverlappedResult(pipe, &readOv, &bytesRead, TRUE);
                }
            } else if (readOk) {
                GetOverlappedResult(pipe, &readOv, &bytesRead, FALSE);
            }
        }
    }

    CloseHandle(ioEvent);
    CloseHandle(pipe);
    return sent;
}

enum class SingletonStartupOutcome {
    Acquired,
    AlreadyRunningWoken,
    Failed,
};

struct SingletonStartupResult {
    SingletonStartupOutcome outcome = SingletonStartupOutcome::Failed;
    HANDLE mutexHandle = nullptr;
    DWORD lastError = ERROR_SUCCESS;
    bool wakePipeNotified = false;
    bool timedOut = false;
    uint32_t attempts = 0;

    [[nodiscard]] int32_t toRunStatus() const noexcept {
        switch (outcome) {
        case SingletonStartupOutcome::Acquired:
            return kRunStatusOk;
        case SingletonStartupOutcome::AlreadyRunningWoken:
            return kRunStatusAlreadyRunningWoken;
        case SingletonStartupOutcome::Failed:
        default:
            return kRunStatusFailed;
        }
    }
};

[[nodiscard]] inline SingletonStartupResult acquireOrWakeSingleInstance(const std::wstring& mutexName,
                                                                        const std::wstring& pipeName,
                                                                        const RestartLaunchArgs& launchArgs,
                                                                        RetryBudget restartMutexBudget = {},
                                                                        DWORD wakeTimeoutMs = 300) {
    SingletonStartupResult out{};
    const bool isRestart = launchArgs.isRestartMode();
    const MutexAcquireResult acquired = acquireSingleInstanceMutexWithRetry(mutexName, isRestart, restartMutexBudget);
    out.lastError = acquired.lastError;
    out.timedOut = acquired.timedOut;
    out.attempts = acquired.attempts;
    if (acquired.acquired) {
        out.outcome = SingletonStartupOutcome::Acquired;
        out.mutexHandle = acquired.handle;
        return out;
    }
    if (!isRestart && acquired.alreadyExists) {
        const std::wstring pipePath = L"\\\\.\\pipe\\" + pipeName;
        out.wakePipeNotified = notifyExistingInstanceViaPipe(pipePath, wakeTimeoutMs);
        out.outcome = SingletonStartupOutcome::AlreadyRunningWoken;
        out.lastError = ERROR_ALREADY_EXISTS;
        return out;
    }
    out.outcome = SingletonStartupOutcome::Failed;
    return out;
}

} // namespace island
