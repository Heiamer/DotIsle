#include "media.h"
#include "lyrics.h"
#include "sources.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include <chrono>
#include <cwctype>

namespace island {
namespace {
using namespace winrt::Windows::Media::Control;
using namespace winrt::Windows::Storage::Streams;
using namespace std::chrono_literals;
using Microsoft::WRL::ComPtr;
using Session = GlobalSystemMediaTransportControlsSession;
using Manager = GlobalSystemMediaTransportControlsSessionManager;
using Status = GlobalSystemMediaTransportControlsSessionPlaybackStatus;
using Clock = std::chrono::steady_clock;

template<class Operation>
auto awaitResult(const Operation& operation) {
    if (operation.wait_for(750ms)==winrt::Windows::Foundation::AsyncStatus::Started) {
        operation.Cancel();
        winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
    }
    return operation.GetResults();
}

std::shared_ptr<Artwork> decode(const IRandomAccessStreamReference& thumbnail) {
    if (!thumbnail) return {};
    auto stream = awaitResult(thumbnail.OpenReadAsync());
    const auto length = stream.Size();
    if (!length || length>4*1024*1024) return {};
    const auto count = static_cast<uint32_t>(length);
    auto bytes = awaitResult(stream.ReadAsync(Buffer(count),count,InputStreamOptions::None));
    if (bytes.Length()!=count) return {};
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICStream> source;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> image;
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> converter;
    constexpr UINT side = Artwork::side;
    UINT width{},height{};
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&wic))) ||
        FAILED(wic->CreateStream(&source)) || FAILED(source->InitializeFromMemory(bytes.data(),count)) ||
        FAILED(wic->CreateDecoderFromStream(source.Get(),nullptr,WICDecodeMetadataCacheOnDemand,&decoder)) ||
        FAILED(decoder->GetFrame(0,&image)) || FAILED(image->GetSize(&width,&height)) ||
        !width || !height || UINT64(width)*height>16777216 || FAILED(wic->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(image.Get(),side,side,WICBitmapInterpolationModeFant)) ||
        FAILED(wic->CreateFormatConverter(&converter)) || FAILED(converter->Initialize(scaler.Get(),
            GUID_WICPixelFormat32bppPBGRA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))) return {};
    auto art = std::make_shared<Artwork>();
    if (FAILED(converter->CopyPixels(nullptr,side*4,side*side*4,art->pixels.data()))) return {};
    return art;
}

struct Backend {
    const Settings& settings;
    std::shared_ptr<const MediaPolicy> policy;
    Manager manager{nullptr};
    Session active{nullptr};
    const std::wstring pinned = environment(L"DOTISLE_POC_SOURCE");
    std::filesystem::path folder;
    Lyrics lyrics;
    Playback sample;
    std::shared_ptr<std::atomic<bool>> changed = std::make_shared<std::atomic<bool>>(true);
    Session::MediaPropertiesChanged_revoker listener;
    Clock::time_point nextProperties{}, nextCover{}, missingSince{}, blankSince{};
    double coverVersion = 0;
    int64_t startTicks{}, lastStamp{}, lastPosition{};
    Clock::time_point anchor{};
    bool timed = false;

    explicit Backend(const Settings& server) : settings(server) {
        auto root = environment(L"DOTISLE_POC_MEDIA_DIR");
        folder = std::filesystem::path(root.empty() ? settings.data : root)/L"Lyrics";
    }

    Session select() {
        if (!manager) manager = awaitResult(Manager::RequestAsync());
        const auto current = manager.GetCurrentSession();
        Session best{nullptr};
        int priority = 5;
        for (const auto& candidate : manager.GetSessions()) {
            try {
                if (!policy->allows(candidate.SourceAppUserModelId(),pinned)) continue;
                auto info = candidate.GetPlaybackInfo();
                if (!info || info.PlaybackStatus()==Status::Closed) continue;
                const int rank = info.PlaybackStatus()==Status::Playing ? (candidate==current ? 0 : 1) :
                    candidate==active ? 2 : candidate==current ? 3 : 4;
                if (rank<priority) {
                    best = candidate;
                    priority = rank;
                }
                if (!priority) break;
            } catch (const winrt::hresult_error&) {}
        }
        return best;
    }

    void switchSession(const Session& selected) {
        listener.revoke();
        active = selected;
        sample = {};
        sample.ready = true;
        lyrics = {};
        timed = false;
        blankSince = {};
        if (!active) return;
        changed->store(true);
        listener = active.MediaPropertiesChanged(winrt::auto_revoke,[flag=changed](auto&&,auto&&){ flag->store(true); });
    }

    void loadLyrics() {
        for (const auto& path : policy->folders) {
            auto root = std::filesystem::path(path).root_path();
            auto drive = GetDriveTypeW(root.c_str());
            if (drive!=DRIVE_FIXED && drive!=DRIVE_REMOVABLE && drive!=DRIVE_RAMDISK) continue;
            lyrics.load(path,sample.artist,sample.title);
            if (!lyrics.empty()) return;
        }
        lyrics.load(folder,sample.artist,sample.title);
    }

    void metadata(bool force) {
        if (!force && Clock::now()<nextProperties) return;
        nextProperties = Clock::now()+800ms;
        const auto props = awaitResult(active.TryGetMediaPropertiesAsync());
        if (!props) return;
        std::wstring title = props.Title().c_str(), artist = props.Artist().c_str();
        if (title.empty() && !sample.title.empty()) {
            if (blankSince==Clock::time_point{}) blankSince = Clock::now();
            if (Clock::now()-blankSince<1500ms) return;
        } else blankSince = {};
        if (artist.empty()) artist = props.AlbumArtist().c_str();
        const std::wstring source = active.SourceAppUserModelId().c_str();
        normalizeMetadata(source,title,artist);
        auto key = source+L"\n"+title+L"\n"+artist+L"\n"+props.AlbumTitle().c_str();
        bool switched = sample.key!=key;
        if (switched) {
            sample = {};
            sample.ready = true;
            sample.key = std::move(key);
            sample.source = source;
            sample.title = std::move(title);
            sample.artist = std::move(artist);
            loadLyrics();
            sample.coverVersion = ++coverVersion;
            timed = false;
        }
        if (force || switched || Clock::now()>=nextCover) {
            nextCover = Clock::now()+(sample.artwork ? 15s : 2s);
            try {
                auto art = decode(props.Thumbnail());
                if (art && (!sample.artwork || sample.artwork->pixels!=art->pixels)) {
                    sample.artwork = std::move(art);
                    sample.coverVersion = ++coverVersion;
                }
            } catch (const winrt::hresult_error&) {}
        }
    }

    Playback snapshot(bool force) {
        auto next = settings.mediaPolicy.load();
        bool reload = policy && policy!=next && policy->folders!=next->folders;
        force |= policy!=next;
        policy = std::move(next);
        auto selected = select();
        if (!selected && active && !force) {
            if (missingSince==Clock::time_point{}) missingSince = Clock::now();
            if (Clock::now()-missingSince<900ms) return sample;
        }
        missingSince = {};
        if (active!=selected) switchSession(selected);
        else if (active && reload) loadLyrics();
        sample.ready = true;
        if (!active) return sample;
        if (changed->exchange(false)) force = true;
        metadata(force);
        auto info = active.GetPlaybackInfo();
        if (!info) return sample;
        const bool playing = info.PlaybackStatus()==Status::Playing;
        const auto speed = info.PlaybackRate();
        double rate = speed ? speed.Value() : 1.;
        if (!std::isfinite(rate) || rate<0 || rate>32) rate = 1.;
        auto timeline = active.GetTimelineProperties();
        sample.canSeek = false;
        if (timeline) {
            startTicks = timeline.StartTime().count();
            auto stamp = timeline.LastUpdatedTime().time_since_epoch().count();
            auto position = timeline.Position().count();
            sample.duration = std::clamp((double(timeline.EndTime().count())-startTicks)/1e7,0.,86400.);
            const auto now = Clock::now();
            if (!timed || lastStamp!=stamp || lastPosition!=position || sample.playing!=playing || sample.rate!=rate) {
                timed = true;
                lastStamp = stamp;
                lastPosition = position;
                anchor = now;
            }
            double elapsed = playing ? std::chrono::duration<double>(now-anchor).count()*rate : 0.;
            sample.position = std::clamp((double(position)-startTicks)/1e7+elapsed,0.,sample.duration>0 ? sample.duration : 86400.);
            auto controls = info.Controls();
            sample.canSeek = sample.duration>0 && controls && controls.IsPlaybackPositionEnabled();
        }
        sample.playing = playing;
        sample.rate = rate;
        auto cue = lyrics.at(sample.position+settings.offset.load()/1000.);
        sample.line = cue.text;
        sample.translation = cue.translation;
        sample.nextLine = cue.next;
        sample.wordStart = cue.start;
        sample.wordEnd = cue.end;
        sample.wordFraction = cue.fraction;
        sample.wordDuration = cue.duration;
        return sample;
    }

    bool send(Control control, double seconds) const {
        if (!active || blankSince!=Clock::time_point{}) return false;
        switch (control) {
        case Control::play: return awaitResult(active.TryTogglePlayPauseAsync());
        case Control::previous: return awaitResult(active.TrySkipPreviousAsync());
        case Control::next: return awaitResult(active.TrySkipNextAsync());
        case Control::seek: {
            if (!sample.canSeek || seconds<0 || seconds>sample.duration) return false;
            auto ticks = std::llround(seconds*1e7);
            if (startTicks>INT64_MAX-ticks) return false;
            return awaitResult(active.TryChangePlaybackPositionAsync(startTicks+ticks));
        }
        default: return false;
        }
    }
};
}

void Media::start(HWND window, const Settings& settings) {
    worker = std::jthread([this,window,&settings](std::stop_token stop) {
        const auto init = RoInitialize(RO_INIT_MULTITHREADED);
        try {
            winrt::check_hresult(init);
            poll(stop,window,settings);
        } catch (...) {
            auto failure = std::make_shared<Playback>();
            failure->failed = true;
            latest.store(failure);
            PostMessageW(window,changed,0,0);
        }
        if (SUCCEEDED(init)) RoUninitialize();
    });
}

void Media::suspend(bool active) {
    std::lock_guard lock(mutex);
    suspended = active;
    if (active && !commands.empty()) {
        receipt.store(commands.back().id<<1);
        commands.clear();
    }
    signal.notify_one();
}

uint64_t Media::enqueue(Control control, const Playback& current, double seconds) {
    if (current.key.empty() || (control==Control::seek && (!current.canSeek || !std::isfinite(seconds) || seconds<0 || seconds>current.duration))) return 0;
    std::lock_guard lock(mutex);
    if (suspended || commands.size()>=8) return 0;
    commands.push_back({++sequence,control,current.key,seconds});
    signal.notify_one();
    return sequence;
}

void Media::poll(std::stop_token stop, HWND window, const Settings& settings) {
    Backend backend(settings);
    unsigned failures{};
    while (!stop.stop_requested()) {
        Command command{};
        {
            std::unique_lock lock(mutex);
            if (suspended) {
                lock.unlock();
                backend.switchSession(nullptr);
                backend.manager = nullptr;
                lock.lock();
            }
            signal.wait(lock,stop,[&]{ return !suspended; });
            if (stop.stop_requested()) break;
            if (!commands.empty()) {
                command = std::move(commands.front());
                commands.pop_front();
            }
        }
        Playback current;
        bool sent = false;
        try {
            current = backend.snapshot(command.id!=0);
            failures = 0;
            if (command.id && command.key==current.key && !stop.stop_requested()) {
                try { sent = backend.send(command.control,command.seconds); }
                catch (const winrt::hresult_error&) {}
            }
        } catch (const winrt::hresult_error& error) {
            if (++failures>=3) {
                if (failures==3) std::fprintf(stderr,"GSMTC unavailable (0x%08lX)\n",static_cast<unsigned long>(error.code()));
                backend.switchSession(nullptr);
                backend.manager = nullptr;
            }
            current.failed = true;
        }
        if (command.id) {
            auto previous = receipt.load();
            if ((previous>>1)<command.id) receipt.compare_exchange_strong(previous,(command.id<<1)|uint64_t(sent));
            PostMessageW(window,changed,0,0);
        }
        auto delay = failures>=3 ? 2s : current.playing ? 90ms : 600ms;
        auto last = latest.load();
        if ((!last || *last!=current) && (!failures || failures>=3)) {
            latest.store(std::make_shared<Playback>(std::move(current)));
            PostMessageW(window,changed,0,0);
        }
        std::unique_lock lock(mutex);
        signal.wait_for(lock,stop,delay,[&]{ return suspended || !commands.empty(); });
    }
}
}
