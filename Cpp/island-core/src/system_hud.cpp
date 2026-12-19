#include "system_hud.h"

namespace island::hud {

std::wstring kindToString(Kind kind) {
    switch (kind) {
    case Kind::Volume:
        return L"volume";
    case Kind::Brightness:
        return L"brightness";
    case Kind::None:
    default:
        return L"none";
    }
}

Kind kindFromString(std::wstring_view text) {
    if (text == L"volume" || text == L"Volume") return Kind::Volume;
    if (text == L"brightness" || text == L"Brightness") return Kind::Brightness;
    return Kind::None;
}

std::wstring backendToString(BrightnessBackend backend) {
    switch (backend) {
    case BrightnessBackend::Wmi:
        return L"wmi";
    case BrightnessBackend::DdcCi:
        return L"ddc";
    case BrightnessBackend::Mock:
        return L"mock";
    case BrightnessBackend::None:
    default:
        return L"none";
    }
}

void StateMachine::setConfig(Config cfg) {
    cfg.clamp();
    if (cfg == config_) return;
    config_ = cfg;
    if ((hud_.kind == Kind::Volume && !config_.volumeHudEnabled) ||
        (hud_.kind == Kind::Brightness && !config_.brightnessHudEnabled)) {
        hud_.visible = false;
        hud_.kind = Kind::None;
        hud_.interacting = false;
    }
    ++revision_;
}

void StateMachine::seedBaseline(const SystemSnapshot& initial) {
    system_ = initial;
    if (system_.volume >= 0) system_.volume = std::clamp(system_.volume, 0, 100);
    if (system_.brightness >= 0) system_.brightness = std::clamp(system_.brightness, 0, 100);
    seeded_ = true;
    ++revision_;
}

void StateMachine::refreshBaselineFromBackends() {
    SystemSnapshot snap = system_;
    if (volumeBackend_) {
        const auto v = volumeBackend_->read();
        snap.volumeSupported = v.supported;
        snap.volume = v.supported ? std::clamp(v.level, 0, 100) : -1;
        snap.muted = v.supported && v.muted;
    }
    if (brightnessBackend_) {
        const auto b = brightnessBackend_->read();
        snap.brightnessSupported = b.supported;
        snap.brightness = b.supported ? std::clamp(b.level, 0, 100) : -1;
        snap.brightnessBackend = b.supported ? b.backend : BrightnessBackend::None;
    }
    seedBaseline(snap);
}

void StateMachine::activateHud(Kind kind, int level, bool muted, uint64_t nowMs) {
    const int clamped = std::clamp(level, 0, 100);
    const bool switchingKind = !hud_.visible || hud_.kind != kind;
    hud_.kind = kind;
    hud_.visible = true;
    hud_.level = clamped;
    if (switchingKind) {
        hud_.displayLevel = static_cast<float>(clamped);
    }
    hud_.muted = (kind == Kind::Volume) ? muted : false;
    hud_.shownAtMs = nowMs;
    hud_.expiresAtMs = nowMs + static_cast<uint64_t>(config_.durationMs);
    ++hud_.sequence;
    ++revision_;
}

bool StateMachine::onExternalVolumeChanged(int level, bool muted, uint64_t nowMs) {
    const int clamped = std::clamp(level, 0, 100);
    const bool valueChanged = !system_.volumeSupported || system_.volume != clamped || system_.muted != muted;
    system_.volumeSupported = true;
    system_.volume = clamped;
    system_.muted = muted;

    if (!seeded_) {
        seeded_ = true;
        ++revision_;
        return valueChanged;
    }
    if (!valueChanged) return false;

    const bool withinSelfEcho = (lastSelfVolumeWriteMs_ != 0 && nowMs >= lastSelfVolumeWriteMs_ &&
                                 nowMs - lastSelfVolumeWriteMs_ <= kSelfWriteGraceMs);
    if (!withinSelfEcho && config_.volumeHudEnabled) {
        activateHud(Kind::Volume, clamped, muted, nowMs);
    } else if (hud_.visible && hud_.kind == Kind::Volume) {
        hud_.level = clamped;
        hud_.muted = muted;
        hud_.expiresAtMs = nowMs + static_cast<uint64_t>(config_.durationMs);
        ++revision_;
    } else {
        ++revision_;
    }
    return true;
}

bool StateMachine::onExternalBrightnessChanged(int level, uint64_t nowMs, BrightnessBackend backend) {
    const int clamped = std::clamp(level, 0, 100);
    const bool valueChanged = !system_.brightnessSupported || system_.brightness != clamped;
    system_.brightnessSupported = true;
    system_.brightness = clamped;
    if (backend != BrightnessBackend::None) system_.brightnessBackend = backend;

    if (!seeded_) {
        seeded_ = true;
        ++revision_;
        return valueChanged;
    }
    if (!valueChanged) return false;

    const bool withinSelfEcho = (lastSelfBrightnessWriteMs_ != 0 && nowMs >= lastSelfBrightnessWriteMs_ &&
                                 nowMs - lastSelfBrightnessWriteMs_ <= kSelfWriteGraceMs);
    if (!withinSelfEcho && config_.brightnessHudEnabled) {
        activateHud(Kind::Brightness, clamped, false, nowMs);
    } else if (hud_.visible && hud_.kind == Kind::Brightness) {
        hud_.level = clamped;
        hud_.expiresAtMs = nowMs + static_cast<uint64_t>(config_.durationMs);
        ++revision_;
    } else {
        ++revision_;
    }
    return true;
}

bool StateMachine::setVolume(int level, uint64_t nowMs, bool triggerHud) {
    const int clamped = std::clamp(level, 0, 100);
    if (volumeBackend_) {
        if (!volumeBackend_->setLevel(clamped)) return false;
        if (clamped > 0 && system_.muted) {
            (void)volumeBackend_->setMuted(false);
        }
    }
    system_.volumeSupported = true;
    system_.volume = clamped;
    if (clamped > 0 && system_.muted) system_.muted = false;
    seeded_ = true;
    lastSelfVolumeWriteMs_ = nowMs;

    if (triggerHud && config_.volumeHudEnabled) {
        activateHud(Kind::Volume, system_.volume, system_.muted, nowMs);
    } else {
        if (hud_.visible && hud_.kind == Kind::Volume) {
            hud_.level = system_.volume;
            hud_.muted = system_.muted;
            hud_.expiresAtMs = nowMs + static_cast<uint64_t>(config_.durationMs);
        }
        ++revision_;
    }
    return true;
}

bool StateMachine::adjustVolumeByStep(int wheelSteps, uint64_t nowMs, bool triggerHud) {
    if (wheelSteps == 0) return false;
    const int base = system_.volume >= 0 ? system_.volume : 50;
    const int target = std::clamp(base + wheelSteps * config_.stepPercent, 0, 100);
    return setVolume(target, nowMs, triggerHud);
}

bool StateMachine::setMuted(bool muted, uint64_t nowMs, bool triggerHud) {
    if (volumeBackend_) {
        if (!volumeBackend_->setMuted(muted)) return false;
    }
    system_.volumeSupported = true;
    if (system_.volume < 0) system_.volume = 50;
    system_.muted = muted;
    seeded_ = true;
    lastSelfVolumeWriteMs_ = nowMs;

    if (triggerHud && config_.volumeHudEnabled) {
        activateHud(Kind::Volume, system_.volume, system_.muted, nowMs);
    } else {
        if (hud_.visible && hud_.kind == Kind::Volume) {
            hud_.muted = system_.muted;
            hud_.expiresAtMs = nowMs + static_cast<uint64_t>(config_.durationMs);
        }
        ++revision_;
    }
    return true;
}

bool StateMachine::toggleMute(uint64_t nowMs, bool triggerHud) {
    return setMuted(!system_.muted, nowMs, triggerHud);
}

bool StateMachine::setBrightness(int level, uint64_t nowMs, bool triggerHud) {
    if (!system_.brightnessSupported && !brightnessBackend_) return false;
    const int clamped = std::clamp(level, 0, 100);
    if (brightnessBackend_) {
        if (!brightnessBackend_->setLevel(clamped)) return false;
    }
    system_.brightnessSupported = true;
    system_.brightness = clamped;
    seeded_ = true;
    lastSelfBrightnessWriteMs_ = nowMs;

    if (triggerHud && config_.brightnessHudEnabled) {
        activateHud(Kind::Brightness, system_.brightness, false, nowMs);
    } else {
        if (hud_.visible && hud_.kind == Kind::Brightness) {
            hud_.level = system_.brightness;
            hud_.expiresAtMs = nowMs + static_cast<uint64_t>(config_.durationMs);
        }
        ++revision_;
    }
    return true;
}

bool StateMachine::adjustBrightnessByStep(int wheelSteps, uint64_t nowMs, bool triggerHud) {
    if (wheelSteps == 0) return false;
    if (!system_.brightnessSupported && !brightnessBackend_) return false;
    const int base = system_.brightness >= 0 ? system_.brightness : 50;
    const int target = std::clamp(base + wheelSteps * config_.stepPercent, 0, 100);
    return setBrightness(target, nowMs, triggerHud);
}

bool StateMachine::setDnd(bool enabled) {
    if (system_.dnd == enabled) return false;
    system_.dnd = enabled;
    ++revision_;
    return true;
}

bool StateMachine::toggleDnd() {
    return setDnd(!system_.dnd);
}

bool StateMachine::setMicMuted(bool muted) {
    if (system_.micMuted == muted) return false;
    system_.micMuted = muted;
    ++revision_;
    return true;
}

bool StateMachine::showPreview(Kind kind, int level, bool muted, uint64_t nowMs) {
    if (kind == Kind::None) return false;
    activateHud(kind, level, muted, nowMs);
    return true;
}

void StateMachine::setInteracting(bool active, uint64_t nowMs) {
    if (hud_.interacting == active) {
        if (active && hud_.visible) {
            hud_.expiresAtMs = nowMs + static_cast<uint64_t>(config_.durationMs);
        }
        return;
    }
    hud_.interacting = active;
    if (hud_.visible) {
        hud_.expiresAtMs = nowMs + static_cast<uint64_t>(config_.durationMs);
        ++revision_;
    }
}

bool StateMachine::tick(uint64_t nowMs, float dtSeconds, bool paused) {
    if (!hud_.visible) return false;
    bool changed = false;

    const float target = static_cast<float>(hud_.level);
    const float diff = target - hud_.displayLevel;
    if (std::abs(diff) > 0.05f && dtSeconds > 0.f) {
        const float alpha = 1.f - std::exp(-std::clamp(dtSeconds, 0.f, 0.25f) * 18.f);
        hud_.displayLevel += diff * alpha;
        if (std::abs(target - hud_.displayLevel) <= 0.1f) hud_.displayLevel = target;
        changed = true;
    } else if (hud_.displayLevel != target) {
        hud_.displayLevel = target;
        changed = true;
    }

    if (hud_.interacting || paused) {
        hud_.expiresAtMs = nowMs + static_cast<uint64_t>(config_.durationMs);
        return changed;
    }

    if (nowMs >= hud_.expiresAtMs) {
        hud_.visible = false;
        hud_.kind = Kind::None;
        hud_.interacting = false;
        ++revision_;
        return true;
    }
    return changed;
}

bool StateMachine::dismiss() {
    if (!hud_.visible) return false;
    hud_.visible = false;
    hud_.kind = Kind::None;
    hud_.interacting = false;
    ++revision_;
    return true;
}

int levelFromSliderX(const Rect& track, float x) noexcept {
    if (track.width <= 0.f) return 0;
    const float frac = std::clamp((x - track.left) / track.width, 0.f, 1.f);
    return std::clamp(static_cast<int>(std::lround(frac * 100.f)), 0, 100);
}

} // namespace island::hud
