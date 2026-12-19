#include "sound.h"
#include <wrl/client.h>
#include <xaudio2.h>

namespace island {
static constexpr struct {
    View id, file;
} cues[]{{L"Soft", L"notification-soft.wav"},
         {L"Glass", L"notification-glass.wav"},
         {L"Bell", L"todo-bell.wav"},
         {L"Connect", L"device-connect.wav"},
         {L"Bubble", L"bubble.wav"},
         {L"Bloom", L"bloom.wav"},
         {L"Ripple", L"ripple.wav"},
         {L"Breeze", L"breeze.wav"},
         {L"Wood", L"wood.wav"},
         {L"Rise", L"rise.wav"},
         {L"Drop", L"drop.wav"},
         {L"Finish", L"finish.wav"}};
static constexpr struct {
    const wchar_t* prefix;
    View kind;
    double volume;
} categories[]{{L"Notification", L"Soft", 35}, {L"Todo", L"Bell", 45}, {L"Device", L"Connect", 55}};
static constexpr size_t maxBytes = 8 * 1024 * 1024;

static View filename(View kind) {
    for (auto cue : cues)
        if (cue.id == kind) return cue.file;
    throw L"内置音效无效";
}

Chime Chime::decode(std::span<const uint8_t> bytes, double volume) {
    auto word = [&](size_t offset) { return unsigned(bytes[offset]) | (unsigned(bytes[offset + 1]) << 8); };
    auto dword = [&](size_t offset) { return word(offset) | (word(offset + 2) << 16); };
    auto tag = [&](size_t offset, const char* id) { return std::memcmp(bytes.data() + offset, id, 4) == 0; };
    require(volume >= 0 && volume <= 100, L"音量应为 0–100");
    require(bytes.size() >= 12 && bytes.size() <= maxBytes && tag(0, "RIFF") && tag(8, "WAVE") &&
                dword(4) == bytes.size() - 8,
            L"请选择不超过 8 MB 的完整 WAV 文件");
    Chime result;
    std::span<const uint8_t> data;
    for (size_t pos = 12; pos < bytes.size();) {
        require(bytes.size() - pos >= 8, L"音效区块不完整");
        size_t length = dword(pos + 4), start = pos + 8;
        require(length <= bytes.size() - start && length + (length & 1) <= bytes.size() - start, L"音效区块不完整");
        if (tag(pos, "fmt ")) {
            require(!result.rate && length >= 16, L"音效格式信息无效");
            result.channels = word(start + 2);
            result.rate = dword(start + 4);
            require(word(start) == 1 && word(start + 14) == 16 && result.channels >= 1 && result.channels <= 2 &&
                        result.rate >= 8000 && result.rate <= 48000 && word(start + 12) == 2 * result.channels &&
                        dword(start + 8) == result.rate * 2 * result.channels,
                    L"需要 16 位 PCM WAV，单声道或立体声，8–48 kHz");
        } else if (tag(pos, "data")) {
            require(data.empty() && length > 0, L"音频数据无效");
            data = bytes.subspan(start, length);
        }
        pos = start + length + (length & 1);
    }
    require(result.rate && !data.empty() && data.size() <= result.rate * result.channels * 20 &&
                data.size() % (result.channels * 2) == 0,
            L"请选择不超过 10 秒且采样完整的音效");
    result.samples.resize(data.size() / 2);
    std::memcpy(result.samples.data(), data.data(), data.size());
    double gain = volume / 100;
    for (auto& sample : result.samples)
        sample = static_cast<int16_t>(sample * gain);
    return result;
}

static Chime load(const Path& path, double volume) {
    UniqueHandle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    require(static_cast<bool>(file) && GetFileType(file.get()) == FILE_TYPE_DISK, L"找不到本地音效文件");
    LARGE_INTEGER size{};
    require(GetFileSizeEx(file.get(), &size) && size.QuadPart >= 12 && size.QuadPart <= maxBytes, L"音效文件大小无效");
    std::vector<uint8_t> bytes(static_cast<size_t>(size.QuadPart));
    DWORD read{};
    require(ReadFile(file.get(), bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) &&
                read == bytes.size(),
            L"无法读取音效文件");
    return Chime::decode(bytes, volume);
}

Chime Chime::builtin(View kind, double volume) {
    wchar_t exe[32768]{};
    GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
    return load(Path(exe).parent_path() / L"Assets" / L"Sounds" / filename(kind), volume);
}

static Chime custom(const Text& name, double volume) {
    constexpr auto invalid = L"请选择本地 WAV 文件的完整路径";
    Path path(name);
    require(path.is_absolute() && path.root_name().native().size() == 2 && name[1] == L':' &&
                name.find(L':', 2) == Text::npos && name.find(L'\0') == Text::npos &&
                !_wcsicmp(path.extension().c_str(), L".wav"),
            invalid);
    Path part = path.root_path();
    auto drive = GetDriveTypeW(part.c_str());
    require(drive == DRIVE_FIXED || drive == DRIVE_REMOVABLE || drive == DRIVE_RAMDISK, invalid);
    for (auto& segment : path.relative_path()) {
        auto base = segment.native().substr(0, segment.native().find_first_of(L". "));
        require(!base.empty() && _wcsicmp(base.c_str(), L"CON") && _wcsicmp(base.c_str(), L"PRN") &&
                    _wcsicmp(base.c_str(), L"AUX") && _wcsicmp(base.c_str(), L"NUL") &&
                    !(base.size() == 4 &&
                      (!_wcsnicmp(base.c_str(), L"COM", 3) || !_wcsnicmp(base.c_str(), L"LPT", 3)) &&
                      iswdigit(base[3])),
                invalid);
        part /= segment;
        auto flags = GetFileAttributesW(part.c_str());
        require(flags != INVALID_FILE_ATTRIBUTES && !(flags & FILE_ATTRIBUTE_REPARSE_POINT), invalid);
    }
    return load(path, volume);
}

void Sounds::defaults(const Object& config) {
    config.SetNamedValue(L"SoundLibraryVersion", num(2));
    for (auto category : categories) {
        Text prefix(category.prefix);
        config.SetNamedValue(prefix + L"SoundEnabled", flag(true));
        config.SetNamedValue(prefix + L"Sound", str(category.kind));
        config.SetNamedValue(prefix + L"SoundPath", str(L""));
        config.SetNamedValue(prefix + L"SoundSource", str(L"Builtin"));
        config.SetNamedValue(prefix + L"Volume", num(category.volume));
    }
}

static void resetBuiltin(const Object& config) {
    for (auto category : categories) {
        Text prefix(category.prefix);
        if (field(config, prefix + L"SoundSource") != L"Custom")
            config.SetNamedValue(prefix + L"Sound", str(category.kind));
    }
    config.SetNamedValue(L"SoundLibraryVersion", num(2));
}

void Sounds::migrate(const Object& config, const Object& stored) {
    for (auto category : categories) {
        Text prefix(category.prefix);
        auto source = field(stored, prefix + L"SoundSource");
        if (source != L"Builtin" && source != L"Custom")
            config.SetNamedValue(prefix + L"SoundSource",
                                 str(field(config, prefix + L"SoundPath").empty() ? L"Builtin" : L"Custom"));
    }
    if (stored.GetNamedNumber(L"SoundLibraryVersion", 0) < 2) resetBuiltin(config);
}

bool Sounds::change(const Object& config, View command, const Object& value) {
    if (command == L"resetBuiltinSounds") {
        resetBuiltin(config);
        return true;
    }
    if (command == L"soundSelect") {
        auto prefix = field(value, L"category"), source = field(value, L"source", L"Builtin");
        require(std::ranges::any_of(categories, [&](auto category) { return prefix == category.prefix; }),
                L"音效类别无效");
        if (source == L"Builtin") {
            auto kind = field(value, L"kind");
            filename(kind);
            config.SetNamedValue(prefix + L"Sound", str(kind));
        } else {
            require(source == L"Custom", L"音效来源无效");
            custom(field(config, prefix + L"SoundPath"), 100);
        }
        config.SetNamedValue(prefix + L"SoundSource", str(source));
        return true;
    }
    if (command != L"update") return false;
    auto key = field(value, L"key");
    for (auto category : categories) {
        Text prefix(category.prefix);
        if (!key.starts_with(prefix + L"Sound") && key != prefix + L"Volume") continue;
        auto data = value.Lookup(L"value");
        require(config.HasKey(key) && config.Lookup(key).ValueType() == data.ValueType(), L"音效设置类型错误");
        if (key == prefix + L"Sound")
            filename(data.GetString());
        else if (key == prefix + L"SoundPath") {
            Text path(data.GetString());
            if (!path.empty()) custom(path, 100);
            config.SetNamedValue(prefix + L"SoundSource", str(path.empty() ? L"Builtin" : L"Custom"));
        } else if (key == prefix + L"Volume")
            require(data.GetNumber() >= 0 && data.GetNumber() <= 100, L"音量应为 0–100");
        else
            require(key == prefix + L"SoundEnabled", L"请通过音效选择切换来源");
        config.SetNamedValue(key, data);
        return true;
    }
    return false;
}

struct Sounds::Playback {
    struct Destroy {
        void operator()(IXAudio2Voice* voice) const { voice->DestroyVoice(); }
    };
    Chime clip;
    Microsoft::WRL::ComPtr<IXAudio2> engine;
    std::unique_ptr<IXAudio2MasteringVoice, Destroy> master;
    std::unique_ptr<IXAudio2SourceVoice, Destroy> source;
    ULONGLONG deadline{};
    explicit Playback(Chime sound) : clip(std::move(sound)) {
        winrt::check_hresult(XAudio2Create(engine.GetAddressOf()));
        IXAudio2MasteringVoice* output{};
        winrt::check_hresult(engine->CreateMasteringVoice(&output));
        master.reset(output);
        WAVEFORMATEX format{WAVE_FORMAT_PCM,
                            static_cast<WORD>(clip.channels),
                            clip.rate,
                            clip.rate * clip.channels * 2,
                            static_cast<WORD>(clip.channels * 2),
                            16,
                            0};
        IXAudio2SourceVoice* voice{};
        winrt::check_hresult(engine->CreateSourceVoice(&voice, &format));
        source.reset(voice);
        XAUDIO2_BUFFER buffer{};
        buffer.Flags = XAUDIO2_END_OF_STREAM;
        buffer.AudioBytes = static_cast<UINT32>(clip.samples.size() * 2);
        buffer.pAudioData = reinterpret_cast<const BYTE*>(clip.samples.data());
        winrt::check_hresult(source->SubmitSourceBuffer(&buffer));
        winrt::check_hresult(source->Start());
        deadline = GetTickCount64() + 1000 + 1000 * buffer.AudioBytes / format.nAvgBytesPerSec;
    }
};

Sounds::Sounds() = default;
Sounds::~Sounds() = default;

bool Sounds::play(const Object& config, Text category, bool muted, const Object& preview) {
    if (!preview && (!config.GetNamedBoolean(category + L"SoundEnabled") || GetTickCount64() < next || current))
        return false;
    auto volume = config.GetNamedNumber(category + L"Volume");
    if (!preview && !volume) return false;
    auto kind = field(config, category + L"Sound");
    bool useCustom = field(config, category + L"SoundSource") == L"Custom";
    if (preview && preview.HasKey(L"kind")) {
        kind = field(preview, L"kind");
        useCustom = false;
    }
    Chime clip;
    if (useCustom) {
        try {
            clip = custom(field(config, category + L"SoundPath"), volume);
        } catch (const wchar_t*) {
            if (preview) throw;
        }
    }
    if (clip.samples.empty()) clip = Chime::builtin(kind, volume);
    if (!volume) return false;
    if (muted) return true;
    current.reset();
    current = std::make_unique<Playback>(std::move(clip));
    next = GetTickCount64() + 180;
    return true;
}

void Sounds::poll(bool allowed) {
    if (!current) return;
    XAUDIO2_VOICE_STATE state{};
    current->source->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
    if (!allowed || !state.BuffersQueued || GetTickCount64() >= current->deadline) current.reset();
}
} // namespace island
