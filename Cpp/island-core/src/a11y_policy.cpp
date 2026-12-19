#include "a11y_policy.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace island::a11y {
namespace {

std::atomic<bool> g_systemClientAreaAnimation{true};
std::atomic<bool> g_systemInitialized{false};

void ensureSystemInitialized() noexcept {
    bool expected = false;
    if (g_systemInitialized.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        g_systemClientAreaAnimation.store(querySystemClientAreaAnimation(), std::memory_order_release);
    }
}

size_t skipWhitespace(std::string_view json, size_t pos) noexcept {
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) {
        ++pos;
    }
    return pos;
}

std::optional<size_t> findJsonValueStart(std::string_view json, std::string_view key) noexcept {
    std::string pattern;
    pattern.reserve(key.size() + 2);
    pattern.push_back('"');
    pattern.append(key);
    pattern.push_back('"');

    size_t searchPos = 0;
    while (searchPos < json.size()) {
        size_t found = json.find(pattern, searchPos);
        if (found == std::string_view::npos) return std::nullopt;
        size_t afterKey = skipWhitespace(json, found + pattern.size());
        if (afterKey < json.size() && json[afterKey] == ':') {
            return skipWhitespace(json, afterKey + 1);
        }
        searchPos = found + pattern.size();
    }
    return std::nullopt;
}

std::optional<bool> parseJsonBool(std::string_view json, std::string_view key) noexcept {
    auto pos = findJsonValueStart(json, key);
    if (!pos) return std::nullopt;
    std::string_view tail = json.substr(*pos);
    if (tail.starts_with("true")) return true;
    if (tail.starts_with("false")) return false;
    return std::nullopt;
}

std::optional<double> parseJsonNumber(std::string_view json, std::string_view key) noexcept {
    auto pos = findJsonValueStart(json, key);
    if (!pos || *pos >= json.size()) return std::nullopt;
    size_t end = *pos;
    while (end < json.size()) {
        const char ch = json[end];
        if ((ch >= '0' && ch <= '9') || ch == '.' || ch == '-' || ch == '+' || ch == 'e' || ch == 'E') {
            ++end;
        } else {
            break;
        }
    }
    if (end == *pos) return std::nullopt;
    std::string token(json.substr(*pos, end - *pos));
    char* parsedEnd = nullptr;
    const double val = std::strtod(token.c_str(), &parsedEnd);
    if (parsedEnd == token.c_str() || !std::isfinite(val)) return std::nullopt;
    return val;
}

} // namespace

bool isMotionAllowed(const MotionInputs& inputs) noexcept {
    return inputs.animationEnabled && !inputs.reduceMotionEnabled && !inputs.persistentReducedMotion &&
           inputs.systemClientAreaAnimation;
}

bool isAppMotionAllowed(bool animationEnabled, bool reduceMotionEnabled, bool persistentReducedMotion) noexcept {
    return animationEnabled && !reduceMotionEnabled && !persistentReducedMotion;
}

bool querySystemClientAreaAnimation() noexcept {
#ifdef _WIN32
    BOOL enabled = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0)) {
        return enabled != FALSE;
    }
    return true;
#else
    return true;
#endif
}

bool systemClientAreaAnimation() noexcept {
    ensureSystemInitialized();
    return g_systemClientAreaAnimation.load(std::memory_order_acquire);
}

bool refreshSystemClientAreaAnimation() noexcept {
    const bool current = querySystemClientAreaAnimation();
    g_systemInitialized.store(true, std::memory_order_release);
    const bool previous = g_systemClientAreaAnimation.exchange(current, std::memory_order_acq_rel);
    return previous != current;
}

void setSystemClientAreaAnimationForTest(bool enabled) noexcept {
    g_systemInitialized.store(true, std::memory_order_release);
    g_systemClientAreaAnimation.store(enabled, std::memory_order_release);
}

CrystalTiming clampCrystalTiming(float age, float rippleAge, bool motionAllowed) noexcept {
    if (!motionAllowed) {
        return CrystalTiming{kCrystalStaticAge, kCrystalStaticRippleAge};
    }
    return CrystalTiming{age, rippleAge};
}

double clampTimingMultiplier(double multiplier) noexcept {
    if (!std::isfinite(multiplier)) return TimingConfig::kMinMultiplier;
    return std::clamp(multiplier, TimingConfig::kMinMultiplier, TimingConfig::kMaxMultiplier);
}

std::optional<uint64_t> scaledDurationMs(uint64_t baseDurationMs, const TimingConfig& config) noexcept {
    if (!config.autoDismiss) return std::nullopt;
    const double clamped = clampTimingMultiplier(config.multiplier);
    const double scaled = static_cast<double>(baseDurationMs) * clamped;
    if (!std::isfinite(scaled) || scaled <= 0.0) return 0u;
    if (scaled >= static_cast<double>(std::numeric_limits<uint64_t>::max())) {
        return std::numeric_limits<uint64_t>::max();
    }
    return static_cast<uint64_t>(std::llround(scaled));
}

bool updaterShouldAutoDismissFailure() noexcept {
    return false;
}

ParsedSettings parseSettingsJson(std::string_view json) noexcept {
    ParsedSettings parsed{};
    if (auto anim = parseJsonBool(json, "Animation")) {
        parsed.animationEnabled = *anim;
    }
    if (auto reduce = parseJsonBool(json, "ReduceMotionEnabled")) {
        parsed.reduceMotionEnabled = *reduce;
    }
    if (auto autoDismiss = parseJsonBool(json, "AlertAutoDismissEnabled")) {
        parsed.timing.autoDismiss = *autoDismiss;
    }
    if (auto mult = parseJsonNumber(json, "AlertTimingMultiplier")) {
        parsed.timing.multiplier = clampTimingMultiplier(*mult);
    }
    return parsed;
}

void AlertTimer::start(uint64_t nowMs, uint64_t baseDurationMs, const TimingConfig& config, bool paused) noexcept {
    active_ = true;
    autoDismiss_ = config.autoDismiss;
    paused_ = paused;
    multiplier_ = clampTimingMultiplier(config.multiplier);
    baseDurationMs_ = baseDurationMs;
    lastUpdatedMs_ = nowMs;
    if (auto scaled = scaledDurationMs(baseDurationMs, config)) {
        remainingMs_ = *scaled;
    } else {
        remainingMs_ = 0;
    }
}

void AlertTimer::cancel() noexcept {
    active_ = false;
    autoDismiss_ = true;
    paused_ = false;
    multiplier_ = 1.0;
    baseDurationMs_ = 0;
    remainingMs_ = 0;
    lastUpdatedMs_ = 0;
}

void AlertTimer::advance(uint64_t nowMs) noexcept {
    if (!active_) return;
    if (!autoDismiss_ || paused_) {
        if (nowMs > lastUpdatedMs_) lastUpdatedMs_ = nowMs;
        return;
    }
    if (nowMs <= lastUpdatedMs_) return;
    const uint64_t elapsed = nowMs - lastUpdatedMs_;
    remainingMs_ = (elapsed >= remainingMs_) ? 0 : (remainingMs_ - elapsed);
    lastUpdatedMs_ = nowMs;
}

void AlertTimer::setPaused(uint64_t nowMs, bool paused) noexcept {
    if (!active_) {
        paused_ = paused;
        return;
    }
    advance(nowMs);
    paused_ = paused;
    if (nowMs > lastUpdatedMs_) lastUpdatedMs_ = nowMs;
}

void AlertTimer::updateConfig(uint64_t nowMs, const TimingConfig& config) noexcept {
    if (!active_) return;
    advance(nowMs);
    const double nextMult = clampTimingMultiplier(config.multiplier);
    if (!config.autoDismiss) {
        autoDismiss_ = false;
        multiplier_ = nextMult;
        return;
    }
    if (!autoDismiss_) {
        autoDismiss_ = true;
        multiplier_ = nextMult;
        remainingMs_ = scaledDurationMs(baseDurationMs_, config).value_or(0);
        lastUpdatedMs_ = nowMs;
        return;
    }
    if (multiplier_ > 0.0 && std::abs(nextMult - multiplier_) > 1e-9) {
        const double ratio = nextMult / multiplier_;
        const double rescaled = static_cast<double>(remainingMs_) * ratio;
        remainingMs_ = std::isfinite(rescaled) && rescaled > 0.0 ? static_cast<uint64_t>(std::llround(rescaled)) : 0u;
    }
    multiplier_ = nextMult;
}

uint64_t AlertTimer::remainingMs(uint64_t nowMs) const noexcept {
    if (!active_ || !autoDismiss_) return 0;
    if (paused_ || nowMs <= lastUpdatedMs_) return remainingMs_;
    const uint64_t elapsed = nowMs - lastUpdatedMs_;
    return (elapsed >= remainingMs_) ? 0 : (remainingMs_ - elapsed);
}

bool AlertTimer::expired(uint64_t nowMs) const noexcept {
    if (!active_ || !autoDismiss_ || paused_) return false;
    return remainingMs(nowMs) == 0;
}

bool AlertTimer::tick(uint64_t nowMs, bool paused) noexcept {
    if (!active_) return false;
    advance(nowMs);
    paused_ = paused;
    if (autoDismiss_ && !paused_ && remainingMs_ == 0) {
        cancel();
        return true;
    }
    return false;
}

} // namespace island::a11y
