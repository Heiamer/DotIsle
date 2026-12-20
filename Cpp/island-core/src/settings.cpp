#include "host.h"
#include "media.h"
#include "model.h"
#include "pipe_name.h"
#include <shellapi.h>
#include <sddl.h>
#include <roapi.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <string_view>
#include <vector>
#include <winrt/Windows.Data.Json.h>

namespace island {
using namespace winrt::Windows::Data::Json;
namespace fs = std::filesystem;

std::wstring environment(const wchar_t* key) {
    std::wstring value(GetEnvironmentVariableW(key, nullptr, 0), L'\0');
    if (!value.empty()) value.resize(GetEnvironmentVariableW(key, value.data(), static_cast<DWORD>(value.size())));
    return value;
}

static DWORD parseWaitPidArg() noexcept {
    int count = 0;
    std::unique_ptr<LPWSTR, decltype(&LocalFree)> args(CommandLineToArgvW(GetCommandLineW(), &count), LocalFree);
    if (!args) return 0;
    auto parseDigits = [](std::wstring_view raw) noexcept -> DWORD {
        if (raw.empty()) return 0;
        uint64_t value = 0;
        for (wchar_t ch : raw) {
            if (ch < L'0' || ch > L'9') return 0;
            value = value * 10 + static_cast<uint64_t>(ch - L'0');
            if (value > 0xFFFFFFFFull) return 0;
        }
        return static_cast<DWORD>(value);
    };
    const DWORD selfPid = GetCurrentProcessId();
    for (int index = 1; index < count; ++index) {
        const std::wstring_view arg(args.get()[index]);
        DWORD parsed = 0;
        constexpr std::wstring_view kPrefix = L"--wait-pid=";
        if (arg.starts_with(kPrefix)) {
            parsed = parseDigits(arg.substr(kPrefix.size()));
        } else if (arg == L"--wait-pid" && index + 1 < count) {
            parsed = parseDigits(args.get()[index + 1]);
        }
        if (parsed != 0 && parsed != selfPid) return parsed;
    }
    return 0;
}

static fs::path dataDirectory() {
    int count = 0;
    std::unique_ptr<LPWSTR, decltype(&LocalFree)> args(CommandLineToArgvW(GetCommandLineW(), &count), LocalFree);
    for (int index = 1; args && index + 1 < count; ++index) {
        if (std::wstring_view(args.get()[index]) == L"--data-dir") return args.get()[index + 1];
    }
    auto data = environment(L"LYRICISLAND_NATIVE_DATA");
    if (!data.empty()) return data;
    wchar_t path[32768]{};
    GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    auto base = fs::path(path).parent_path();
    if (fs::exists(base / L"Portable.json")) return base / L"Data";
    std::ifstream file(base / L"Installed.json", std::ios::binary);
    if (file) {
        std::string raw(std::istreambuf_iterator<char>(file), {});
        JsonObject installed{nullptr};
        if (JsonObject::TryParse(winrt::to_hstring(raw), installed)) {
            auto dir = installed.GetNamedString(L"dataDirectory", L"");
            if (!dir.empty()) return dir.c_str();
        }
    }
    return fs::path(environment(L"APPDATA")) / L"DotIsle" / L"V3";
}

std::string handleSettingsRequest(const Settings& server, Model& model, std::string_view line, bool& exitRequested) {
    JsonObject request{nullptr};
    if (!JsonObject::TryParse(winrt::to_hstring(line), request) || request.GetNamedNumber(L"version", 0) != 1)
        return "{\"success\":false,\"error\":\"invalid v1 request\",\"message\":\"invalid v1 request\"}\n";
    const auto command = request.GetNamedString(L"command", L"");
    if (command == L"exit" || command == L"prepareUpdateExit" || command == L"ping" || command == L"heartbeat") {
        if (command == L"prepareUpdateExit" || command == L"exit") model.flush();
        exitRequested = command == L"exit" || command == L"prepareUpdateExit";
        return "{\"success\":true}\n";
    }
    if (command == L"restart") {
        model.flush();
        if (server.name.starts_with(L"LyricIsland.Settings.test.")) {
            return "{\"success\":true,\"restarted\":false,\"skippedForTest\":true}\n";
        }
        wchar_t exe[32768]{};
        GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --wait-pid=" + std::to_wstring(GetCurrentProcessId());
        if (CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            exitRequested = true;
            return "{\"success\":true,\"restarted\":true}\n";
        }
        return "{\"success\":false,\"error\":\"restart failed\",\"message\":\"无法启动新实例\"}\n";
    }
    JsonObject state;
    state.SetNamedValue(L"success", JsonValue::CreateBooleanValue(true));
    if (command != L"state") {
        model.dispatch(command, request.GetNamedValue(L"value", nil()), state);
        return winrt::to_string(state.Stringify()) + "\n";
    }
    const uint64_t currentRevision = model.refreshStateRevision();
    auto readSinceRevision = [&](uint64_t& out) -> bool {
        auto checkObj = [&](const JsonObject& obj) -> bool {
            if (auto v = obj.TryLookup(L"sinceRevision"); v && v.ValueType() == JsonValueType::Number) {
                double n = v.GetNumber();
                if (std::isfinite(n) && n > 0) {
                    out = static_cast<uint64_t>(n);
                    return true;
                }
            }
            return false;
        };
        if (checkObj(request)) return true;
        if (auto val = request.TryLookup(L"value"); val && val.ValueType() == JsonValueType::Object) {
            return checkObj(val.GetObject());
        }
        return false;
    };
    uint64_t sinceRevision = 0;
    if (readSinceRevision(sinceRevision) && sinceRevision == currentRevision) {
        return "{\"success\":true,\"unchanged\":true,\"stateRevision\":" + std::to_string(currentRevision) + "}\n";
    }
    state.SetNamedValue(L"version", JsonValue::CreateStringValue(L"5.6.3"));
    state.SetNamedValue(L"renderer", JsonValue::CreateStringValue(L"Direct2D 1.1 POC"));
    state.SetNamedValue(L"processId", JsonValue::CreateNumberValue(GetCurrentProcessId()));
    state.SetNamedValue(L"dataDirectory", JsonValue::CreateStringValue(server.data));
    model.snapshot(state);
    state.SetNamedValue(L"islandVisible", JsonValue::CreateBooleanValue(server.visible.load()));
    state.SetNamedValue(L"foregroundFullscreen", JsonValue::CreateBooleanValue(server.fullscreen.load()));
    state.SetNamedValue(L"expanded", JsonValue::CreateBooleanValue(server.tier.load() == 2));
    const auto live = server.live.load();
    if (server.media) {
        const std::wstring backendLabel =
            (live && !live->backend.empty()) ? live->backend : std::wstring(L"Windows GSMTC");
        state.SetNamedValue(L"mediaBackend", JsonValue::CreateStringValue(backendLabel));
        state.SetNamedValue(L"sourceId", JsonValue::CreateStringValue(live ? live->source : std::wstring{}));
        auto receipt = server.media->receipt.load();
        auto id = receipt >> 1;
        if (id) {
            JsonObject status;
            status.SetNamedValue(L"id", JsonValue::CreateNumberValue(static_cast<double>(id)));
            status.SetNamedValue(L"state", JsonValue::CreateStringValue((receipt & 1) ? L"confirmed" : L"failed"));
            state.SetNamedValue(L"mediaCommand", status);
        }
    }
    state.SetNamedValue(L"mediaMode", JsonValue::CreateStringValue(!live          ? L"demo"
                                                                   : live->failed ? L"unavailable"
                                                                   : live->ready  ? L"live"
                                                                                  : L"starting"));
    state.SetNamedValue(L"isPlaying", JsonValue::CreateBooleanValue(live ? live->playing : server.playing.load()));
    state.SetNamedValue(L"title", JsonValue::CreateStringValue(live                      ? live->title.c_str()
                                                               : server.alternate.load() ? L"Nightfall"
                                                                                         : L"Afterglow"));
    state.SetNamedValue(L"artist", JsonValue::CreateStringValue(live ? live->artist.c_str() : L"DotIsle"));
    state.SetNamedValue(L"currentLine", JsonValue::CreateStringValue(live                      ? live->line.c_str()
                                                                     : server.alternate.load() ? L"夜の向こう"
                                                                                               : L"晚风经过海岸"));
    state.SetNamedValue(L"canSeek", JsonValue::CreateBooleanValue(!live || live->canSeek));
    state.SetNamedValue(L"hasCover", JsonValue::CreateBooleanValue(!live || live->artwork));
    state.SetNamedValue(L"coverVersion", JsonValue::CreateNumberValue(live ? live->coverVersion : 0));
    state.SetNamedValue(L"duration", JsonValue::CreateNumberValue(live ? live->duration : 216));
    state.SetNamedValue(L"position", JsonValue::CreateNumberValue(live ? live->position : server.seconds.load()));
    std::wstring existingCoverPath;
    if (auto prev = state.TryLookup(L"musicPreview"); prev && prev.ValueType() == JsonValueType::Object) {
        if (auto cp = prev.GetObject().TryLookup(L"coverPath"); cp && cp.ValueType() == JsonValueType::String) {
            existingCoverPath = cp.GetString();
        }
    }
    auto music = Object::Parse(LR"({"width":404,"background":"#1B1F25","accent":"#A9E6CD","coverPath":""})");
    if (!existingCoverPath.empty()) music.SetNamedValue(L"coverPath", str(existingCoverPath));
    auto lyric = Object::Parse(LR"({"currentTranslation":"","nextLine":""})");
    lyric.SetNamedValue(L"currentLine", state.Lookup(L"currentLine"));
    if (live) {
        lyric.SetNamedValue(L"currentTranslation", str(live->translation));
        lyric.SetNamedValue(L"nextLine", str(live->nextLine));
        lyric.SetNamedValue(L"wordStart", num(live->wordStart));
        lyric.SetNamedValue(L"wordEnd", num(live->wordEnd));
        lyric.SetNamedValue(L"wordFraction", num(live->wordFraction));
    }
    music.SetNamedValue(L"lyricFrame", lyric);
    music.SetNamedValue(L"lyric", state.Lookup(L"currentLine"));
    music.SetNamedValue(L"secondary", state.Lookup(L"artist"));
    music.SetNamedValue(L"elapsed", state.Lookup(L"position"));
    music.SetNamedValue(L"duration", state.Lookup(L"duration"));
    double duration = state.GetNamedNumber(L"duration");
    music.SetNamedValue(L"progress",
                        num(duration > 0 ? std::clamp(state.GetNamedNumber(L"position") / duration, 0., 1.) : 0.));
    state.SetNamedValue(L"musicPreview", music);
    if (live) {
        state.SetNamedValue(L"player", str(live->source));
        state.SetNamedValue(L"activeSource", str(live->source));
        state.SetNamedValue(L"lyricSource", str(live->line.empty() ? L"" : L"Local"));
    }
    state.SetNamedValue(L"pocLiked", JsonValue::CreateBooleanValue(server.liked.load()));
    state.SetNamedValue(L"pocMuted", JsonValue::CreateBooleanValue(server.muted.load()));
    state.SetNamedValue(L"rendererGeneration", JsonValue::CreateNumberValue(server.generation.load()));
    state.SetNamedValue(L"renderFrames", JsonValue::CreateNumberValue(static_cast<double>(server.frames.load())));
    state.SetNamedValue(L"stateRevision", JsonValue::CreateNumberValue(static_cast<double>(currentRevision)));
    return winrt::to_string(state.Stringify()) + "\n";
}

struct LocalFreeDeleter {
    void operator()(void* ptr) const noexcept {
        if (ptr) LocalFree(ptr);
    }
};

struct OwnerOnlySecurityAttributes {
    SECURITY_ATTRIBUTES attributes{};
    std::unique_ptr<void, LocalFreeDeleter> descriptor;

    SECURITY_ATTRIBUTES* get() noexcept { return descriptor ? &attributes : nullptr; }
};

static bool buildOwnerOnlyPipeSecurity(OwnerOnlySecurityAttributes& out) {
    UniqueHandle token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, token.put())) return false;

    DWORD needed = 0;
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &needed);
    if (needed == 0 || GetLastError() != ERROR_INSUFFICIENT_BUFFER) return false;

    std::vector<BYTE> buffer(needed);
    if (!GetTokenInformation(token.get(), TokenUser, buffer.data(), needed, &needed)) return false;

    const auto* tokenUser = reinterpret_cast<const TOKEN_USER*>(buffer.data());
    if (!tokenUser || !tokenUser->User.Sid) {
        SetLastError(ERROR_ACCESS_DENIED);
        return false;
    }

    LPWSTR rawSid = nullptr;
    if (!ConvertSidToStringSidW(tokenUser->User.Sid, &rawSid) || !rawSid) return false;
    std::unique_ptr<wchar_t, LocalFreeDeleter> sidString(rawSid);

    // Protected DACL granting GENERIC_READ | GENERIC_WRITE exclusively to the current user SID.
    const std::wstring sddl = std::wstring(L"D:P(A;;GRGW;;;") + sidString.get() + L")";
    PSECURITY_DESCRIPTOR rawSd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &rawSd, nullptr) ||
        !rawSd) {
        return false;
    }

    out.descriptor.reset(rawSd);
    out.attributes.nLength = sizeof(SECURITY_ATTRIBUTES);
    out.attributes.lpSecurityDescriptor = out.descriptor.get();
    out.attributes.bInheritHandle = FALSE;
    return true;
}

static void serve(Settings& server, HWND window, std::promise<void>& started) {
    constexpr size_t kMaxPipeInstances = 8;
    struct PipeSlot {
        enum class Phase { Connecting, Reading };
        UniqueHandle pipe;
        UniqueHandle event;
        OVERLAPPED overlapped{};
        Phase phase = Phase::Connecting;
        bool pendingIo = false;
        char buffer[4096]{};
        std::string pending;
    };

    const auto path = L"\\\\.\\pipe\\" + server.name;
    OwnerOnlySecurityAttributes pipeSecurity;
    if (!buildOwnerOnlyPipeSecurity(pipeSecurity)) winrt::throw_last_error();
    const DWORD waitPid = parseWaitPidArg();
    const ULONGLONG pipeDeadline = GetTickCount64() + (waitPid != 0 ? 3000ull : 250ull);

    std::array<PipeSlot, kMaxPipeInstances> slots;
    for (size_t i = 0; i < kMaxPipeInstances; ++i) {
        const DWORD openMode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | (i == 0 ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0);
        while (true) {
            slots[i].pipe.reset(CreateNamedPipeW(
                path.c_str(), openMode, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                static_cast<DWORD>(kMaxPipeInstances), 65536, 65536, 0, pipeSecurity.get()));
            if (slots[i].pipe) break;
            const DWORD pipeErr = GetLastError();
            if (i == 0 && pipeErr == ERROR_ACCESS_DENIED && GetTickCount64() < pipeDeadline) {
                Sleep(50);
                continue;
            }
            SetLastError(pipeErr);
            winrt::throw_last_error();
        }
        slots[i].event.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        if (!slots[i].event) winrt::throw_last_error();
    }
    UniqueHandle writeEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!writeEvent) winrt::throw_last_error();

    Model model(server, window);
    constexpr unsigned kMaxConsecutiveServiceFailures = 16;
    unsigned consecutiveFailures = 0;
    auto runIsolated = [&](const char* stage, auto&& fn) {
        try {
            fn();
            consecutiveFailures = 0;
        } catch (const winrt::hresult_error& failure) {
            ++consecutiveFailures;
            std::fprintf(stderr, "DotIsle: settings %s failed (%u/%u): 0x%08lX %s\n", stage, consecutiveFailures,
                         kMaxConsecutiveServiceFailures, static_cast<unsigned long>(failure.code()),
                         winrt::to_string(failure.message()).c_str());
        } catch (const std::exception& failure) {
            ++consecutiveFailures;
            std::fprintf(stderr, "DotIsle: settings %s failed (%u/%u): %s\n", stage, consecutiveFailures,
                         kMaxConsecutiveServiceFailures, failure.what());
        } catch (const wchar_t* message) {
            ++consecutiveFailures;
            std::fprintf(stderr, "DotIsle: settings %s failed (%u/%u): %ls\n", stage, consecutiveFailures,
                         kMaxConsecutiveServiceFailures, message ? message : L"");
        } catch (...) {
            ++consecutiveFailures;
            std::fprintf(stderr, "DotIsle: settings %s failed (%u/%u): unknown exception\n", stage, consecutiveFailures,
                         kMaxConsecutiveServiceFailures);
        }
    };
    struct SlotGuard {
        std::array<PipeSlot, kMaxPipeInstances>& slots;
        ~SlotGuard() {
            for (auto& slot : slots) {
                if (slot.pipe && slot.pendingIo) {
                    CancelIoEx(slot.pipe.get(), &slot.overlapped);
                    DWORD ignored = 0;
                    GetOverlappedResult(slot.pipe.get(), &slot.overlapped, &ignored, TRUE);
                    slot.pendingIo = false;
                }
                if (slot.pipe) DisconnectNamedPipe(slot.pipe.get());
            }
        }
    } slotGuard{slots};

    auto beginRead = [](PipeSlot& slot) -> bool {
        slot.phase = PipeSlot::Phase::Reading;
        slot.overlapped = {};
        slot.overlapped.hEvent = slot.event.get();
        ResetEvent(slot.event.get());
        if (ReadFile(slot.pipe.get(), slot.buffer, sizeof(slot.buffer), nullptr, &slot.overlapped)) {
            slot.pendingIo = true;
            return true;
        }
        if (GetLastError() == ERROR_IO_PENDING) {
            slot.pendingIo = true;
            return true;
        }
        slot.pendingIo = false;
        return false;
    };

    auto beginConnect = [&](PipeSlot& slot) {
        for (int attempt = 0; attempt < 4; ++attempt) {
            slot.pending.clear();
            slot.phase = PipeSlot::Phase::Connecting;
            slot.pendingIo = false;
            slot.overlapped = {};
            slot.overlapped.hEvent = slot.event.get();
            ResetEvent(slot.event.get());
            if (ConnectNamedPipe(slot.pipe.get(), &slot.overlapped)) {
                if (beginRead(slot)) return;
                DisconnectNamedPipe(slot.pipe.get());
                continue;
            }
            const DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING) {
                slot.pendingIo = true;
                return;
            }
            if (err == ERROR_PIPE_CONNECTED) {
                if (beginRead(slot)) return;
                DisconnectNamedPipe(slot.pipe.get());
                continue;
            }
            DisconnectNamedPipe(slot.pipe.get());
        }
    };

    auto resetAndConnect = [&](PipeSlot& slot) {
        if (slot.pendingIo) {
            CancelIoEx(slot.pipe.get(), &slot.overlapped);
            DWORD ignored = 0;
            GetOverlappedResult(slot.pipe.get(), &slot.overlapped, &ignored, TRUE);
            slot.pendingIo = false;
        }
        DisconnectNamedPipe(slot.pipe.get());
        beginConnect(slot);
    };

    HANDLE writeEvents[]{server.stop.get(), writeEvent.get(), server.inputReady.get(), server.telemetryReady.get(),
                         server.aiSessionReady.get()};
    auto writeAll = [&](PipeSlot& slot, const std::string& response) -> bool {
        size_t offset = 0;
        while (offset < response.size()) {
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(response.size() - offset, 65536));
            OVERLAPPED async{};
            async.hEvent = writeEvent.get();
            ResetEvent(writeEvent.get());
            DWORD bytes = 0;
            if (!WriteFile(slot.pipe.get(), response.data() + offset, chunk, nullptr, &async)) {
                if (GetLastError() != ERROR_IO_PENDING) return false;
                const auto end = GetTickCount64() + 2000;
                while (true) {
                    const auto now = GetTickCount64();
                    const auto interval =
                        static_cast<DWORD>(std::min<ULONGLONG>(model.delay(), end > now ? end - now : 0));
                    const auto res =
                        MsgWaitForMultipleObjectsEx(5, writeEvents, interval, QS_HOTKEY, MWMO_INPUTAVAILABLE);
                    if (res == WAIT_OBJECT_0 + 1) break;
                    if (res == WAIT_TIMEOUT || res == WAIT_OBJECT_0 + 2 || res == WAIT_OBJECT_0 + 3 ||
                        res == WAIT_OBJECT_0 + 4 || res == WAIT_OBJECT_0 + 5) {
                        runIsolated("tick", [&] { model.tick(); });
                        if (res == WAIT_OBJECT_0 + 2) runIsolated("input", [&] { model.input(); });
                        if (res == WAIT_OBJECT_0 + 5) runIsolated("hotkey", [&] { model.hotkey(); });
                        if (consecutiveFailures >= kMaxConsecutiveServiceFailures) {
                            std::fprintf(stderr, "DotIsle: settings service hit %u consecutive failures; backing off\n",
                                         consecutiveFailures);
                            consecutiveFailures = 0;
                            Sleep(50);
                        }
                        if (GetTickCount64() < end) continue;
                    }
                    CancelIoEx(slot.pipe.get(), &async);
                    GetOverlappedResult(slot.pipe.get(), &async, &bytes, TRUE);
                    return false;
                }
            }
            if (!GetOverlappedResult(slot.pipe.get(), &async, &bytes, FALSE) || bytes == 0) return false;
            offset += bytes;
        }
        return true;
    };

    for (auto& slot : slots)
        beginConnect(slot);
    started.set_value();

    constexpr DWORD kFixedEvents = 4;
    constexpr DWORD kTotalEvents = kFixedEvents + static_cast<DWORD>(kMaxPipeInstances);
    std::array<HANDLE, kTotalEvents> events{};
    events[0] = server.stop.get();
    events[1] = server.inputReady.get();
    events[2] = server.telemetryReady.get();
    events[3] = server.aiSessionReady.get();
    for (size_t i = 0; i < kMaxPipeInstances; ++i)
        events[kFixedEvents + i] = slots[i].event.get();

    bool exitRequested = false;
    while (WaitForSingleObject(server.stop.get(), 0) == WAIT_TIMEOUT && !exitRequested) {
        const auto result =
            MsgWaitForMultipleObjectsEx(kTotalEvents, events.data(), model.delay(), QS_HOTKEY, MWMO_INPUTAVAILABLE);
        if (result == WAIT_OBJECT_0) break;
        if (result == WAIT_TIMEOUT || result == WAIT_OBJECT_0 + 1 || result == WAIT_OBJECT_0 + 2 ||
            result == WAIT_OBJECT_0 + 3 || result == WAIT_OBJECT_0 + kTotalEvents) {
            runIsolated("tick", [&] { model.tick(); });
            if (result == WAIT_OBJECT_0 + 1) runIsolated("input", [&] { model.input(); });
            if (result == WAIT_OBJECT_0 + kTotalEvents) runIsolated("hotkey", [&] { model.hotkey(); });
            if (consecutiveFailures >= kMaxConsecutiveServiceFailures) {
                std::fprintf(stderr, "DotIsle: settings service hit %u consecutive failures; backing off\n",
                             consecutiveFailures);
                consecutiveFailures = 0;
                Sleep(50);
            }
            continue;
        }
        if (result < WAIT_OBJECT_0 + kFixedEvents || result >= WAIT_OBJECT_0 + kTotalEvents) break;

        auto& slot = slots[static_cast<size_t>(result - (WAIT_OBJECT_0 + kFixedEvents))];
        DWORD bytes = 0;
        const BOOL ok = GetOverlappedResult(slot.pipe.get(), &slot.overlapped, &bytes, FALSE);
        slot.pendingIo = false;

        if (slot.phase == PipeSlot::Phase::Connecting) {
            if (!ok) {
                resetAndConnect(slot);
                continue;
            }
            if (!beginRead(slot)) resetAndConnect(slot);
            continue;
        }

        if (!ok || bytes == 0) {
            resetAndConnect(slot);
            continue;
        }
        slot.pending.append(slot.buffer, bytes);

        bool disconnect = false;
        while (!exitRequested) {
            const auto newline = slot.pending.find('\n');
            if (newline == std::string::npos) {
                if (slot.pending.size() >= 65536) disconnect = true;
                break;
            }
            std::string line = slot.pending.substr(0, newline);
            slot.pending.erase(0, newline + 1);
            std::string response;
            try {
                model.tick();
                if (WaitForSingleObject(server.inputReady.get(), 0) == WAIT_OBJECT_0) model.input();
                model.hotkey();
                response = handleSettingsRequest(server, model, line, exitRequested);
            } catch (const wchar_t* message) {
                JsonObject failure;
                failure.SetNamedValue(L"success", flag(false));
                failure.SetNamedValue(L"message", str(message));
                response = winrt::to_string(failure.Stringify()) + "\n";
            } catch (const winrt::hresult_error& failure) {
                std::fprintf(stderr, "request failed: 0x%08lX %s\n", static_cast<unsigned long>(failure.code()),
                             winrt::to_string(failure.message()).c_str());
                response = "{\"success\":false,\"message\":\"invalid request field\"}\n";
            } catch (...) {
                response = "{\"success\":false,\"message\":\"invalid request or storage failure\"}\n";
            }
            if (!writeAll(slot, response)) {
                disconnect = true;
                break;
            }
        }

        if (exitRequested) {
            PostMessageW(window, WM_CLOSE, 0, 0);
            break;
        }
        if (disconnect || !beginRead(slot)) resetAndConnect(slot);
    }
    model.tick();
    model.flush();
}

bool Settings::send(std::wstring command, std::wstring id, double revision) {
    if (!inputReady) return false;
    std::scoped_lock lock(queueLock);
    if (inputs.size() >= 64) return false;
    inputs.push_back({std::move(command), std::move(id), revision, {}});
    SetEvent(inputReady.get());
    return true;
}

bool Settings::sendPaths(std::wstring command, std::vector<std::wstring> paths, std::wstring id, double revision) {
    if (!inputReady) return false;
    std::scoped_lock lock(queueLock);
    if (inputs.size() >= 64) return false;
    inputs.push_back({std::move(command), std::move(id), revision, std::move(paths)});
    SetEvent(inputReady.get());
    return true;
}

bool consent(const Path& data);

bool Settings::start(HWND window, bool standalone) {
    const std::wstring defaultName = standalone
                                         ? L"LyricIsland.Settings.test.cpp." + std::to_wstring(GetCurrentProcessId())
                                         : std::wstring(kDefaultSettingsPipeName);
    name = resolvePipeName(environment(L"LYRICISLAND_TEST_PIPE"), defaultName);
    std::wstring key = name.starts_with(L"LyricIsland.Settings.test.") ? L"Local.LyricIsland.Native.Test." + name
                                                                       : L"Local.LyricIsland.Native.Vello.v3";
    const DWORD waitPid = parseWaitPidArg();
    if (waitPid != 0) {
        UniqueHandle priorProcess(OpenProcess(SYNCHRONIZE, FALSE, waitPid));
        if (priorProcess) {
            WaitForSingleObject(priorProcess.get(), 4000);
        }
    }
    const ULONGLONG mutexDeadline = waitPid != 0 ? (GetTickCount64() + 5000ull) : 0ull;
    while (true) {
        HANDLE createdMutex = CreateMutexW(nullptr, FALSE, key.c_str());
        const DWORD mutexErr = GetLastError();
        if (createdMutex && mutexErr != ERROR_ALREADY_EXISTS) {
            mutex.reset(createdMutex);
            break;
        }
        if (createdMutex) CloseHandle(createdMutex);
        if (waitPid != 0 && mutexErr == ERROR_ALREADY_EXISTS && GetTickCount64() < mutexDeadline) {
            Sleep(100);
            continue;
        }
        throw HRESULT_FROM_WIN32(mutexErr ? mutexErr : ERROR_ALREADY_EXISTS);
    }
    data = fs::absolute(dataDirectory()).wstring();
    auto mode = environment(L"DOTISLE_POC_MEDIA");
    if (mode == L"1" || (!standalone && mode.empty())) {
        bool fixture = name.starts_with(L"LyricIsland.Settings.test.cpp.") &&
                       environment(L"DOTISLE_POC_SOURCE") == L"island_media_fixture";
        if (!fixture && !consent(data)) return false;
        live.store(std::make_shared<Playback>());
        media = std::make_shared<Media>();
    }
    wake.reset(CreateEventW(nullptr, FALSE, FALSE, (L"Local\\DotIsle.SettingsWake." + name).c_str()));
    stop.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    inputReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    telemetryReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    aiSessionReady.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!wake || !stop || !inputReady || !telemetryReady || !aiSessionReady) throw E_FAIL;
    std::promise<void> started;
    auto future = started.get_future();
    worker = std::jthread([this, window, started = std::move(started)]() mutable {
        auto init = RoInitialize(RO_INIT_MULTITHREADED);
        try {
            winrt::check_hresult(init);
            serve(*this, window, started);
        } catch (...) {
            try {
                started.set_exception(std::current_exception());
            } catch (...) {
                std::fputs("DotIsle: settings service or final save failed\n", stderr);
                PostMessageW(window, WM_CLOSE, 0, 0);
            }
        }
        if (SUCCEEDED(init)) RoUninitialize();
    });
    future.get();
    return true;
}

Settings::~Settings() {
    if (stop) SetEvent(stop.get());
}
} // namespace island
