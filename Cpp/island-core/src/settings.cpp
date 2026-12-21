#include "host.h"
#include "media.h"
#include "model.h"
#include <shellapi.h>
#include <roapi.h>
#include <filesystem>
#include <fstream>
#include <future>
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
        if (JsonObject::TryParse(winrt::to_hstring(raw),installed)) {
            auto dir = installed.GetNamedString(L"dataDirectory",L"");
            if (!dir.empty()) return dir.c_str();
        }
    }
    return fs::path(environment(L"APPDATA")) / L"DotIsle" / L"V3";
}

static std::string reply(Settings& server, Model& model, std::string_view line, bool& exitRequested) {
    JsonObject request{nullptr};
    if (!JsonObject::TryParse(winrt::to_hstring(line),request) || request.GetNamedNumber(L"version",0) != 1)
        return "{\"success\":false,\"error\":\"invalid v1 request\",\"message\":\"invalid v1 request\"}\n";
    const auto command = request.GetNamedString(L"command",L"");
    if (command == L"exit" || command==L"prepareUpdateExit" || command == L"ping" || command == L"heartbeat") {
        if (command==L"prepareUpdateExit" || command==L"exit") model.flush();
        exitRequested = command == L"exit" || command==L"prepareUpdateExit";
        return "{\"success\":true}\n";
    }
    if (command == L"restart") {
        model.flush();
        if (server.name.starts_with(L"LyricIsland.Settings.test.")) {
            return "{\"success\":true,\"restarted\":false,\"skippedForTest\":true}\n";
        }
        wchar_t exe[32768]{};
        const DWORD len = GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
        if (len == 0 || len >= ARRAYSIZE(exe)) {
            return "{\"success\":false,\"error\":\"restart failed\",\"message\":\"无法定位程序路径\"}\n";
        }
        server.restartRequested.store(true);
        exitRequested = true;
        return "{\"success\":true,\"restarted\":true}\n";
    }
    JsonObject state;
    state.SetNamedValue(L"success",JsonValue::CreateBooleanValue(true));
    if (command!=L"state") {
        model.dispatch(command,request.GetNamedValue(L"value",nil()),state);
        return winrt::to_string(state.Stringify())+"\n";
    }
    state.SetNamedValue(L"version",JsonValue::CreateStringValue(L"5.6.2"));
    state.SetNamedValue(L"renderer",JsonValue::CreateStringValue(L"Direct2D 1.1 POC"));
    state.SetNamedValue(L"processId",JsonValue::CreateNumberValue(GetCurrentProcessId()));
    state.SetNamedValue(L"dataDirectory",JsonValue::CreateStringValue(server.data));
    model.snapshot(state);
    state.SetNamedValue(L"islandVisible",JsonValue::CreateBooleanValue(server.visible.load()));
    state.SetNamedValue(L"foregroundFullscreen",JsonValue::CreateBooleanValue(server.fullscreen.load()));
    state.SetNamedValue(L"expanded",JsonValue::CreateBooleanValue(server.tier.load()==2));
    const auto live = server.live.load();
    if (server.media) {
        state.SetNamedValue(L"mediaBackend",JsonValue::CreateStringValue(L"Windows GSMTC"));
        state.SetNamedValue(L"sourceId",JsonValue::CreateStringValue(live->source));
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
    state.SetNamedValue(L"canSeek",JsonValue::CreateBooleanValue(!live || live->canSeek));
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
    auto music = Object::Parse(LR"({"width":404,"background":"#1B1F25","accent":"#A9E6CD","coverPath":""})");
    if (!existingCoverPath.empty()) music.SetNamedValue(L"coverPath",str(existingCoverPath));
    auto lyric = Object::Parse(LR"({"currentTranslation":"","nextLine":""})");
    lyric.SetNamedValue(L"currentLine",state.Lookup(L"currentLine"));
    if (live) {
        lyric.SetNamedValue(L"currentTranslation",str(live->translation));
        lyric.SetNamedValue(L"nextLine",str(live->nextLine));
        lyric.SetNamedValue(L"wordStart",num(live->wordStart));
        lyric.SetNamedValue(L"wordEnd",num(live->wordEnd));
        lyric.SetNamedValue(L"wordFraction",num(live->wordFraction));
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
    state.SetNamedValue(L"renderFrames",JsonValue::CreateNumberValue(static_cast<double>(server.frames.load())));
    state.SetNamedValue(L"loopWakeups",JsonValue::CreateNumberValue(static_cast<double>(server.loopWakeups.load())));
    state.SetNamedValue(L"timerClamps",JsonValue::CreateNumberValue(static_cast<double>(server.timerClamps.load())));
    state.SetNamedValue(L"taskbarFrames",JsonValue::CreateNumberValue(static_cast<double>(server.taskbarFrames.load())));
    state.SetNamedValue(L"sideDockFrames",JsonValue::CreateNumberValue(static_cast<double>(server.sideDockFrames.load())));
    return winrt::to_string(state.Stringify()) + "\n";
}

static void serve(Settings& server, HWND window, std::promise<void>& started) {
    const auto path = L"\\\\.\\pipe\\" + server.name;
    Handle pipe(CreateNamedPipeW(path.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,1,65536,65536,0,nullptr));
    if (pipe.value == INVALID_HANDLE_VALUE) winrt::throw_last_error();
    Handle ready(CreateEventW(nullptr,TRUE,FALSE,nullptr));
    if (!ready.value) winrt::throw_last_error();
    Model model(server,window);
    HANDLE events[]{server.stop.value,ready.value,server.inputReady.value};
    auto io = [&](auto operation, DWORD timeout, DWORD& bytes) {
        OVERLAPPED async{};
        async.hEvent = ready.value;
        ResetEvent(ready.value);
        if (!operation(&async)) {
            if (GetLastError() != ERROR_IO_PENDING) return false;
            const auto end = GetTickCount64()+timeout;
            while (true) {
                auto now = GetTickCount64();
                auto interval = timeout==INFINITE ? model.delay() : static_cast<DWORD>(std::min<ULONGLONG>(model.delay(),end>now ? end-now : 0));
                auto result = MsgWaitForMultipleObjectsEx(3,events,interval,QS_HOTKEY,MWMO_INPUTAVAILABLE);
                if (result==WAIT_OBJECT_0+1) break;
                if (result==WAIT_TIMEOUT || result==WAIT_OBJECT_0+2 || result==WAIT_OBJECT_0+3) {
                    try {
                        model.tick();
                        if (result==WAIT_OBJECT_0+2) model.input();
                        if (result==WAIT_OBJECT_0+3) model.hotkey();
                    } catch (...) {
                        CancelIoEx(pipe.value,&async);
                        GetOverlappedResult(pipe.value,&async,&bytes,TRUE);
                        throw;
                    }
                    if (timeout==INFINITE || GetTickCount64()<end) continue;
                }
                CancelIoEx(pipe.value,&async);
                GetOverlappedResult(pipe.value,&async,&bytes,TRUE);
                return false;
            }
        }
        return GetOverlappedResult(pipe.value,&async,&bytes,FALSE) != FALSE;
    };
    started.set_value();
    while (WaitForSingleObject(server.stop.value,0) == WAIT_TIMEOUT) {
        DWORD bytes{};
        bool connected = io([&](OVERLAPPED* async){ return ConnectNamedPipe(pipe.value,async); },INFINITE,bytes);
        if (!connected && GetLastError()!=ERROR_PIPE_CONNECTED) {
            DisconnectNamedPipe(pipe.value);
            continue;
        }
        char buffer[4096];
        auto read = [&](DWORD timeout) {
            return io([&](OVERLAPPED* async){ return ReadFile(pipe.value,buffer,sizeof(buffer),nullptr,async); },timeout,bytes) && bytes;
        };
        std::string line;
        bool exitRequested = false;
        const auto deadline = GetTickCount64()+2000;
        while (line.size() < 65536 && GetTickCount64()<deadline && read(2000)) {
            line.append(buffer,bytes);
            auto newline = line.find('\n');
            if (newline == std::string::npos) continue;
            line.resize(newline);
            std::string response;
            try {
                model.tick();
                if (WaitForSingleObject(server.inputReady.value,0)==WAIT_OBJECT_0) model.input();
                model.hotkey();
                response = reply(server,model,line,exitRequested);
            }
            catch (const wchar_t* message) {
                JsonObject failure;
                failure.SetNamedValue(L"success",flag(false));
                failure.SetNamedValue(L"message",str(message));
                response = winrt::to_string(failure.Stringify())+"\n";
            } catch (const winrt::hresult_error& failure) {
                std::fprintf(stderr,"request failed: 0x%08lX %s\n",static_cast<unsigned long>(failure.code()),winrt::to_string(failure.message()).c_str());
                response = "{\"success\":false,\"message\":\"invalid request field\"}\n";
            } catch (...) { response = "{\"success\":false,\"message\":\"invalid request or storage failure\"}\n"; }
            if (io([&](OVERLAPPED* async){ return WriteFile(pipe.value,response.data(),static_cast<DWORD>(response.size()),nullptr,async); },2000,bytes)) {
                read(1000);
            }
            break;
        }
        DisconnectNamedPipe(pipe.value);
        if (exitRequested) {
            PostMessageW(window,WM_CLOSE,0,0);
            break;
        }
    }
    model.tick();
    model.flush();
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

static std::optional<DWORD> resolveRestartWaitPid() {
    int count = 0;
    std::unique_ptr<LPWSTR,decltype(&LocalFree)> args(CommandLineToArgvW(GetCommandLineW(),&count),LocalFree);
    if (args) {
        if (auto parsed = parseRestartWaitPid(count, args.get())) return parsed;
    }
    auto env = environment(L"DOTISLE_RESTART_WAIT_PID");
    if (!env.empty()) return parsePositivePid(env);
    return std::nullopt;
}

bool Settings::start(HWND window, bool standalone) {
    name = environment(L"LYRICISLAND_TEST_PIPE");
    if (name.empty()) name = standalone ? L"LyricIsland.Settings.test.cpp." + std::to_wstring(GetCurrentProcessId()) : L"LyricIsland.Native.Settings.v1";
    const std::wstring key = name.starts_with(L"LyricIsland.Settings.test.") ? L"Local.LyricIsland.Native.Test." + name : L"Local.LyricIsland.Native.Vello.v3";
    const std::wstring wakeName = instanceWakeEventName(name);

    const auto waitPid = resolveRestartWaitPid();
    const bool waitingRestart = waitPid.has_value() && *waitPid != GetCurrentProcessId();
    if (waitingRestart) {
        constexpr DWORD kRestartWaitTimeoutMs = 5000;
        const ULONGLONG deadline = GetTickCount64() + kRestartWaitTimeoutMs;
        Handle parent(OpenProcess(SYNCHRONIZE, FALSE, *waitPid));
        if (parent.value) {
            const DWORD waitRes = WaitForSingleObject(parent.value, kRestartWaitTimeoutMs);
            if (waitRes == WAIT_FAILED) throw HRESULT_FROM_WIN32(GetLastError());
            // 若超时仍未退出，后续重试 CreateMutexW 若依旧被占用会返回真实错误，绝不静默假装成功
        }
        while (true) {
            HANDLE attempt = CreateMutexW(nullptr, FALSE, key.c_str());
            const DWORD err = GetLastError();
            if (!attempt) throw HRESULT_FROM_WIN32(err);
            if (err != ERROR_ALREADY_EXISTS) {
                mutex.value = attempt;
                break;
            }
            CloseHandle(attempt);
            if (GetTickCount64() >= deadline) {
                throw HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
            }
            Sleep(50);
        }
    } else {
        HANDLE attempt = CreateMutexW(nullptr, FALSE, key.c_str());
        const DWORD err = GetLastError();
        if (!attempt) throw HRESULT_FROM_WIN32(err);
        if (err == ERROR_ALREADY_EXISTS) {
            CloseHandle(attempt);
            Handle existingWake(OpenEventW(EVENT_MODIFY_STATE, FALSE, wakeName.c_str()));
            if (existingWake.value && SetEvent(existingWake.value)) {
                return false;
            }
            throw HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
        }
        mutex.value = attempt;
    }

    data = fs::absolute(dataDirectory()).wstring();
    auto mode = environment(L"DOTISLE_POC_MEDIA");
    if (mode==L"1" || (!standalone && mode.empty())) {
        bool fixture = name.starts_with(L"LyricIsland.Settings.test.cpp.") && environment(L"DOTISLE_POC_SOURCE")==L"island_media_fixture";
        if (!fixture && !consent(data)) return false;
        live.store(std::make_shared<Playback>());
        media = std::make_shared<Media>();
    }
    instanceWake.value = CreateEventW(nullptr, FALSE, FALSE, wakeName.c_str());
    wake.value = CreateEventW(nullptr,FALSE,FALSE,(L"Local\\DotIsle.SettingsWake."+name).c_str());
    stop.value = CreateEventW(nullptr,TRUE,FALSE,nullptr);
    inputReady.value = CreateEventW(nullptr,FALSE,FALSE,nullptr);
    if (!instanceWake.value || !wake.value || !stop.value || !inputReady.value) throw E_FAIL;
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
