#include "win_ipc_client.h"
#include <chrono>
#include <vector>

namespace dotisle::center {

namespace {

std::wstring utf8ToWide(std::string_view s) {
    if (s.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}

bool waitOverlapped(HANDLE pipe, OVERLAPPED& ov, DWORD timeoutMs, DWORD& transferred) {
    const DWORD wait = WaitForSingleObject(ov.hEvent, timeoutMs);
    if (wait != WAIT_OBJECT_0) {
        CancelIoEx(pipe, &ov);
        GetOverlappedResult(pipe, &ov, &transferred, TRUE);
        return false;
    }
    return GetOverlappedResult(pipe, &ov, &transferred, FALSE) != FALSE;
}

} // namespace

WinIpcClient::WinIpcClient(std::string pipeName, HWND notifyWindow)
    : pipeName_(pipeName.empty() ? std::string(kDefaultPipeName) : std::move(pipeName)),
      notifyWindow_(notifyWindow) {}

WinIpcClient::~WinIpcClient() {
    stop();
}

void WinIpcClient::start() {
    if (worker_.joinable()) return;
    worker_ = std::jthread([this](std::stop_token st) { workerLoop(st); });
}

void WinIpcClient::stop() {
    if (worker_.joinable()) {
        worker_.request_stop();
        cv_.notify_all();
        worker_.join();
    }
}

void WinIpcClient::enqueueCommand(std::string command, json::Value value) {
    {
        std::scoped_lock lock(mutex_);
        queue_.push_back(PendingCommand{std::move(command), std::move(value)});
    }
    cv_.notify_one();
}

void WinIpcClient::requestImmediateRefresh() {
    {
        std::scoped_lock lock(mutex_);
        refreshRequested_ = true;
    }
    cv_.notify_one();
}

IslandSnapshot WinIpcClient::latestSnapshot() const {
    std::scoped_lock lock(mutex_);
    return latest_;
}

bool WinIpcClient::tryPipeOnce(
    std::string_view requestLine,
    std::string& replyLine,
    bool& delivered,
    std::string& errorOut) {
    delivered = false;
    const std::wstring fullPath = L"\\\\.\\pipe\\" + utf8ToWide(pipeName_);
    const ULONGLONG deadline = GetTickCount64() + 1800ULL;

    HANDLE pipe = INVALID_HANDLE_VALUE;
    while (true) {
        if (WaitNamedPipeW(fullPath.c_str(), 100)) {
            pipe = CreateFileW(
                fullPath.c_str(),
                GENERIC_READ | GENERIC_WRITE,
                0,
                nullptr,
                OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED,
                nullptr);
            if (pipe != INVALID_HANDLE_VALUE) break;
            const DWORD err = GetLastError();
            if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PIPE_BUSY && err != ERROR_PIPE_CONNECTED) {
                errorOut = "无法打开灵动岛命名管道";
                return false;
            }
        }
        if (GetTickCount64() >= deadline) {
            errorOut = "灵动岛未连接，请先启动 LyricIsland.exe";
            return false;
        }
        Sleep(15);
    }

    struct HandleGuard {
        HANDLE h = INVALID_HANDLE_VALUE;
        ~HandleGuard() {
            if (h && h != INVALID_HANDLE_VALUE) CloseHandle(h);
        }
    };
    HandleGuard pipeGuard{pipe};
    HandleGuard evGuard{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    if (!evGuard.h) {
        errorOut = "无法创建管道同步事件";
        return false;
    }

    // Write full newline-delimited request
    size_t totalWritten = 0;
    while (totalWritten < requestLine.size()) {
        OVERLAPPED ov{};
        ov.hEvent = evGuard.h;
        ResetEvent(evGuard.h);
        DWORD written = 0;
        const DWORD chunk = static_cast<DWORD>(requestLine.size() - totalWritten);
        const BOOL ok = WriteFile(pipe, requestLine.data() + totalWritten, chunk, &written, &ov);
        if (!ok) {
            if (GetLastError() != ERROR_IO_PENDING) {
                delivered = totalWritten > 0;
                errorOut = "管道写入失败";
                return false;
            }
            if (!waitOverlapped(pipe, ov, 3000, written)) {
                delivered = totalWritten > 0;
                errorOut = "管道写入超时";
                return false;
            }
        }
        totalWritten += written;
    }
    delivered = true;

    // Read until '\n'
    replyLine.clear();
    char buf[4096];
    const ULONGLONG readDeadline = GetTickCount64() + 5000ULL;
    while (replyLine.find('\n') == std::string::npos) {
        const ULONGLONG now = GetTickCount64();
        if (now >= readDeadline) {
            errorOut = "灵动岛响应超时";
            return false;
        }
        OVERLAPPED ov{};
        ov.hEvent = evGuard.h;
        ResetEvent(evGuard.h);
        DWORD got = 0;
        const DWORD waitMs = static_cast<DWORD>(readDeadline - now);
        const BOOL ok = ReadFile(pipe, buf, sizeof(buf), &got, &ov);
        if (!ok) {
            const DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING) {
                if (!waitOverlapped(pipe, ov, waitMs, got)) {
                    errorOut = "灵动岛响应超时";
                    return false;
                }
            } else if (err == ERROR_MORE_DATA) {
                // Continue reading
            } else {
                errorOut = "管道读取失败";
                return false;
            }
        }
        if (got == 0) break;
        replyLine.append(buf, got);
        if (replyLine.size() > 2 * 1024 * 1024) {
            errorOut = "灵动岛响应过大";
            return false;
        }
    }

    const size_t nl = replyLine.find('\n');
    if (nl != std::string::npos) {
        replyLine.resize(nl);
    }
    return !replyLine.empty();
}

IpcReply WinIpcClient::sendRoundTrip(std::string_view command, const json::Value& value, bool readonly) {
    const std::string request = encodeIpcRequest(command, value);
    const int attempts = readonly ? 3 : 2;
    std::string lastError;
    for (int round = 0; round < attempts; ++round) {
        if (round > 0) Sleep(100);
        std::string replyLine;
        bool delivered = false;
        std::string err;
        if (tryPipeOnce(request, replyLine, delivered, err)) {
            return decodeIpcReply(replyLine);
        }
        lastError = err;
        if (delivered && !readonly) break;
    }
    IpcReply failed;
    failed.ok = false;
    failed.message = lastError.empty() ? "灵动岛未连接" : lastError;
    return failed;
}

void WinIpcClient::workerLoop(std::stop_token stopToken) {
    while (!stopToken.stop_requested()) {
        std::deque<PendingCommand> batch;
        bool doRefresh = false;
        {
            std::unique_lock lock(mutex_);
            cv_.wait_for(lock, std::chrono::milliseconds(1200), [&]() {
                return stopToken.stop_requested() || !queue_.empty() || refreshRequested_;
            });
            if (stopToken.stop_requested()) break;
            batch.swap(queue_);
            doRefresh = refreshRequested_ || batch.empty();
            refreshRequested_ = false;
        }

        for (const auto& cmd : batch) {
            if (stopToken.stop_requested()) break;
            (void)sendRoundTrip(cmd.command, cmd.value, cmd.command == "state");
            doRefresh = true;
        }

        if (doRefresh && !stopToken.stop_requested()) {
            std::string replyLine;
            bool delivered = false;
            std::string err;
            IslandSnapshot snap;
            if (tryPipeOnce(encodeIpcRequest("state"), replyLine, delivered, err)) {
                snap = parseStateSnapshot(replyLine);
            } else {
                snap.connected = false;
                snap.errorMessage = err;
            }
            {
                std::scoped_lock lock(mutex_);
                latest_ = std::move(snap);
            }
            if (notifyWindow_ && IsWindow(notifyWindow_)) {
                PostMessageW(notifyWindow_, kWmSnapshotReady, 0, 0);
            }
        }
    }
}

} // namespace dotisle::center
