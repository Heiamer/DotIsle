#include "config_backup.h"
#include "dotisle_version.h"
#include "pipe_framing.h"
#include "pipe_security_win32.h"
#include "settings_merge.h"
#include "single_instance_core.h"
#include "utf8_util.h"
#include "host.h"
#include "media.h"
#include "model.h"
#include "ipc_snapshot_cache.h"
#include "media_session_core.h"
#include <array>
#include <bit>
#include <shellapi.h>
#include <roapi.h>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <vector>
#include <winrt/Windows.Data.Json.h>

namespace island {
using namespace winrt::Windows::Data::Json;
namespace fs = std::filesystem;

std::wstring environment(const wchar_t* key) {
    std::wstring value(GetEnvironmentVariableW(key,nullptr,0), L'\0');
    if (!value.empty()) value.resize(GetEnvironmentVariableW(key,value.data(),static_cast<DWORD>(value.size())));
    return value;
}

static fs::path dataDirectory() {
    int count = 0;
    std::unique_ptr<LPWSTR,decltype(&LocalFree)> args(CommandLineToArgvW(GetCommandLineW(),&count),LocalFree);
    for (int index = 1; args && index+1 < count; ++index) {
        if (std::wstring_view(args.get()[index]) == L"--data-dir") return args.get()[index+1];
    }
    auto data = environment(L"LYRICISLAND_NATIVE_DATA");
    if (!data.empty()) return data;
    wchar_t path[32768]{};
    GetModuleFileNameW(nullptr,path,ARRAYSIZE(path));
    auto base = fs::path(path).parent_path();
    if (fs::exists(base / L"Portable.json")) return base / L"Data";
    std::ifstream file(base / L"Installed.json",std::ios::binary);
    if (file) {
        std::string raw(std::istreambuf_iterator<char>(file),{});
        JsonObject installed{nullptr};
        if (JsonObject::TryParse(winrt::to_hstring(settings_merge::stripUtf8Bom(raw)),installed)) {
            auto dir = installed.GetNamedString(L"dataDirectory",L"");
            if (!dir.empty()) return dir.c_str();
        }
    }
    return fs::path(environment(L"APPDATA")) / L"DotIsle" / L"V3";
}

static ipc_cache::StateResponseKey buildStateResponseKey(const Settings& server, const Model& model) {
    ipc_cache::StateResponseKey key{};
    key.modelRevision = model.stateRevision() ^ (server.hotkeyReportRevision.load(std::memory_order_relaxed) * 0x9E3779B97F4A7C15ULL);
    key.aiQuotaRevision = model.aiQuotaRevision();
    key.calendarRevision = model.calendarRevision();
    key.updaterRevision = model.updaterRevision();
    key.serverGeneration = static_cast<uint64_t>(server.generation.load(std::memory_order_relaxed));
    // renderFrames increments on every Direct2D frame (60-144Hz); exclude it from the cache key
    // and splice the live frame counter in O(1) when returning the serialized state response.
    key.renderFrames = 0;
    key.mediaReceipt = server.media ? server.media->receipt.load(std::memory_order_relaxed) : 0;

    const auto live = server.live.load();
    const auto activity = server.activity.load();
    const auto policy = server.mediaPolicy.load();
    key.livePtr = reinterpret_cast<uintptr_t>(live.get());
    key.activityPtr = reinterpret_cast<uintptr_t>(activity.get());
    key.mediaPolicyPtr = reinterpret_cast<uintptr_t>(policy.get());

    uint32_t flags = 0;
    auto setBit = [&](uint32_t bit, bool v) {
        if (v) flags |= (1u << bit);
    };
    setBit(0, server.visible.load(std::memory_order_relaxed));
    setBit(1, server.fullscreen.load(std::memory_order_relaxed));
    setBit(2, server.fullscreenSuppressed.load(std::memory_order_relaxed));
    setBit(3, server.locked.load(std::memory_order_relaxed));
    setBit(4, server.manual.load(std::memory_order_relaxed));
    setBit(5, server.osdEnabled.load(std::memory_order_relaxed));
    setBit(6, server.bottomVisible.load(std::memory_order_relaxed));
    setBit(7, server.taskbarVisible.load(std::memory_order_relaxed));
    setBit(8, server.taskbarSuppressed.load(std::memory_order_relaxed));
    setBit(9, server.taskbarTopDock.load(std::memory_order_relaxed));
    setBit(10, server.liked.load(std::memory_order_relaxed));
    setBit(11, server.muted.load(std::memory_order_relaxed));
    setBit(12, server.playing.load(std::memory_order_relaxed));
    setBit(13, server.alternate.load(std::memory_order_relaxed));
    setBit(14, static_cast<bool>(server.bottom.load()));

    if (live) {
        key.liveCoverVersion = std::bit_cast<uint64_t>(live->coverVersion);
        key.livePositionBits = std::bit_cast<uint64_t>(live->position);
        key.liveDurationBits = std::bit_cast<uint64_t>(live->duration);
        key.liveWordFractionBits = std::bit_cast<uint64_t>(live->wordFraction);
        key.liveLineLen = static_cast<uint64_t>(live->line.size());
        setBit(15, live->playing);
        setBit(16, live->ready);
        setBit(17, live->failed);
        setBit(18, live->canSeek);
        setBit(19, static_cast<bool>(live->artwork));
        setBit(20, live->gsmtcAvailable);
    }
    setBit(21, server.rendererLoaded.load(std::memory_order_relaxed));
    setBit(22, server.residentIdle.load(std::memory_order_relaxed));

    const bool measuredCompact = activity &&
        ipc_cache::usesMeasuredCompactWidth(activity->card == Card::music, static_cast<bool>(live), activity->autoCompact);
    if (measuredCompact) {
        key.compactTargetBits = static_cast<uint64_t>(std::bit_cast<uint32_t>(server.compactTarget.load(std::memory_order_relaxed)));
        key.compactWidthBits = static_cast<uint64_t>(std::bit_cast<uint32_t>(server.compactWidth.load(std::memory_order_relaxed)));
    }
    key.fullscreenTriggerWindow = server.fullscreenTriggerWindow.load(std::memory_order_relaxed);
    key.fullscreenTriggerMonitor = server.fullscreenTriggerMonitor.load(std::memory_order_relaxed);
    key.demoSecondsBits = live ? 0 : static_cast<uint64_t>(server.seconds.load(std::memory_order_relaxed));
    key.locks = static_cast<int32_t>(server.locks.load(std::memory_order_relaxed));
    key.tier = static_cast<uint32_t>(server.tier.load(std::memory_order_relaxed));
    key.flagsBitmask = flags;
    return key;
}

static std::string reply(const Settings& server, Model& model,
                         ipc_cache::ResponseCache<ipc_cache::StateResponseKey>& stateCache,
                         std::string_view line, pipe_framing::ShutdownCoordinator& shutdownCoord, bool& closeRequested) {
    JsonObject request{nullptr};
    if (!JsonObject::TryParse(winrt::to_hstring(line),request) || request.GetNamedNumber(L"version",0) != 1)
        return "{\"success\":false,\"error\":\"invalid v1 request\",\"message\":\"invalid v1 request\"}\n";
    const auto command = request.GetNamedString(L"command",L"");
    if (pipe_framing::isGracefulCloseCommand(std::wstring_view(command))) {
        closeRequested = true;
        return "{\"success\":true,\"closed\":true}\n";
    }
    if (command == L"exit" || command==L"prepareUpdateExit" || command == L"ping" || command == L"heartbeat") {
        if (command==L"prepareUpdateExit" || command==L"exit") {
            shutdownCoord.requestExitAndShutdown([&] { model.shutdown(); });
        }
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
        std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --wait-pid " + std::to_wstring(GetCurrentProcessId());
        if (CreateProcessW(exe, cmd.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            shutdownCoord.requestExitAndShutdown([&] { model.shutdown(); });
            return "{\"success\":true,\"restarted\":true}\n";
        }
        return "{\"success\":false,\"error\":\"restart failed\",\"message\":\"无法启动新实例\"}\n";
    }
    if (command == L"exportConfigBackup") {
        model.flush();
        JsonObject resp;
        resp.SetNamedValue(L"success", flag(true));
        auto val = request.GetNamedValue(L"value", nil());
        fs::path dest;
        backup::ExportOptions opts;
        if (val && val.ValueType() == JsonValueType::Object) {
            auto obj = val.GetObject();
            auto destStr = field(obj, L"path");
            if (!destStr.empty()) dest = fs::path(destStr);
            std::optional<bool> includeClipboard;
            if (auto ic = obj.TryLookup(L"includeClipboard"); ic && ic.ValueType() == JsonValueType::Boolean) {
                includeClipboard = ic.GetBoolean();
            }
            std::optional<bool> includeClipboardImages;
            if (auto ici = obj.TryLookup(L"includeClipboardImages"); ici && ici.ValueType() == JsonValueType::Boolean) {
                includeClipboardImages = ici.GetBoolean();
            }
            opts = backup::resolveExportOptions(includeClipboard, includeClipboardImages);
        }
        auto exp = backup::exportConfigBackupWithOptions(fs::path(server.data), dest, nullptr, opts);
        if (!exp.success) {
            resp.SetNamedValue(L"success", flag(false));
            resp.SetNamedValue(L"errorCode", str(winrt::to_hstring(exp.error.code)));
            resp.SetNamedValue(L"message", str(winrt::to_hstring(exp.error.messageZh)));
            return winrt::to_string(resp.Stringify()) + "\n";
        }
        resp.SetNamedValue(L"schemaVersion", num(exp.bundle.schemaVersion));
        resp.SetNamedValue(L"appVersion", str(winrt::to_hstring(exp.bundle.appVersion)));
        resp.SetNamedValue(L"exportedAt", str(winrt::to_hstring(exp.bundle.exportedAt)));
        resp.SetNamedValue(L"checksum", str(winrt::to_hstring(exp.bundle.checksum)));
        resp.SetNamedValue(L"strippedCount", num(static_cast<double>(exp.strippedSensitiveCount)));
        resp.SetNamedValue(L"clipboardEntryCount", num(static_cast<double>(exp.clipboardEntryCount)));
        resp.SetNamedValue(L"clipboardImageCount", num(static_cast<double>(exp.clipboardImageCount)));
        resp.SetNamedValue(L"skippedImageCount", num(static_cast<double>(exp.skippedImageCount)));
        JsonArray catArr;
        for (const auto& cat : exp.strippedCategories) {
            JsonObject co;
            co.SetNamedValue(L"category", str(winrt::to_hstring(cat.category)));
            co.SetNamedValue(L"labelZh", str(winrt::to_hstring(cat.labelZh)));
            co.SetNamedValue(L"count", num(static_cast<double>(cat.count)));
            catArr.Append(co);
        }
        resp.SetNamedValue(L"strippedCategories", catArr);
        JsonArray hintArr;
        for (const auto& h : exp.reenterCredentials) {
            JsonObject ho;
            ho.SetNamedValue(L"id", str(winrt::to_hstring(h.id)));
            ho.SetNamedValue(L"titleZh", str(winrt::to_hstring(h.titleZh)));
            ho.SetNamedValue(L"locationZh", str(winrt::to_hstring(h.locationZh)));
            ho.SetNamedValue(L"reasonZh", str(winrt::to_hstring(h.reasonZh)));
            hintArr.Append(ho);
        }
        resp.SetNamedValue(L"reenterCredentials", hintArr);
        if (!exp.outputPath.empty()) {
            resp.SetNamedValue(L"path", str(exp.outputPath.wstring()));
        } else {
            JsonObject parsedBackup{nullptr};
            if (JsonObject::TryParse(winrt::to_hstring(exp.json), parsedBackup)) {
                resp.SetNamedValue(L"backup", parsedBackup);
            }
        }
        return winrt::to_string(resp.Stringify()) + "\n";
    }
    if (command == L"importConfigBackup") {
        JsonObject resp;
        resp.SetNamedValue(L"success", flag(true));
        if (server.data.empty()) {
            resp.SetNamedValue(L"success", flag(false));
            resp.SetNamedValue(L"errorCode", str(L"INVALID_DATA_DIR"));
            resp.SetNamedValue(L"message", str(L"未启用持久化数据目录"));
            return winrt::to_string(resp.Stringify()) + "\n";
        }
        auto val = request.GetNamedValue(L"value", nil());
        backup::ImportResult imp;
        if (val && val.ValueType() == JsonValueType::Object) {
            auto obj = val.GetObject();
            auto srcPath = field(obj, L"path");
            auto rawJson = field(obj, L"json");
            if (!srcPath.empty()) {
                imp = backup::importConfigBackupFile(fs::path(server.data), fs::path(srcPath));
            } else if (!rawJson.empty()) {
                imp = backup::importConfigBackupBytes(fs::path(server.data), winrt::to_string(winrt::hstring(rawJson)));
            } else if (auto bk = obj.TryLookup(L"backup"); bk && bk.ValueType() == JsonValueType::Object) {
                imp = backup::importConfigBackupBytes(fs::path(server.data), winrt::to_string(bk.Stringify()));
            } else {
                imp.error = {"MISSING_INPUT", "缺少备份文件路径或 JSON 内容", "Missing backup path or JSON payload"};
            }
        } else {
            imp.error = {"MISSING_INPUT", "缺少备份文件路径或 JSON 内容", "Missing backup path or JSON payload"};
        }
        if (!imp.success) {
            resp.SetNamedValue(L"success", flag(false));
            resp.SetNamedValue(L"errorCode", str(winrt::to_hstring(imp.error.code)));
            resp.SetNamedValue(L"message", str(winrt::to_hstring(imp.error.messageZh)));
            resp.SetNamedValue(L"transactionRolledBack", flag(imp.transactionRolledBack));
            return winrt::to_string(resp.Stringify()) + "\n";
        }
        JsonObject reloadResp;
        reloadResp.SetNamedValue(L"success", flag(true));
        model.dispatch(L"reloadSettings", nil(), reloadResp);
        if (!reloadResp.GetNamedBoolean(L"success", false)) {
            return winrt::to_string(reloadResp.Stringify()) + "\n";
        }
        resp.SetNamedValue(L"reloaded", flag(true));
        resp.SetNamedValue(L"schemaVersion", num(imp.schemaVersion));
        resp.SetNamedValue(L"appVersion", str(winrt::to_hstring(imp.appVersion)));
        resp.SetNamedValue(L"checksum", str(winrt::to_hstring(imp.checksum)));
        resp.SetNamedValue(L"strippedCount", num(static_cast<double>(imp.strippedSensitiveCount)));
        resp.SetNamedValue(L"clipboardRestoredCount", num(static_cast<double>(imp.clipboardRestoredCount)));
        resp.SetNamedValue(L"clipboardImageRestoredCount", num(static_cast<double>(imp.clipboardImageRestoredCount)));
        if (!imp.rollbackPath.empty()) {
            resp.SetNamedValue(L"rollbackPath", str(imp.rollbackPath.wstring()));
        }
        JsonArray hintArr;
        for (const auto& h : imp.reenterCredentials) {
            JsonObject ho;
            ho.SetNamedValue(L"id", str(winrt::to_hstring(h.id)));
            ho.SetNamedValue(L"titleZh", str(winrt::to_hstring(h.titleZh)));
            ho.SetNamedValue(L"locationZh", str(winrt::to_hstring(h.locationZh)));
            ho.SetNamedValue(L"reasonZh", str(winrt::to_hstring(h.reasonZh)));
            hintArr.Append(ho);
        }
        resp.SetNamedValue(L"reenterCredentials", hintArr);
        if (auto gen = reloadResp.TryLookup(L"stateGeneration")) {
            resp.SetNamedValue(L"stateGeneration", gen);
        }
        return winrt::to_string(resp.Stringify()) + "\n";
    }
    if (command == L"perfDiagnostics" && server.name.starts_with(L"LyricIsland.Settings.test.")) {
        JsonObject diag = model.perfDiagnostics();
        diag.SetNamedValue(L"success", JsonValue::CreateBooleanValue(true));
        return winrt::to_string(diag.Stringify()) + "\n";
    }
    JsonObject state;
    state.SetNamedValue(L"success",JsonValue::CreateBooleanValue(true));
    if (command!=L"state") {
        model.dispatch(command,request.GetNamedValue(L"value",nil()),state);
        if (command == L"moduleApply" && state.GetNamedBoolean(L"success", false) &&
            state.GetNamedBoolean(L"shouldExitForApply", false)) {
            shutdownCoord.requestExitAndShutdown([&] { model.shutdown(); });
        }
        return winrt::to_string(state.Stringify())+"\n";
    }
    auto appendRenderFrames = [](std::string_view prefix, uint64_t frames) {
        std::string out;
        out.reserve(prefix.size() + 40);
        out.append(prefix);
        out.append(",\"renderFrames\":");
        out.append(std::to_string(frames));
        out.append("}\n");
        return out;
    };
    model.drainAsyncResults();
    const auto responseKey = buildStateResponseKey(server, model);
    if (const auto* cached = stateCache.tryGet(responseKey)) {
        model.recordStateCacheHit();
        return appendRenderFrames(*cached, server.frames.load(std::memory_order_relaxed));
    }
    model.recordStateCacheMiss();
    state.SetNamedValue(L"version",JsonValue::CreateStringValue(DOTISLE_VERSION_WSTR));
    state.SetNamedValue(L"renderer",JsonValue::CreateStringValue(L"Direct2D 1.1 POC"));
    state.SetNamedValue(L"processId",JsonValue::CreateNumberValue(GetCurrentProcessId()));
    state.SetNamedValue(L"dataDirectory",JsonValue::CreateStringValue(server.data));
    model.snapshot(state);
    state.SetNamedValue(L"islandVisible",JsonValue::CreateBooleanValue(server.visible.load()));
    state.SetNamedValue(L"rendererLoaded",JsonValue::CreateBooleanValue(server.rendererLoaded.load()));
    state.SetNamedValue(L"residentIdle",JsonValue::CreateBooleanValue(server.residentIdle.load()));
    state.SetNamedValue(L"foregroundFullscreen",JsonValue::CreateBooleanValue(server.fullscreen.load()));
    state.SetNamedValue(L"fullscreenSuppressed",JsonValue::CreateBooleanValue(server.fullscreenSuppressed.load()));
    state.SetNamedValue(L"suppressedByFullscreen",JsonValue::CreateBooleanValue(server.fullscreenSuppressed.load()));
    state.SetNamedValue(L"fullscreenTriggerWindow",JsonValue::CreateNumberValue(static_cast<double>(server.fullscreenTriggerWindow.load())));
    state.SetNamedValue(L"fullscreenTriggerMonitor",JsonValue::CreateNumberValue(static_cast<double>(server.fullscreenTriggerMonitor.load())));
    state.SetNamedValue(L"expanded",JsonValue::CreateBooleanValue(server.tier.load()==2));
    const auto live = server.live.load();
    if (server.media) {
        const std::wstring& backendName = (live && !live->backend.empty()) ? live->backend : std::wstring(L"Windows GSMTC");
        state.SetNamedValue(L"mediaBackend",JsonValue::CreateStringValue(backendName));
        state.SetNamedValue(L"sourceId",JsonValue::CreateStringValue(live ? live->source : std::wstring{}));
        auto receipt = server.media->receipt.load();
        auto id = receipt>>1;
        if (id) {
            JsonObject status;
            status.SetNamedValue(L"id",JsonValue::CreateNumberValue(static_cast<double>(id)));
            status.SetNamedValue(L"state",JsonValue::CreateStringValue((receipt&1) ? L"confirmed" : L"failed"));
            state.SetNamedValue(L"mediaCommand",status);
        }
    }
    state.SetNamedValue(L"mediaMode",JsonValue::CreateStringValue(!live ? L"demo" : live->failed ? L"unavailable" : live->ready ? L"live" : L"starting"));
    state.SetNamedValue(L"isPlaying",JsonValue::CreateBooleanValue(live ? live->playing : server.playing.load()));
    state.SetNamedValue(L"title",JsonValue::CreateStringValue(live ? live->title.c_str() : server.alternate.load() ? L"Nightfall" : L"Afterglow"));
    state.SetNamedValue(L"artist",JsonValue::CreateStringValue(live ? live->artist.c_str() : L"DotIsle"));
    state.SetNamedValue(L"currentLine",JsonValue::CreateStringValue(live ? live->line.c_str() : server.alternate.load() ? L"夜の向こう" : L"晚风经过海岸"));
    state.SetNamedValue(L"lyric",state.Lookup(L"currentLine"));
    state.SetNamedValue(L"canSeek",JsonValue::CreateBooleanValue(!live || live->canSeek));
    const std::wstring seekStatusText = media_session::resolveSeekStatus(
        static_cast<bool>(live), !live || live->canSeek, live ? std::wstring_view(live->source) : std::wstring_view{});
    state.SetNamedValue(L"seekStatus",JsonValue::CreateStringValue(seekStatusText));
    state.SetNamedValue(L"hasCover",JsonValue::CreateBooleanValue(!live || live->artwork));
    state.SetNamedValue(L"coverVersion",JsonValue::CreateNumberValue(live ? live->coverVersion : 0));
    state.SetNamedValue(L"duration",JsonValue::CreateNumberValue(live ? live->duration : 216));
    state.SetNamedValue(L"position",JsonValue::CreateNumberValue(live ? live->position : server.seconds.load()));
    std::wstring existingCoverPath;
    if (auto prev = state.TryLookup(L"musicPreview"); prev && prev.ValueType()==JsonValueType::Object) {
        if (auto cp = prev.GetObject().TryLookup(L"coverPath"); cp && cp.ValueType()==JsonValueType::String) {
            existingCoverPath = cp.GetString();
        }
    }
    Object music;
    music.SetNamedValue(L"width", num(404));
    music.SetNamedValue(L"background", str(L"#1B1F25"));
    music.SetNamedValue(L"accent", str(L"#A9E6CD"));
    music.SetNamedValue(L"coverPath", str(existingCoverPath));
    Object lyric;
    lyric.SetNamedValue(L"currentLine", state.Lookup(L"currentLine"));
    if (live) {
        lyric.SetNamedValue(L"currentTranslation", str(live->translation));
        lyric.SetNamedValue(L"nextLine", str(live->nextLine));
        lyric.SetNamedValue(L"wordStart", num(live->wordStart));
        lyric.SetNamedValue(L"wordEnd", num(live->wordEnd));
        lyric.SetNamedValue(L"wordFraction", num(live->wordFraction));
    } else {
        lyric.SetNamedValue(L"currentTranslation", str(L""));
        lyric.SetNamedValue(L"nextLine", str(L""));
    }
    music.SetNamedValue(L"lyricFrame",lyric);
    music.SetNamedValue(L"lyric",state.Lookup(L"currentLine"));
    music.SetNamedValue(L"secondary",state.Lookup(L"artist"));
    music.SetNamedValue(L"elapsed",state.Lookup(L"position"));
    music.SetNamedValue(L"duration",state.Lookup(L"duration"));
    double duration = state.GetNamedNumber(L"duration");
    music.SetNamedValue(L"progress",num(duration>0 ? std::clamp(state.GetNamedNumber(L"position")/duration,0.,1.) : 0.));
    state.SetNamedValue(L"musicPreview",music);
    if (live) {
        state.SetNamedValue(L"player",str(live->source));
        state.SetNamedValue(L"activeSource",str(live->source));
        state.SetNamedValue(L"lyricSource",str(live->line.empty() ? L"" : L"Local"));
    }
    state.SetNamedValue(L"pocLiked",JsonValue::CreateBooleanValue(server.liked.load()));
    state.SetNamedValue(L"pocMuted",JsonValue::CreateBooleanValue(server.muted.load()));
    state.SetNamedValue(L"rendererGeneration",JsonValue::CreateNumberValue(server.generation.load()));
    std::string encoded = winrt::to_string(state.Stringify());
    const uint64_t liveFrames = server.frames.load(std::memory_order_relaxed);
    if (!encoded.empty() && encoded.back() == '}') {
        encoded.pop_back();
        if (buildStateResponseKey(server, model) == responseKey) {
            stateCache.store(responseKey, encoded);
        }
        return appendRenderFrames(encoded, liveFrames);
    }
    state.SetNamedValue(L"renderFrames",JsonValue::CreateNumberValue(static_cast<double>(liveFrames)));
    return winrt::to_string(state.Stringify()) + "\n";
}

static void serve(Settings& server, HWND window, std::promise<void>& started) {
    const auto path = L"\\\\.\\pipe\\" + server.name;
    std::wstring secErr;
    auto pipeSec = pipe_security::PipeSecurityDescriptor::createForCurrentUser(&secErr);
    if (!pipeSec || !pipeSec->attributes()) {
        std::fprintf(stderr, "control pipe security descriptor creation failed\n");
        SetLastError(ERROR_ACCESS_DENIED);
        winrt::throw_last_error();
    }

    struct PipeSlot {
        enum class State {
            Disconnected,
            Connecting,
            Reading,
        };

        Handle pipe;
        Handle event;
        OVERLAPPED ov{};
        State state = State::Disconnected;
        bool ioPending = false;
        char buffer[4096]{};
        pipe_framing::PipeRequestFrameReader frameReader{pipe_framing::kMaxPipeRequestBytes};
        std::string leftover;
        bool isFirstRequest = true;
        bool hasStartedFrame = false;
        uint64_t deadlineMs = 0;
        pipe_framing::PipeConnectBackoff connectBackoff{};

        PipeSlot(HANDLE pipeHandle, HANDLE eventHandle)
            : pipe(pipeHandle), event(eventHandle) {}

        void resetSession() {
            frameReader = pipe_framing::PipeRequestFrameReader(pipe_framing::kMaxPipeRequestBytes);
            leftover.clear();
            isFirstRequest = true;
            hasStartedFrame = false;
            deadlineMs = 0;
        }
    };

    constexpr std::size_t kSlotCount = static_cast<std::size_t>(pipe_framing::kMaxPipeInstances);
    std::vector<std::unique_ptr<PipeSlot>> slots;
    slots.reserve(kSlotCount);
    for (std::size_t i = 0; i < kSlotCount; ++i) {
        DWORD openMode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED;
        if (i == 0) {
            openMode |= FILE_FLAG_FIRST_PIPE_INSTANCE;
        }
        HANDLE rawPipe = CreateNamedPipeW(
            path.c_str(),
            openMode,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
            pipe_framing::kMaxPipeInstances,
            65536,
            65536,
            0,
            pipeSec->attributes());
        if (rawPipe == INVALID_HANDLE_VALUE) {
            winrt::throw_last_error();
        }
        HANDLE rawEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!rawEvent) {
            CloseHandle(rawPipe);
            winrt::throw_last_error();
        }
        slots.push_back(std::make_unique<PipeSlot>(rawPipe, rawEvent));
    }

    auto cancelSlotIo = [](PipeSlot& slot) noexcept {
        if (slot.ioPending && slot.pipe.value != INVALID_HANDLE_VALUE) {
            CancelIoEx(slot.pipe.value, &slot.ov);
            DWORD drained = 0;
            GetOverlappedResult(slot.pipe.value, &slot.ov, &drained, TRUE);
            slot.ioPending = false;
        }
    };

    struct SlotIoGuard {
        std::vector<std::unique_ptr<PipeSlot>>& list;
        decltype(cancelSlotIo)& cancel;
        ~SlotIoGuard() {
            for (auto& slotPtr : list) {
                if (!slotPtr) continue;
                cancel(*slotPtr);
                if (slotPtr->state == PipeSlot::State::Reading && slotPtr->pipe.value != INVALID_HANDLE_VALUE) {
                    DisconnectNamedPipe(slotPtr->pipe.value);
                }
                slotPtr->state = PipeSlot::State::Disconnected;
            }
        }
    } slotIoGuard{slots, cancelSlotIo};

    Model model(server, window);
    ipc_cache::ResponseCache<ipc_cache::StateResponseKey> stateCache;

    auto slotIo = [&](PipeSlot& slot, auto operation, DWORD timeout, DWORD& bytes) {
        OVERLAPPED async{};
        async.hEvent = slot.event.value;
        ResetEvent(slot.event.value);
        if (!operation(&async)) {
            if (GetLastError() != ERROR_IO_PENDING) return false;
            HANDLE localEvents[]{server.stop.value, slot.event.value, server.inputReady.value, server.activateEvent.value};
            const auto end = GetTickCount64() + timeout;
            while (true) {
                const auto now = GetTickCount64();
                const auto interval = timeout == INFINITE
                    ? model.delay()
                    : static_cast<DWORD>(std::min<ULONGLONG>(model.delay(), end > now ? end - now : 0));
                const auto result = MsgWaitForMultipleObjectsEx(4, localEvents, interval, QS_HOTKEY, MWMO_INPUTAVAILABLE);
                if (result == WAIT_OBJECT_0 + 1) break;
                if (result == WAIT_TIMEOUT || result == WAIT_OBJECT_0 + 2 || result == WAIT_OBJECT_0 + 3 || result == WAIT_OBJECT_0 + 4) {
                    try {
                        model.tick();
                        if (result == WAIT_OBJECT_0 + 2) model.input();
                        if (result == WAIT_OBJECT_0 + 3) {
                            model.activateFromSecondInstance();
                            if (server.activateAckEvent.value) SetEvent(server.activateAckEvent.value);
                        }
                        if (result == WAIT_OBJECT_0 + 4) model.hotkey();
                    } catch (...) {
                        CancelIoEx(slot.pipe.value, &async);
                        GetOverlappedResult(slot.pipe.value, &async, &bytes, TRUE);
                        throw;
                    }
                    if (timeout == INFINITE || GetTickCount64() < end) continue;
                }
                CancelIoEx(slot.pipe.value, &async);
                GetOverlappedResult(slot.pipe.value, &async, &bytes, TRUE);
                return false;
            }
        }
        return GetOverlappedResult(slot.pipe.value, &async, &bytes, FALSE) != FALSE;
    };

    auto slotReadSync = [&](PipeSlot& slot, DWORD timeout, DWORD& outBytes) {
        return slotIo(slot, [&](OVERLAPPED* async) {
            return ReadFile(slot.pipe.value, slot.buffer, sizeof(slot.buffer), nullptr, async);
        }, timeout, outBytes) && outBytes > 0;
    };

    auto writeFull = [&](PipeSlot& slot, std::string_view payload) {
        const auto writeDeadline = GetTickCount64() + 8000;
        return pipe_framing::writeAllChunks(payload, [&](const char* ptr, std::size_t len, std::size_t& outWritten) {
            const auto now = GetTickCount64();
            if (now >= writeDeadline) return false;
            const DWORD rem = static_cast<DWORD>(std::min<ULONGLONG>(writeDeadline - now, 4000));
            DWORD chunkWritten = 0;
            if (!slotIo(slot, [&](OVERLAPPED* async) {
                return WriteFile(slot.pipe.value, ptr, static_cast<DWORD>(len), nullptr, async);
            }, rem, chunkWritten)) {
                return false;
            }
            outWritten = static_cast<std::size_t>(chunkWritten);
            return outWritten > 0;
        });
    };

    auto startConnect = [&](PipeSlot& slot) {
        cancelSlotIo(slot);
        if (slot.state == PipeSlot::State::Reading) {
            DisconnectNamedPipe(slot.pipe.value);
        }
        slot.resetSession();
        slot.state = PipeSlot::State::Connecting;
        slot.ov = OVERLAPPED{};
        slot.ov.hEvent = slot.event.value;
        ResetEvent(slot.event.value);
        if (ConnectNamedPipe(slot.pipe.value, &slot.ov)) {
            slot.ioPending = false;
            slot.connectBackoff.reset();
            SetEvent(slot.event.value);
            return;
        }
        const DWORD err = GetLastError();
        if (err == ERROR_IO_PENDING) {
            slot.ioPending = true;
            slot.connectBackoff.reset();
        } else if (err == ERROR_PIPE_CONNECTED) {
            slot.ioPending = false;
            slot.connectBackoff.reset();
            SetEvent(slot.event.value);
        } else {
            DisconnectNamedPipe(slot.pipe.value);
            slot.state = PipeSlot::State::Disconnected;
            slot.ioPending = false;
            slot.connectBackoff.recordFailure(GetTickCount64());
        }
    };

    auto feedChunk = [](PipeSlot& slot, std::string_view chunk) {
        if (!slot.hasStartedFrame) {
            slot.hasStartedFrame = true;
            slot.deadlineMs = GetTickCount64() + pipe_framing::kFrameBodyTimeoutMs;
        }
        const auto nlPos = chunk.find('\n');
        if (nlPos != std::string_view::npos && nlPos + 1 < chunk.size()) {
            slot.frameReader.append(chunk.substr(0, nlPos + 1));
            slot.leftover.assign(chunk.data() + nlPos + 1, chunk.size() - (nlPos + 1));
        } else {
            slot.frameReader.append(chunk);
        }
    };

    auto processReadyFrame = [&](PipeSlot& slot, pipe_framing::ShutdownCoordinator& shutdownCoord) -> bool {
        slot.isFirstRequest = false;
        if (slot.frameReader.status() == pipe_framing::FrameStatus::TooLarge) {
            // Drain remaining bytes of an oversized synchronous write (bounded) so the
            // client can finish WriteFile and read the structured JSON error cleanly.
            if (!slot.frameReader.sawNewlineWhileOversized()) {
                std::size_t drained = 0;
                const auto drainDeadline = GetTickCount64() + 500;
                DWORD drainBytes = 0;
                while (drained < pipe_framing::kMaxPipeDrainBytes &&
                       GetTickCount64() < drainDeadline &&
                       slotReadSync(slot, 150, drainBytes)) {
                    drained += drainBytes;
                    if (std::string_view(slot.buffer, drainBytes).find('\n') != std::string_view::npos) break;
                }
            }
            const std::string errResp = pipe_framing::oversizedRequestErrorJson();
            if (writeFull(slot, errResp)) {
                DWORD drainAck = 0;
                slotReadSync(slot, 250, drainAck);
            }
            return false;
        }
        bool closeRequested = false;
        std::string response;
        try {
            model.tick();
            if (WaitForSingleObject(server.inputReady.value, 0) == WAIT_OBJECT_0) model.input();
            if (server.activateEvent.value && WaitForSingleObject(server.activateEvent.value, 0) == WAIT_OBJECT_0) {
                model.activateFromSecondInstance();
                if (server.activateAckEvent.value) SetEvent(server.activateAckEvent.value);
            }
            model.hotkey();
            response = reply(server, model, stateCache, slot.frameReader.line(), shutdownCoord, closeRequested);
        } catch (const wchar_t* message) {
            JsonObject failure;
            failure.SetNamedValue(L"success", flag(false));
            failure.SetNamedValue(L"message", str(message));
            response = winrt::to_string(failure.Stringify()) + "\n";
        } catch (const winrt::hresult_error& failure) {
            std::fprintf(stderr, "request failed: 0x%08lX %s\n",
                         static_cast<unsigned long>(failure.code()),
                         winrt::to_string(failure.message()).c_str());
            response = "{\"success\":false,\"message\":\"invalid request field\"}\n";
        } catch (...) {
            response = "{\"success\":false,\"message\":\"invalid request or storage failure\"}\n";
        }
        if (!writeFull(slot, response)) {
            return false;
        }
        if (shutdownCoord.exitRequested) {
            DWORD drainAck = 0;
            slotReadSync(slot, 250, drainAck);
            return false;
        }
        if (closeRequested) {
            return false;
        }
        slot.frameReader = pipe_framing::PipeRequestFrameReader(pipe_framing::kMaxPipeRequestBytes);
        slot.hasStartedFrame = false;
        slot.deadlineMs = GetTickCount64() + pipe_framing::kKeepAliveIdleMs;
        return true;
    };

    auto armSlotRead = [&](PipeSlot& slot, pipe_framing::ShutdownCoordinator& shutdownCoord) {
        constexpr int kMaxSyncFramesPerTurn = 2;
        int framesHandled = 0;
        while (slot.state == PipeSlot::State::Reading && !shutdownCoord.exitRequested) {
            if (!slot.leftover.empty()) {
                if (!slot.hasStartedFrame) {
                    slot.hasStartedFrame = true;
                    slot.deadlineMs = GetTickCount64() + pipe_framing::kFrameBodyTimeoutMs;
                }
                const auto nlPos = slot.leftover.find('\n');
                if (nlPos != std::string::npos) {
                    const std::string_view chunk(slot.leftover.data(), nlPos + 1);
                    slot.frameReader.append(chunk);
                    slot.leftover.erase(0, nlPos + 1);
                } else {
                    slot.frameReader.append(slot.leftover);
                    slot.leftover.clear();
                }
                if (slot.frameReader.status() != pipe_framing::FrameStatus::Incomplete) {
                    if (!processReadyFrame(slot, shutdownCoord)) {
                        if (shutdownCoord.exitRequested) {
                            DisconnectNamedPipe(slot.pipe.value);
                            slot.state = PipeSlot::State::Disconnected;
                        } else {
                            startConnect(slot);
                        }
                        return;
                    }
                    ++framesHandled;
                    if (framesHandled >= kMaxSyncFramesPerTurn && !slot.leftover.empty()) {
                        SetEvent(slot.event.value);
                        return;
                    }
                    continue;
                }
            }
            const uint64_t nowMs = GetTickCount64();
            const auto policy = pipe_framing::computeFrameReadPolicy(
                slot.isFirstRequest,
                slot.hasStartedFrame && !slot.isFirstRequest,
                nowMs,
                slot.deadlineMs,
                pipe_framing::kKeepAliveIdleMs);
            if (policy.expired) {
                startConnect(slot);
                return;
            }
            slot.ov = OVERLAPPED{};
            slot.ov.hEvent = slot.event.value;
            ResetEvent(slot.event.value);
            if (ReadFile(slot.pipe.value, slot.buffer, sizeof(slot.buffer), nullptr, &slot.ov)) {
                DWORD bytesRead = 0;
                if (!GetOverlappedResult(slot.pipe.value, &slot.ov, &bytesRead, FALSE) || bytesRead == 0) {
                    startConnect(slot);
                    return;
                }
                feedChunk(slot, std::string_view(slot.buffer, bytesRead));
                if (slot.frameReader.status() != pipe_framing::FrameStatus::Incomplete) {
                    if (!processReadyFrame(slot, shutdownCoord)) {
                        if (shutdownCoord.exitRequested) {
                            DisconnectNamedPipe(slot.pipe.value);
                            slot.state = PipeSlot::State::Disconnected;
                        } else {
                            startConnect(slot);
                        }
                        return;
                    }
                    ++framesHandled;
                    if (framesHandled >= kMaxSyncFramesPerTurn) {
                        SetEvent(slot.event.value);
                        return;
                    }
                }
                continue;
            }
            const DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING) {
                slot.ioPending = true;
                return;
            }
            startConnect(slot);
            return;
        }
    };

    auto handleSlotEvent = [&](PipeSlot& slot, pipe_framing::ShutdownCoordinator& shutdownCoord) {
        if (slot.state == PipeSlot::State::Connecting) {
            bool connected = false;
            if (slot.ioPending) {
                DWORD bytes = 0;
                connected = GetOverlappedResult(slot.pipe.value, &slot.ov, &bytes, FALSE) != FALSE;
                slot.ioPending = false;
            } else {
                connected = true;
            }
            ResetEvent(slot.event.value);
            if (!connected || !pipe_security::verifyConnectedPipeClient(slot.pipe.value)) {
                DisconnectNamedPipe(slot.pipe.value);
                slot.state = PipeSlot::State::Disconnected;
                startConnect(slot);
                return;
            }
            slot.resetSession();
            slot.state = PipeSlot::State::Reading;
            slot.isFirstRequest = true;
            slot.hasStartedFrame = true;
            slot.deadlineMs = GetTickCount64() + pipe_framing::kFirstRequestTimeoutMs;
            armSlotRead(slot, shutdownCoord);
            return;
        }
        if (slot.state == PipeSlot::State::Reading) {
            if (slot.ioPending) {
                DWORD bytesRead = 0;
                const BOOL ok = GetOverlappedResult(slot.pipe.value, &slot.ov, &bytesRead, FALSE);
                slot.ioPending = false;
                ResetEvent(slot.event.value);
                if (!ok || bytesRead == 0) {
                    startConnect(slot);
                    return;
                }
                feedChunk(slot, std::string_view(slot.buffer, bytesRead));
                if (slot.frameReader.status() != pipe_framing::FrameStatus::Incomplete) {
                    if (!processReadyFrame(slot, shutdownCoord)) {
                        if (shutdownCoord.exitRequested) {
                            DisconnectNamedPipe(slot.pipe.value);
                            slot.state = PipeSlot::State::Disconnected;
                        } else {
                            startConnect(slot);
                        }
                        return;
                    }
                }
            } else {
                ResetEvent(slot.event.value);
            }
            armSlotRead(slot, shutdownCoord);
        }
    };

    for (auto& slotPtr : slots) {
        startConnect(*slotPtr);
    }

    constexpr DWORD kFixedEvents = 3;
    std::array<HANDLE, kFixedEvents + kSlotCount> waitHandles{};
    waitHandles[0] = server.stop.value;
    waitHandles[1] = server.inputReady.value;
    waitHandles[2] = server.activateEvent.value;
    for (std::size_t i = 0; i < kSlotCount; ++i) {
        waitHandles[kFixedEvents + i] = slots[i]->event.value;
    }

    started.set_value();
    pipe_framing::ShutdownCoordinator shutdownCoord{};
    std::size_t roundRobinStart = 0;
    while (WaitForSingleObject(server.stop.value, 0) == WAIT_TIMEOUT && !shutdownCoord.exitRequested) {
        const uint64_t nowMs = GetTickCount64();
        std::array<uint64_t, kSlotCount> activeDeadlines{};
        for (std::size_t i = 0; i < kSlotCount; ++i) {
            auto& slot = *slots[i];
            if (slot.state == PipeSlot::State::Disconnected) {
                if (slot.connectBackoff.isDue(nowMs)) {
                    startConnect(slot);
                }
                if (slot.state == PipeSlot::State::Disconnected && slot.connectBackoff.retryAtMs != 0) {
                    activeDeadlines[i] = slot.connectBackoff.retryAtMs;
                }
            } else if (slot.state == PipeSlot::State::Reading) {
                if (pipe_framing::isPipeDeadlineExpired(nowMs, slot.deadlineMs)) {
                    startConnect(slot);
                } else {
                    activeDeadlines[i] = slot.deadlineMs;
                }
            }
        }
        const DWORD interval = static_cast<DWORD>(pipe_framing::computePipeWaitTimeoutMs(
            static_cast<uint32_t>(model.delay()), nowMs, activeDeadlines.data(), activeDeadlines.size()));
        const DWORD totalHandles = static_cast<DWORD>(waitHandles.size());
        const DWORD result = MsgWaitForMultipleObjectsEx(
            totalHandles, waitHandles.data(), interval, QS_HOTKEY, MWMO_INPUTAVAILABLE);
        if (result == WAIT_OBJECT_0) {
            break;
        }
        if (result == WAIT_TIMEOUT || result == WAIT_OBJECT_0 + 1 || result == WAIT_OBJECT_0 + 2 || result == WAIT_OBJECT_0 + totalHandles) {
            model.tick();
            if (result == WAIT_OBJECT_0 + 1) model.input();
            if (result == WAIT_OBJECT_0 + 2) {
                model.activateFromSecondInstance();
                if (server.activateAckEvent.value) SetEvent(server.activateAckEvent.value);
            }
            if (result == WAIT_OBJECT_0 + totalHandles) model.hotkey();
        }
        // Fair round-robin sweep across all signaled pipe slots so a busy
        // persistent client on slot 0 cannot starve secondary clients.
        for (std::size_t offset = 0; offset < kSlotCount && !shutdownCoord.exitRequested; ++offset) {
            const std::size_t idx = (roundRobinStart + offset) % kSlotCount;
            auto& slot = *slots[idx];
            if (WaitForSingleObject(slot.event.value, 0) == WAIT_OBJECT_0) {
                handleSlotEvent(slot, shutdownCoord);
            }
        }
        roundRobinStart = (roundRobinStart + 1) % kSlotCount;
        if (shutdownCoord.exitRequested) {
            shutdownCoord.runOnce([&] { model.shutdown(); });
            PostMessageW(window, WM_CLOSE, 0, 0);
            break;
        }
    }
    shutdownCoord.finalizeOnLoopExit([&] { model.tick(); }, [&] { model.shutdown(); });
}

bool Settings::send(std::wstring command,std::wstring id,double revision) {
    if (!inputReady.value) return false;
    std::scoped_lock lock(queueLock);
    if (inputs.size()>=64) return false;
    inputs.push_back({std::move(command),std::move(id),revision});
    SetEvent(inputReady.value);
    return true;
}

bool consent(const Path& data);

static DWORD parseWaitPidArg() {
    int count = 0;
    std::unique_ptr<LPWSTR, decltype(&LocalFree)> args(CommandLineToArgvW(GetCommandLineW(), &count), LocalFree);
    for (int index = 1; args && index + 1 < count; ++index) {
        if (std::wstring_view(args.get()[index]) == L"--wait-pid") {
            wchar_t* end = nullptr;
            unsigned long pid = std::wcstoul(args.get()[index + 1], &end, 10);
            if (end && *end == L'\0' && pid > 0 && pid != GetCurrentProcessId()) {
                return static_cast<DWORD>(pid);
            }
        }
    }
    return 0;
}

static bool signalExistingInstancePipeFallback(const std::wstring& pipeName) {
    const std::wstring pipePath = L"\\\\.\\pipe\\" + pipeName;
    if (!WaitNamedPipeW(pipePath.c_str(), 1200)) return false;
    Handle client(CreateFileW(pipePath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr));
    if (client.value == INVALID_HANDLE_VALUE) return false;
    static constexpr std::string_view kPayload = "{\"command\":\"settings\"}\n";
    DWORD written = 0;
    if (!WriteFile(client.value, kPayload.data(), static_cast<DWORD>(kPayload.size()), &written, nullptr) ||
        written != kPayload.size()) {
        return false;
    }
    char resp[512]{};
    DWORD readBytes = 0;
    return ReadFile(client.value, resp, sizeof(resp), &readBytes, nullptr) != FALSE && readBytes > 0;
}

static bool activateRunningInstance(const std::wstring& pipeName) {
    const std::string pipeUtf8 = utf8::wideToUtf8(pipeName);
    const std::wstring activateName = utf8::utf8ToWide(single_instance::buildActivateEventName(pipeUtf8));
    const std::wstring ackName = utf8::utf8ToWide(single_instance::buildActivateAckEventName(pipeUtf8));

    single_instance::DuplicateOps ops{};
    ops.signalNamedEventAndAwait = [&]() -> bool {
        Handle ack(CreateEventW(nullptr, TRUE, FALSE, ackName.c_str()));
        if (ack.value) ResetEvent(ack.value);
        Handle evt(OpenEventW(EVENT_MODIFY_STATE, FALSE, activateName.c_str()));
        if (!evt.value) return false;
        if (!SetEvent(evt.value)) return false;
        if (!ack.value) return true;
        return WaitForSingleObject(ack.value, 1500) == WAIT_OBJECT_0;
    };
    ops.signalPipeFallback = [&]() -> bool {
        return signalExistingInstancePipeFallback(pipeName);
    };
    return single_instance::resolveDuplicateInstance(true, ops) == single_instance::DuplicateAction::ActivatedExisting;
}

bool Settings::start(HWND window, bool standalone) {
    name = environment(L"LYRICISLAND_TEST_PIPE");
    if (name.empty()) name = standalone ? L"LyricIsland.Settings.test.cpp." + std::to_wstring(GetCurrentProcessId()) : L"LyricIsland.Native.Settings.v1";
    std::wstring key = name.starts_with(L"LyricIsland.Settings.test.") ? L"Local.LyricIsland.Native.Test." + name : L"Local.LyricIsland.Native.Vello.v3";
    const DWORD waitPid = parseWaitPidArg();
    if (waitPid != 0) {
        Handle parent(OpenProcess(SYNCHRONIZE, FALSE, waitPid));
        if (parent.value) {
            WaitForSingleObject(parent.value, 10000);
        }
    }
    const int maxAttempts = waitPid != 0 ? 100 : 1;
    DWORD lastErr = ERROR_SUCCESS;
    for (int attempt = 0; attempt < maxAttempts; ++attempt) {
        HANDLE h = CreateMutexW(nullptr, FALSE, key.c_str());
        lastErr = GetLastError();
        if (h && lastErr != ERROR_ALREADY_EXISTS) {
            mutex.value = h;
            break;
        }
        if (h) CloseHandle(h);
        if (lastErr == ERROR_ALREADY_EXISTS && attempt + 1 >= maxAttempts) {
            // 检测到已有实例运行：通过命名事件/IPC 唤醒激活已有实例并静默退出，替代弹出通用报错框
            if (activateRunningInstance(name)) {
                return false;
            }
            throw HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
        }
        if (lastErr != ERROR_ALREADY_EXISTS || attempt + 1 >= maxAttempts) {
            throw HRESULT_FROM_WIN32(lastErr ? lastErr : ERROR_ALREADY_EXISTS);
        }
        Sleep(50);
    }
    if (!mutex.value) throw HRESULT_FROM_WIN32(lastErr ? lastErr : ERROR_ALREADY_EXISTS);
    data = fs::absolute(dataDirectory()).wstring();
    // 启动加载配置前，优先检测并回滚上次崩溃遗留的未提交配置迁移事务
    const auto pendingRecovery = backup::recoverPendingBackupTransaction(fs::path(data));
    if (pendingRecovery.hadPendingTransaction) {
        std::fprintf(stderr, "DotIsle: %s\n", pendingRecovery.messageEn.c_str());
    }
    auto mode = environment(L"DOTISLE_POC_MEDIA");
    if (mode==L"1" || (!standalone && mode.empty())) {
        bool fixture = name.starts_with(L"LyricIsland.Settings.test.cpp.") && environment(L"DOTISLE_POC_SOURCE")==L"island_media_fixture";
        if (!fixture && !consent(data)) return false;
        live.store(std::make_shared<Playback>());
        media = std::make_shared<Media>();
    }
    const std::string pipeUtf8 = utf8::wideToUtf8(name);
    const std::wstring activateName = utf8::utf8ToWide(single_instance::buildActivateEventName(pipeUtf8));
    const std::wstring ackName = utf8::utf8ToWide(single_instance::buildActivateAckEventName(pipeUtf8));
    wake.value = CreateEventW(nullptr,FALSE,FALSE,(L"Local\\DotIsle.SettingsWake."+name).c_str());
    stop.value = CreateEventW(nullptr,TRUE,FALSE,nullptr);
    inputReady.value = CreateEventW(nullptr,FALSE,FALSE,nullptr);
    activateEvent.value = CreateEventW(nullptr,FALSE,FALSE,activateName.c_str());
    activateAckEvent.value = CreateEventW(nullptr,TRUE,FALSE,ackName.c_str());
    if (!wake.value || !stop.value || !inputReady.value || !activateEvent.value || !activateAckEvent.value) throw E_FAIL;
    std::promise<void> started;
    auto future = started.get_future();
    worker = std::jthread([this,window,started=std::move(started)]() mutable {
        auto init = RoInitialize(RO_INIT_MULTITHREADED);
        try { winrt::check_hresult(init); serve(*this,window,started); }
        catch (...) {
            try { started.set_exception(std::current_exception()); }
            catch (...) {
                std::fputs("DotIsle: settings service or final save failed\n",stderr);
                PostMessageW(window,WM_CLOSE,0,0);
            }
        }
        if (SUCCEEDED(init)) RoUninitialize();
    });
    future.get();
    return true;
}

Settings::~Settings() {
    if (stop.value) SetEvent(stop.value);
}
}
