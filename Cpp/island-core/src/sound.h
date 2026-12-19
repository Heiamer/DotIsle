#pragma once
#include "store.h"
#include <span>

namespace island {
struct Chime {
    unsigned rate{}, channels{};
    std::vector<int16_t> samples;
    static Chime decode(std::span<const uint8_t> bytes, double volume);
    static Chime builtin(View kind, double volume);
};

class Sounds {
    struct Playback;
    std::unique_ptr<Playback> current;
    ULONGLONG next = 0;

public:
    Sounds();
    ~Sounds();
    static void defaults(const Object& config);
    static void migrate(const Object& config, const Object& stored);
    static bool change(const Object& config, View command, const Object& value);
    bool play(const Object& config, Text category, bool muted, const Object& preview = nullptr);
    void poll(bool allowed);
    bool active() const { return current != nullptr; }
};
} // namespace island
