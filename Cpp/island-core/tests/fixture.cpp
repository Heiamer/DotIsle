#include <windows.h>
#include <systemmediatransportcontrolsinterop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

using namespace winrt::Windows::Media;
using namespace winrt::Windows::Storage;
using namespace std::chrono_literals;

static void publish(HWND window, const wchar_t* first, const wchar_t* second) {
    auto factory = winrt::get_activation_factory<SystemMediaTransportControls, ISystemMediaTransportControlsInterop>();
    SystemMediaTransportControls controls{nullptr};
    winrt::check_hresult(
        factory->GetForWindow(window, winrt::guid_of<ISystemMediaTransportControls>(), winrt::put_abi(controls)));
    controls.IsEnabled(true);
    controls.IsPlayEnabled(true);
    controls.IsPauseEnabled(true);
    auto playing = std::make_shared<std::atomic<bool>>(true);
    auto seekTo = std::make_shared<std::atomic<int>>(-1);
    auto seekHandler = controls.PlaybackPositionChangeRequested(
        winrt::auto_revoke, [seekTo](auto&&, const PlaybackPositionChangeRequestedEventArgs& args) {
            const auto step = (args.RequestedPlaybackPosition() - 100s) / 250ms;
            seekTo->store(static_cast<int>(std::clamp<int64_t>(step, 0, 127)));
        });
    auto handler = controls.ButtonPressed(
        winrt::auto_revoke, [playing](auto&&, const SystemMediaTransportControlsButtonPressedEventArgs& args) {
            if (args.Button() == SystemMediaTransportControlsButton::Pause) playing->store(false);
            if (args.Button() == SystemMediaTransportControlsButton::Play) playing->store(true);
        });
    auto display = controls.DisplayUpdater();
    display.Type(MediaPlaybackType::Music);
    auto properties = display.MusicProperties();
    properties.Artist(L"Fixture singer");
    auto track = [&](const wchar_t* title, const wchar_t* path) {
        properties.Title(title);
        auto file = StorageFile::GetFileFromPathAsync(path).get();
        display.Thumbnail(Streams::RandomAccessStreamReference::CreateFromFile(file));
        display.Update();
    };
    track(L"First track", first);
    bool switched = false;
    int ticks = 0;
    for (int step = 0; step < 180 && ticks < 128; ++step) {
        if (ticks >= 64 && !switched) {
            track(L"Second track", second);
            switched = true;
        }
        if (auto requested = seekTo->exchange(-1); requested >= 0) ticks = requested;
        SystemMediaTransportControlsTimelineProperties timeline;
        timeline.StartTime(100s);
        timeline.EndTime(132s);
        timeline.MinSeekTime(100s);
        timeline.MaxSeekTime(132s);
        timeline.Position(100s + ticks * 250ms);
        controls.UpdateTimelineProperties(timeline);
        controls.PlaybackStatus(playing->load() ? MediaPlaybackStatus::Playing : MediaPlaybackStatus::Paused);
        std::this_thread::sleep_for(250ms);
        if (playing->load()) ++ticks;
    }
    controls.IsEnabled(false);
}

int wmain(int count, wchar_t** args) {
    if (count != 3) return 2;
    winrt::init_apartment();
    HWND window = CreateWindowExW(0, L"STATIC", L"DotIsle native SMTC fixture", WS_OVERLAPPED, 0, 0, 10, 10, nullptr,
                                  nullptr, nullptr, nullptr);
    if (!window) return 1;
    int result = 0;
    try {
        publish(window, args[1], args[2]);
    } catch (const winrt::hresult_error& error) {
        std::fprintf(stderr, "SMTC fixture failed: %08lX\n", static_cast<unsigned long>(error.code()));
        result = 1;
    }
    DestroyWindow(window);
    winrt::uninit_apartment();
    return result;
}
