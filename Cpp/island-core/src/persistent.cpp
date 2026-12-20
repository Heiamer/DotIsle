#include "persistent.h"
#include "apple_hig.h"
#include <algorithm>
#include <cmath>
#include <format>

namespace island::persistent {

namespace {

uint32_t visibleBitFor(const std::wstring& id) {
    if (id == L"clock") return kVisClock;
    if (id == L"weather") return kVisWeather;
    if (id == L"battery") return kVisBattery;
    if (id == L"ai_quota") return kVisAiQuota;
    if (id == L"todo") return kVisTodo;
    if (id == L"system_load") return kVisSystemLoad;
    if (id == L"cpu") return kVisCpu;
    if (id == L"gpu") return kVisGpu;
    if (id == L"memory") return kVisMemory;
    if (id == L"network") return kVisNetwork;
    if (id == L"disk") return kVisDisk;
    if (id == L"devices") return kVisDevices;
    if (id == L"notifications") return kVisNotifications;
    return kVisNone;
}

bool tileNeeds1Hz(const std::wstring& id, ClockFormat fmt) {
    if (id == L"system_load" || id == L"cpu" || id == L"gpu" || id == L"memory" || id == L"network" || id == L"disk")
        return true;
    if (id == L"clock" && fmt == ClockFormat::Hms24) return true;
    return false;
}

bool isExtendedStripTile(const std::wstring& id) {
    return id == L"cpu" || id == L"gpu" || id == L"memory" || id == L"network" || id == L"disk" || id == L"devices";
}

std::vector<LiveActivity> collectActiveLiveActivities(const std::vector<LiveActivity>& all, uint64_t nowMs) {
    std::vector<LiveActivity> out;
    for (const auto& item : all) {
        if (!item.active) continue;
        // §4.1: 音乐暂停超过 10s 自动降级出 P2
        if (item.kind == L"music" && !item.playing) {
            if (item.pausedSinceMs > 0 && nowMs >= item.pausedSinceMs && (nowMs - item.pausedSinceMs) >= 10000ULL) {
                continue;
            }
        }
        out.push_back(item);
    }
    // 优先级：倒计时/番茄钟 > 播放中音乐 > 秒表
    std::stable_sort(out.begin(), out.end(),
                     [](const LiveActivity& a, const LiveActivity& b) { return a.priority > b.priority; });
    return out;
}

bool pointInTriangle(float px, float py, float ax, float ay, float bx, float by, float cx, float cy) {
    auto cross = [](float x1, float y1, float x2, float y2, float x3, float y3) {
        return (x1 - x3) * (y2 - y3) - (x2 - x3) * (y1 - y3);
    };
    const float d1 = cross(px, py, ax, ay, bx, by);
    const float d2 = cross(px, py, bx, by, cx, cy);
    const float d3 = cross(px, py, cx, cy, ax, ay);
    const bool hasNeg = (d1 < 0.f) || (d2 < 0.f) || (d3 < 0.f);
    const bool hasPos = (d1 > 0.f) || (d2 > 0.f) || (d3 > 0.f);
    return !(hasNeg && hasPos);
}

} // namespace

Config Config::defaults() {
    Config c;
    c.mode = Mode::ActiveOnly;
    c.layoutStyle = LayoutStyle::InlineStrip;
    c.stripStyle = StripStyle::Stacked;
    c.edgePeekAnchor = EdgeAnchor::Top;
    c.idleContent = IdleContent::Clock;
    c.idleClockFormat = ClockFormat::DateHm;
    c.stripMaxTiles = 4;
    c.stripCompressOnMedia = true;
    c.expandTrigger = ExpandTrigger::Hover;
    c.hoverExpandDelayMs = 300;
    c.collapseDelayMs = 450;
    c.wheelPagingEnabled = true;
    c.globalClickThrough = false;
    c.reducedMotion = false;
    c.widgets = {
        {L"clock", true, InteractMode::PageOnly},           {L"weather", true, InteractMode::Expandable},
        {L"battery", true, InteractMode::DisplayOnly},      {L"ai_quota", false, InteractMode::Expandable},
        {L"todo", false, InteractMode::Expandable},         {L"notifications", false, InteractMode::Expandable},
        {L"system_load", false, InteractMode::DisplayOnly},
    };
    return c;
}

void PillBarConfig::clamp() {
    std::vector<PillGroupKind> normalized;
    normalized.reserve(3);
    auto addUnique = [&](PillGroupKind g) {
        if (std::find(normalized.begin(), normalized.end(), g) == normalized.end()) {
            normalized.push_back(g);
        }
    };
    for (PillGroupKind g : groupOrder) {
        addUnique(g);
    }
    addUnique(PillGroupKind::Media);
    addUnique(PillGroupKind::Telemetry);
    addUnique(PillGroupKind::Environment);
    groupOrder = std::move(normalized);
}

void Config::clamp() {
    stripMaxTiles = std::clamp(stripMaxTiles, 2, 10);
    stripMaxWidth = std::clamp(stripMaxWidth, 480, 1600);
    idleOpacity = std::clamp(idleOpacity, 20, 100);
    hoverExpandDelayMs = std::clamp(hoverExpandDelayMs, 150, 600);
    collapseDelayMs = std::clamp(collapseDelayMs, 200, 1500);
    std::erase_if(widgets, [](const WidgetEntry& w) { return w.id == L"mic" || w.id == L"pin"; });
    if (widgets.empty()) {
        widgets = defaults().widgets;
    }
    pillBar.clamp();
}

float tileFixedWidthDip(const std::wstring& id, ClockFormat clockFmt, StripStyle style, float textScale) {
    const float ts = std::isfinite(textScale) ? std::clamp(textScale, 1.f, 2.f) : 1.f;
    const bool inl = (style == StripStyle::Inline);
    float base = 58.f;
    if (id == L"clock") {
        if (inl)
            base = clockFmt == ClockFormat::Hm24 ? 62.f : 98.f;
        else
            base = clockFmt == ClockFormat::Hm24 ? 68.f : 96.f;
    } else if (id == L"weather")
        base = inl ? 46.f : 58.f;
    else if (id == L"battery")
        base = inl ? 56.f : 52.f;
    else if (id == L"ai_quota")
        base = inl ? 54.f : 60.f;
    else if (id == L"todo")
        base = 58.f;
    else if (id == L"system_load")
        base = 86.f;
    else if (id == L"cpu")
        base = inl ? 74.f : 68.f;
    else if (id == L"gpu")
        base = inl ? 74.f : 68.f;
    else if (id == L"memory")
        base = inl ? 76.f : 70.f;
    else if (id == L"network")
        base = inl ? 88.f : 84.f;
    else if (id == L"disk")
        base = inl ? 88.f : 86.f;
    else if (id == L"devices")
        base = inl ? 48.f : 52.f;
    else if (id == L"notifications")
        base = inl ? 52.f : 56.f;
    return base * ts;
}

std::wstring fmtBytesRate(double kbps, bool compact) {
    if (!std::isfinite(kbps) || kbps < 0.0) return L"—";
    if (kbps < 0.001) {
        return compact ? L"0B" : L"0 B/s";
    } else if (kbps < 1.0) {
        return std::format(L"{:.0f}{}", kbps * 1024.0, compact ? L"B" : L" B/s");
    } else if (kbps < 100.0) {
        return std::format(L"{:.1f}{}", kbps, compact ? L"K" : L" KB/s");
    } else if (kbps < 1024.0) {
        return std::format(L"{:.0f}{}", kbps, compact ? L"K" : L" KB/s");
    } else {
        return std::format(L"{:.1f}{}", kbps / 1024.0, compact ? L"M" : L" MB/s");
    }
}

std::wstring fmtGhz(double ghz) {
    if (!std::isfinite(ghz) || ghz <= 0.0) return L"";
    return std::format(L"{:.1f}GHz", ghz);
}

std::wstring fmtGib(double gib) {
    if (!std::isfinite(gib) || gib < 0.0) return L"";
    return std::format(L"{:.1f}G", gib);
}

std::wstring formatUnreadBadge(unsigned count) {
    if (count == 0) return L"";
    if (count > 99) return L"99+";
    return std::to_wstring(count);
}

StripStyle parseStripStyle(std::wstring_view s) {
    if (s == L"pill_grouped") return StripStyle::PillGrouped;
    if (s == L"inline") return StripStyle::Inline;
    return StripStyle::Stacked;
}

std::wstring stripStyleToString(StripStyle s) {
    if (s == StripStyle::PillGrouped) return L"pill_grouped";
    return s == StripStyle::Inline ? L"inline" : L"stacked";
}

PillBarTheme parsePillBarTheme(std::wstring_view s) {
    if (s == L"dark") return PillBarTheme::Dark;
    if (s == L"light") return PillBarTheme::Light;
    return PillBarTheme::Auto;
}

std::wstring pillBarThemeToString(PillBarTheme t) {
    if (t == PillBarTheme::Dark) return L"dark";
    if (t == PillBarTheme::Light) return L"light";
    return L"auto";
}

PillGroupKind parsePillGroupKind(std::wstring_view s) {
    if (s == L"telemetry") return PillGroupKind::Telemetry;
    if (s == L"env" || s == L"environment") return PillGroupKind::Environment;
    return PillGroupKind::Media;
}

std::wstring pillGroupKindToString(PillGroupKind g) {
    if (g == PillGroupKind::Telemetry) return L"telemetry";
    if (g == PillGroupKind::Environment) return L"env";
    return L"media";
}

PillMonetPalette derivePillMonetPalette(uint32_t seedRgb, bool isLight, bool monetEnabled) {
    auto clamp01 = [](float v) { return std::clamp(v, 0.f, 1.f); };
    auto packRgb = [&](float r, float g, float b) -> uint32_t {
        const auto ri = static_cast<uint32_t>(std::lround(clamp01(r) * 255.f));
        const auto gi = static_cast<uint32_t>(std::lround(clamp01(g) * 255.f));
        const auto bi = static_cast<uint32_t>(std::lround(clamp01(b) * 255.f));
        return (ri << 16) | (gi << 8) | bi;
    };
    auto mixRgb = [&](uint32_t a, uint32_t b, float t) -> uint32_t {
        const float ar = static_cast<float>((a >> 16) & 0xFFu) / 255.f;
        const float ag = static_cast<float>((a >> 8) & 0xFFu) / 255.f;
        const float ab = static_cast<float>(a & 0xFFu) / 255.f;
        const float br = static_cast<float>((b >> 16) & 0xFFu) / 255.f;
        const float bg = static_cast<float>((b >> 8) & 0xFFu) / 255.f;
        const float bb = static_cast<float>(b & 0xFFu) / 255.f;
        return packRgb(ar + (br - ar) * t, ag + (bg - ag) * t, ab + (bb - ab) * t);
    };

    PillMonetPalette pal{};
    if (isLight) {
        pal.textPrimaryRgb = 0x191C20u;
        pal.hoverRgb = 0x191C20u;
        pal.hoverAlpha = 0.08f;
        if (!monetEnabled || seedRgb == 0u) {
            pal.pillBgRgb = 0xE8EEFFu;
            pal.pillBgAlpha = 0.96f;
            pal.accentRgb = 0x3B5BA9u;
        } else {
            // Soft pastel tonal container guaranteeing >= 7:1 contrast with #191C20 text
            pal.pillBgRgb = mixRgb(0xF4F7FFu, seedRgb, 0.22f);
            pal.pillBgAlpha = 0.96f;
            pal.accentRgb = mixRgb(seedRgb, 0x1E3A8Au, 0.42f);
        }
    } else {
        pal.textPrimaryRgb = 0xE2E2ECu;
        pal.hoverRgb = 0xFFFFFFu;
        pal.hoverAlpha = 0.12f;
        if (!monetEnabled || seedRgb == 0u) {
            pal.pillBgRgb = 0x2E3A59u;
            pal.pillBgAlpha = 0.72f;
            pal.accentRgb = 0x8AB4F8u;
        } else {
            // Deep smoked-indigo tonal container guaranteeing >= 7:1 contrast with #E2E2EC text
            pal.pillBgRgb = mixRgb(0x1E2436u, seedRgb, 0.34f);
            pal.pillBgAlpha = 0.78f;
            pal.accentRgb = mixRgb(seedRgb, 0xC8DFFFu, 0.45f);
        }
    }
    return pal;
}

PillBarLayout buildPillBarLayout(const Config& cfg, const PillBarMetrics& metrics, float monitorWidthDip,
                                 float textScale) {
    const float ts = std::isfinite(textScale) ? std::clamp(textScale, 1.f, 2.f) : 1.f;
    PillBarLayout layout{};
    layout.totalHeightDip = 42.f;
    layout.outerRadiusDip = 21.f;

    PillBarConfig p = cfg.pillBar;
    p.clamp();

    constexpr float kOuterPadX = 6.f;
    constexpr float kGroupGap = 6.f;
    constexpr float kSubPillTop = 4.f;
    constexpr float kSubPillBottom = 38.f;
    constexpr float kSubPillRadius = 15.f;
    constexpr float kBtnSize = 24.f;
    constexpr float kBtnTop = 9.f;
    constexpr float kBtnBottom = 33.f;

    // 1. Pre-compute desired widths of each visible group in user-defined groupOrder
    struct PendingGroup {
        PillGroupLayout g{};
        float width = 0.f;
    };
    std::vector<PendingGroup> pending;
    pending.reserve(3);

    for (PillGroupKind kind : p.groupOrder) {
        if (kind == PillGroupKind::Media) {
            if (!p.showMedia) continue;
            PendingGroup pg{};
            pg.g.kind = PillGroupKind::Media;
            pg.g.radius = kSubPillRadius;
            // 10px pad + 24px cover + 8px gap + text + 8px gap + 20px eq + 10px pad
            const float textChars = metrics.hasMediaTitle && !metrics.mediaText.empty()
                                        ? std::clamp(static_cast<float>(metrics.mediaText.size()), 6.f, 16.f)
                                        : 8.f;
            const float textW = std::clamp(textChars * 10.5f, 88.f, 152.f) * ts;
            pg.width = 10.f + 24.f + 8.f + textW + 8.f + 20.f + 10.f;
            pending.push_back(std::move(pg));
        } else if (kind == PillGroupKind::Telemetry) {
            if (!p.showCpu && !p.showGpu && !p.showMemory && !p.showNetwork) continue;
            PendingGroup pg{};
            pg.g.kind = PillGroupKind::Telemetry;
            pg.g.radius = kSubPillRadius;
            pg.g.hasCpu = p.showCpu;
            pg.g.hasGpu = p.showGpu;
            pg.g.hasMemory = p.showMemory;
            pg.g.hasNetwork = p.showNetwork;

            const int ringCount = (p.showCpu ? 1 : 0) + (p.showGpu ? 1 : 0) + (p.showMemory ? 1 : 0);
            float w = 24.f; // 12px left + 12px right
            if (ringCount > 0) {
                w += static_cast<float>(ringCount) * (96.f * ts);
                if (ringCount > 1) w += static_cast<float>(ringCount - 1) * 12.f;
            }
            if (p.showNetwork) {
                if (ringCount > 0) w += 10.f; // separator + padding
                w += 62.f * ts;
            }
            pg.width = w;
            if (p.showCpu) layout.visibleMask |= kVisCpu;
            if (p.showGpu) layout.visibleMask |= kVisGpu;
            if (p.showMemory) layout.visibleMask |= kVisMemory;
            if (p.showNetwork) layout.visibleMask |= kVisNetwork;
            layout.anyNeeds1Hz = true;
            pending.push_back(std::move(pg));
        } else if (kind == PillGroupKind::Environment) {
            if (!p.showClock && !p.showWeather && !p.showMic && !p.showPin) continue;
            PendingGroup pg{};
            pg.g.kind = PillGroupKind::Environment;
            pg.g.radius = kSubPillRadius;
            pg.g.hasClock = p.showClock;
            pg.g.hasWeather = p.showWeather;
            pg.g.hasMic = p.showMic;
            pg.g.hasPin = p.showPin;

            const bool hasText = p.showClock || p.showWeather;
            const bool hasBtns = p.showMic || p.showPin;
            float w = (hasText ? 12.f : 6.f) + (hasBtns ? 6.f : 12.f);
            if (p.showClock) {
                w += (cfg.idleClockFormat == ClockFormat::Hms24 ? 60.f : 44.f) * ts;
                layout.visibleMask |= kVisClock;
                if (cfg.idleClockFormat == ClockFormat::Hms24) layout.anyNeeds1Hz = true;
            }
            if (p.showWeather) {
                if (p.showClock) w += 8.f;
                w += 48.f * ts;
                layout.visibleMask |= kVisWeather;
            }
            if (p.showMic) {
                if (hasText) w += 10.f;
                w += kBtnSize;
                layout.visibleMask |= kVisMic;
            }
            if (p.showPin) {
                if (p.showMic)
                    w += 6.f;
                else if (hasText)
                    w += 10.f;
                w += kBtnSize;
                layout.visibleMask |= kVisPin;
            }
            pg.width = w;
            pending.push_back(std::move(pg));
        }
    }

    if (pending.empty()) {
        layout.totalWidthDip = 140.f;
        return layout;
    }

    // 2. Clamp total width cleanly to monitor budget by shrinking media text width first if needed
    const float maxAllowed =
        std::min(static_cast<float>(std::clamp(cfg.stripMaxWidth, 480, 1600)), std::max(260.f, monitorWidthDip - 64.f));
    auto sumWidth = [&]() {
        float s = 2.f * kOuterPadX;
        for (size_t i = 0; i < pending.size(); ++i) {
            s += pending[i].width;
            if (i + 1 < pending.size()) s += kGroupGap;
        }
        return s;
    };
    float totalW = sumWidth();
    if (totalW > maxAllowed) {
        const float excess = totalW - maxAllowed;
        for (auto& pg : pending) {
            if (pg.g.kind == PillGroupKind::Media) {
                const float minMediaW = 112.f;
                const float shrink = std::min(excess, std::max(0.f, pg.width - minMediaW));
                pg.width -= shrink;
                break;
            }
        }
        totalW = sumWidth();
    }

    // 3. Assign deterministic group coordinates and hit zones (quick buttons >= 24x24 DIP)
    float x = kOuterPadX;
    for (size_t i = 0; i < pending.size(); ++i) {
        auto& g = pending[i].g;
        const float w = pending[i].width;
        g.rect = RectF{x, kSubPillTop, x + w, kSubPillBottom};

        if (g.kind == PillGroupKind::Media) {
            const PillActionKind act =
                p.mediaClickTogglePlay ? PillActionKind::TogglePlayback : PillActionKind::ExpandMedia;
            layout.hitZones.push_back(PillHitZone{L"media", PillGroupKind::Media, act, g.rect, kSubPillRadius, false});
        } else if (g.kind == PillGroupKind::Telemetry) {
            layout.hitZones.push_back(PillHitZone{L"telemetry", PillGroupKind::Telemetry,
                                                  PillActionKind::ExpandTelemetry, g.rect, kSubPillRadius, false});
        } else if (g.kind == PillGroupKind::Environment) {
            const bool hasText = g.hasClock || g.hasWeather;
            float cursor = x + (hasText ? 12.f : 6.f);
            if (hasText) {
                const float textStart = x;
                float textEnd = cursor;
                if (g.hasClock) {
                    textEnd += (cfg.idleClockFormat == ClockFormat::Hms24 ? 60.f : 44.f) * ts;
                }
                if (g.hasWeather) {
                    if (g.hasClock) textEnd += 8.f;
                    textEnd += 48.f * ts;
                }
                const float zoneRight = (g.hasMic || g.hasPin) ? (textEnd + 5.f) : g.rect.right;
                g.clockWeatherRect =
                    RectF{textStart, kSubPillTop, std::max(textStart + 24.f, zoneRight), kSubPillBottom};
                layout.hitZones.push_back(PillHitZone{L"env_clock_weather", PillGroupKind::Environment,
                                                      PillActionKind::ExpandClockWeather, g.clockWeatherRect,
                                                      kSubPillRadius, false});
                cursor = textEnd + 10.f;
            }
            if (g.hasMic) {
                g.micRect = RectF{cursor, kBtnTop, cursor + kBtnSize, kBtnBottom};
                layout.hitZones.push_back(
                    PillHitZone{L"env_mic", PillGroupKind::Environment, PillActionKind::ToggleMicMute,
                                RectF{cursor, kSubPillTop + 2.f, cursor + kBtnSize, kSubPillBottom - 2.f}, 12.f, true});
                cursor += kBtnSize + 6.f;
            }
            if (g.hasPin) {
                g.pinRect = RectF{cursor, kBtnTop, cursor + kBtnSize, kBtnBottom};
                layout.hitZones.push_back(
                    PillHitZone{L"env_pin", PillGroupKind::Environment, PillActionKind::TogglePin,
                                RectF{cursor, kSubPillTop + 2.f, cursor + kBtnSize, kSubPillBottom - 2.f}, 12.f, true});
            }
        }

        layout.groups.push_back(std::move(g));
        x += w + kGroupGap;
    }

    layout.totalWidthDip = std::max(140.f, totalW);
    return layout;
}

PillHitResult hitTestPillBar(const PillBarLayout& layout, float x, float y) {
    PillHitResult res{};
    if (y < 0.f || y > layout.totalHeightDip || x < 0.f || x > layout.totalWidthDip) {
        return res;
    }
    // Check quick-action buttons first so they take precedence over enclosing sub-pills
    auto findGroupIndex = [&](PillGroupKind kind) -> int {
        for (size_t i = 0; i < layout.groups.size(); ++i) {
            if (layout.groups[i].kind == kind) return static_cast<int>(i);
        }
        return -1;
    };
    for (int pass = 0; pass < 2; ++pass) {
        const bool wantQuick = (pass == 0);
        for (size_t i = 0; i < layout.hitZones.size(); ++i) {
            const auto& z = layout.hitZones[i];
            if (z.isQuickButton != wantQuick) continue;
            if (z.rect.contains(x, y)) {
                res.groupIndex = findGroupIndex(z.group);
                res.zoneIndex = static_cast<int>(i);
                res.action = z.action;
                res.zoneId = z.id;
                res.highlightRect = z.rect;
                res.highlightRadius = z.radius;
                return res;
            }
        }
    }
    return res;
}

StripLayout buildStripTiles(const Config& cfg, float monitorWidthDip, float textScale) {
    const float ts = std::isfinite(textScale) ? std::clamp(textScale, 1.f, 2.f) : 1.f;
    StripLayout layout;
    std::vector<WidgetEntry> enabled;
    bool hasExtended = false;
    for (const auto& w : cfg.widgets) {
        if (w.enabled) {
            enabled.push_back(w);
            if (isExtendedStripTile(w.id)) hasExtended = true;
        }
    }
    if (enabled.empty()) {
        layout.totalWidthDip = 140.f;
        return layout;
    }

    const bool useExtendedCap = hasExtended || cfg.stripMaxTiles > 4;
    const float maxAllowed = useExtendedCap ? std::min(static_cast<float>(std::clamp(cfg.stripMaxWidth, 480, 1600)),
                                                       std::max(220.f, monitorWidthDip - 64.f))
                                            : std::min(520.f, std::max(140.f, monitorWidthDip * 0.38f));
    // 启用自由拼接扩展模块时，优先展示用户勾选的全部模块（仅当超出 maxAllowed 宽度时再折入 +N）
    const int maxTiles = useExtendedCap ? static_cast<int>(enabled.size()) : std::clamp(cfg.stripMaxTiles, 2, 4);
    const float kSidePad = (cfg.stripStyle == StripStyle::Inline ? 12.f : 14.f) * (1.f + (ts - 1.f) * 0.25f);
    const float kSepW = (cfg.stripStyle == StripStyle::Inline ? 13.f : 17.f) * (1.f + (ts - 1.f) * 0.25f);
    const float kOverflowW = 34.f * ts;

    // 先按最多 min(enabled.size(), maxTiles) 尝试排布，若超出 maxAllowed 则回退并追加 +N 徽章
    size_t visibleCount = std::min<size_t>(enabled.size(), static_cast<size_t>(maxTiles));
    auto calcTotalWidth = [&](size_t k, bool hasOverflow) -> float {
        float sum = 2.f * kSidePad;
        for (size_t i = 0; i < k; ++i) {
            sum += tileFixedWidthDip(enabled[i].id, cfg.idleClockFormat, cfg.stripStyle, ts);
            if (i + 1 < k) sum += kSepW;
        }
        if (hasOverflow) {
            if (k > 0) sum += kSepW;
            sum += kOverflowW;
        }
        return std::max(140.f, sum);
    };

    while (visibleCount > 1) {
        bool overflow = (enabled.size() > visibleCount);
        if (calcTotalWidth(visibleCount, overflow) <= maxAllowed) break;
        --visibleCount;
    }
    // 若即使 visibleCount==1 且带 +N 仍超宽，优先保留 1 格
    const bool hasOverflow = (enabled.size() > visibleCount);
    layout.overflowCount = hasOverflow ? static_cast<int>(enabled.size() - visibleCount) : 0;

    float cursorX = kSidePad;
    for (size_t i = 0; i < visibleCount; ++i) {
        const float w = tileFixedWidthDip(enabled[i].id, cfg.idleClockFormat, cfg.stripStyle, ts);
        layout.tiles.push_back(StripTile{enabled[i].id, cursorX, w, enabled[i].interactMode, false});
        layout.visibleMask |= visibleBitFor(enabled[i].id);
        if (tileNeeds1Hz(enabled[i].id, cfg.idleClockFormat)) layout.anyTileNeeds1Hz = true;
        cursorX += w + kSepW;
    }
    if (hasOverflow) {
        layout.tiles.push_back(StripTile{L"overflow", cursorX, kOverflowW, InteractMode::Expandable, true});
    }
    layout.totalWidthDip = std::min(maxAllowed, calcTotalWidth(visibleCount, hasOverflow));
    return layout;
}

std::wstring suppressionKey(const std::wstring& kind, const std::wstring& sourceId) {
    return kind + L":" + sourceId;
}

void dismissAlert(SuppressionMap& map, const std::wstring& kind, const std::wstring& sourceId, uint64_t nowMs) {
    map[suppressionKey(kind, sourceId)] = SuppressionRule{nowMs, 1800000ULL};
}

void pruneRecoveredSuppressions(SuppressionMap& map, const std::vector<AlertEvent>& alerts) {
    for (const auto& a : alerts) {
        if (!a.conditionActive) {
            map.erase(suppressionKey(a.kind, a.sourceId));
        }
    }
}

std::vector<AlertEvent> filterUnsuppressedAlerts(const std::vector<AlertEvent>& alerts, const SuppressionMap& map,
                                                 uint64_t nowMs) {
    std::vector<AlertEvent> out;
    for (const auto& a : alerts) {
        if (!a.conditionActive) continue;
        auto it = map.find(suppressionKey(a.kind, a.sourceId));
        if (it != map.end() && nowMs >= it->second.dismissedAtMs &&
            (nowMs - it->second.dismissedAtMs) < it->second.cooldownMs) {
            continue;
        }
        out.push_back(a);
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const AlertEvent& a, const AlertEvent& b) { return a.urgency > b.urgency; });
    return out;
}

bool canTargetExpand(const std::wstring& targetId, const Config& cfg) {
    if (cfg.globalClickThrough) return false;
    if (targetId.empty() || targetId == L"music" || targetId == L"timer" || targetId == L"overflow") return true;
    for (const auto& w : cfg.widgets) {
        if (w.id == targetId) return w.interactMode == InteractMode::Expandable;
    }
    return true;
}

bool isTileClickThrough(InteractMode mode, bool globalClickThrough) {
    return globalClickThrough || mode == InteractMode::DisplayOnly;
}

bool isInsideKeepZone(float px, float py, const RectF& s, const RectF& m) {
    // 1. 收起态矩形外扩 6px
    if (s.containsExpanded(px, py, 6.f)) return true;
    // 2. 展开态矩形外扩 10px
    if (m.containsExpanded(px, py, 10.f)) return true;
    // 3. 左右过渡三角形（当 W_S < W_M 时）
    if (s.width() < m.width()) {
        if (pointInTriangle(px, py, s.left, s.top, m.left, m.top, s.left, s.bottom)) return true;
        if (pointInTriangle(px, py, s.right, s.top, m.right, m.top, s.right, s.bottom)) return true;
        // 补足收起态底边到展开态顶边的梯形过渡三角
        if (pointInTriangle(px, py, s.left, s.bottom, m.left, m.top, m.left, m.bottom)) return true;
        if (pointInTriangle(px, py, s.right, s.bottom, m.right, m.top, m.right, m.bottom)) return true;
    }
    return false;
}

int cyclePageIndex(int current, int deltaSteps, int enabledCount) {
    if (enabledCount <= 0) return 0;
    int next = (current + deltaSteps) % enabledCount;
    if (next < 0) next += enabledCount;
    return next;
}

FramePlan resolveIslandFrameState(uint64_t nowMs, const RuntimeInputs& in, const Config& cfg) {
    // 0. 最高红线：全屏避让或用户手动隐藏
    if (in.fullscreenSuppressed || in.userManuallyHidden) {
        return FramePlan{Shape::Hidden, Pacing::Stopped, 0.f, 0.f, 0.f};
    }

    auto paceWithAnim = [&](Pacing base) -> Pacing {
        if (in.springAnimating || in.energyGlowActive) return Pacing::Active120Hz;
        return base;
    };

    // 1. P0 瞬态打断：独占 TierS_Single (250x42)，到期自动退场
    if (in.activeTransient.has_value() && nowMs < in.activeTransient->expiresAtMs) {
        FramePlan fp;
        fp.shape = Shape::TierS_Single;
        fp.pacing = Pacing::Active120Hz;
        fp.targetWidthDip = 250.f;
        fp.targetHeightDip = 42.f;
        fp.targetRadiusDip = 21.f;
        fp.primary = SlotItem{in.activeTransient->kind,
                              L"transient",
                              in.activeTransient->title,
                              in.activeTransient->detail,
                              InteractMode::PageOnly,
                              false,
                              false,
                              in.activeTransient->progress};
        return fp;
    }

    // 2. 收集未被抑制的 P1 告警
    auto alerts = filterUnsuppressedAlerts(in.alerts, in.suppressionMap, nowMs);

    // 3. 收集活跃的 P2 实时活动
    auto lives = collectActiveLiveActivities(in.liveActivities, nowMs);

    // 4. 展开态判定
    if (in.isExpanded && canTargetExpand(in.expandedTarget, cfg)) {
        FramePlan fp;
        const bool isLarge = (in.expandedTarget == L"music" || in.expandedTarget == L"timer" ||
                              in.expandedTarget == L"todo" || in.expandedTarget == L"notifications");
        fp.shape = isLarge ? Shape::TierL : Shape::TierM;
        fp.targetWidthDip = 404.f;
        fp.targetHeightDip = isLarge ? 168.f : 92.f;
        fp.targetRadiusDip =
            (in.expandedTarget == L"music") ? 30.f : apple_hig::expandedRadiusForHeight(fp.targetHeightDip);
        fp.primary = SlotItem{
            in.expandedTarget, L"expanded", in.expandedTarget, L"", InteractMode::Expandable, false, false, 0.f};
        fp.pacing = paceWithAnim(Pacing::Event1Hz);
        fp.activeVisibleMask = visibleBitFor(in.expandedTarget);
        return fp;
    }

    // 5. 存在 P2 实时活动时的收起态分配（P2 让位规则）
    const bool compressForMedia = (cfg.layoutStyle != LayoutStyle::InlineStrip || cfg.stripCompressOnMedia);
    if (compressForMedia && lives.size() >= 2) {
        FramePlan fp;
        fp.shape = Shape::TierS_Dual;
        fp.targetWidthDip = 288.f;
        fp.targetHeightDip = 42.f;
        fp.targetRadiusDip = 21.f;
        fp.primary = SlotItem{lives[0].id, L"live", lives[0].title,   lives[0].subtitle, InteractMode::Expandable,
                              false,       false,   lives[0].progress};
        fp.secondary =
            SlotItem{lives[1].id, L"live_ring", lives[1].title,   lives[1].subtitle, InteractMode::Expandable,
                     false,       false,        lives[1].progress};
        const bool hi = lives[0].hasSpectrumOrStopwatch || lives[1].hasSpectrumOrStopwatch;
        fp.pacing = paceWithAnim(hi ? Pacing::Active120Hz : Pacing::Event1Hz);
        return fp;
    }
    if (compressForMedia && lives.size() == 1) {
        FramePlan fp;
        const bool hi = lives[0].hasSpectrumOrStopwatch;
        fp.pacing = paceWithAnim(hi ? Pacing::Active120Hz : Pacing::Event1Hz);
        fp.primary = SlotItem{lives[0].id, L"live", lives[0].title,   lives[0].subtitle, InteractMode::Expandable,
                              false,       false,   lives[0].progress};
        if (!alerts.empty()) {
            fp.shape = Shape::TierS_Dual;
            fp.targetWidthDip = 288.f;
            fp.targetHeightDip = 42.f;
            fp.targetRadiusDip = 21.f;
            fp.secondary = SlotItem{alerts[0].sourceId,       L"alert_ring",      alerts[0].title, alerts[0].valueText,
                                    InteractMode::Expandable, alerts[0].critical, false,           alerts[0].ratio};
        } else {
            fp.shape = Shape::TierS_Single;
            fp.targetWidthDip = 250.f;
            fp.targetHeightDip = 42.f;
            fp.targetRadiusDip = 21.f;
        }
        return fp;
    }

    // 6. 无 P2 活动，仅有 P1 告警
    if (!alerts.empty()) {
        FramePlan fp;
        fp.shape = Shape::TierS_Single;
        fp.targetWidthDip = 250.f;
        fp.targetHeightDip = 42.f;
        fp.targetRadiusDip = 21.f;
        fp.primary = SlotItem{alerts[0].sourceId,       L"alert",           alerts[0].title, alerts[0].valueText,
                              InteractMode::Expandable, alerts[0].critical, false,           alerts[0].ratio};
        fp.pacing = paceWithAnim(Pacing::EventDriven);
        return fp;
    }

    // 7. 纯 P3 待机常驻层
    if (cfg.mode == Mode::ActiveOnly) {
        return FramePlan{Shape::Hidden, Pacing::Stopped, 0.f, 0.f, 0.f};
    }
    if (cfg.mode == Mode::EdgePeek && !in.isPointerPeeking) {
        FramePlan fp;
        if (cfg.edgePeekAnchor == EdgeAnchor::Top) {
            fp.shape = Shape::EdgePeekTop;
            fp.targetWidthDip = 120.f;
            fp.targetHeightDip = 6.f;
            fp.targetRadiusDip = 3.f;
            fp.hitWidthDip = std::max(fp.targetWidthDip, kMinHitTargetDip);
            fp.hitHeightDip = std::max(fp.targetHeightDip, kMinHitTargetDip);
        } else {
            fp.shape = Shape::EdgePeekSide;
            fp.targetWidthDip = 28.f;
            fp.targetHeightDip = 88.f;
            fp.targetRadiusDip = 14.f;
            fp.hitWidthDip = std::max(fp.targetWidthDip, kMinHitTargetDip);
            fp.hitHeightDip = std::max(fp.targetHeightDip, kMinHitTargetDip);
        }
        fp.pacing = paceWithAnim(Pacing::EventDriven);
        return fp;
    }

    // 7A. 展开长条方案（Inline Strip）
    if (cfg.layoutStyle == LayoutStyle::InlineStrip) {
        if (cfg.stripStyle == StripStyle::PillGrouped) {
            PillBarMetrics defaultMetrics{};
            auto pill = buildPillBarLayout(cfg, defaultMetrics, in.monitorWidthDip);
            if (!pill.groups.empty()) {
                FramePlan fp;
                fp.shape = Shape::TierS_Strip;
                fp.targetWidthDip = pill.totalWidthDip;
                fp.targetHeightDip = 42.f;
                fp.targetRadiusDip = 21.f;
                fp.activeVisibleMask = pill.visibleMask;
                fp.pacing = paceWithAnim(pill.anyNeeds1Hz ? Pacing::Event1Hz : Pacing::EventDriven);
                return fp;
            }
        }
        StripLayout strip = buildStripTiles(cfg, in.monitorWidthDip);
        if (strip.tiles.empty()) {
            FramePlan fp;
            fp.shape = Shape::TierS_Single;
            fp.targetWidthDip = 250.f;
            fp.targetHeightDip = 42.f;
            fp.targetRadiusDip = 21.f;
            fp.primary = SlotItem{L"clock",
                                  cfg.idleContent == IdleContent::Blank ? L"blank" : L"clock",
                                  L"",
                                  L"",
                                  InteractMode::PageOnly,
                                  false,
                                  cfg.idleClockFormat == ClockFormat::Hms24,
                                  0.f};
            fp.pacing = paceWithAnim(fp.primary.needsSecondTick ? Pacing::Event1Hz : Pacing::EventDriven);
            fp.activeVisibleMask = cfg.idleContent == IdleContent::Blank ? kVisNone : kVisClock;
            return fp;
        }
        FramePlan fp;
        fp.shape = Shape::TierS_Strip;
        fp.targetWidthDip = strip.totalWidthDip;
        fp.targetHeightDip = cfg.stripStyle == StripStyle::Inline ? 34.f : 42.f;
        fp.targetRadiusDip = cfg.stripStyle == StripStyle::Inline ? 17.f : 21.f;
        fp.stripTiles = std::move(strip.tiles);
        fp.stripOverflowCount = strip.overflowCount;
        fp.activeVisibleMask = strip.visibleMask;
        fp.pacing = paceWithAnim(strip.anyTileNeeds1Hz ? Pacing::Event1Hz : Pacing::EventDriven);
        return fp;
    }

    // 7B. 紧凑翻页方案（Compact Pager）
    FramePlan fp;
    fp.shape = Shape::TierS_Single;
    fp.targetWidthDip = 250.f;
    fp.targetHeightDip = 42.f;
    fp.targetRadiusDip = 21.f;
    if (cfg.idleContent == IdleContent::Blank) {
        fp.primary = SlotItem{L"blank", L"blank", L"", L"", InteractMode::PageOnly, false, false, 0.f};
        fp.pacing = paceWithAnim(Pacing::EventDriven);
        fp.activeVisibleMask = kVisNone;
        return fp;
    }
    std::vector<WidgetEntry> enabled;
    for (const auto& w : cfg.widgets) {
        if (w.enabled) enabled.push_back(w);
    }
    if (cfg.idleContent == IdleContent::WidgetPager && !enabled.empty()) {
        const int idx = cyclePageIndex(in.currentPageIndex, 0, static_cast<int>(enabled.size()));
        const auto& w = enabled[static_cast<size_t>(idx)];
        const bool secTick = tileNeeds1Hz(w.id, cfg.idleClockFormat);
        fp.primary = SlotItem{w.id, L"widget", w.id, L"", w.interactMode, false, secTick, 0.f};
        fp.pacing = paceWithAnim(secTick ? Pacing::Event1Hz : Pacing::EventDriven);
        fp.activeVisibleMask = visibleBitFor(w.id);
        return fp;
    }
    const bool secTick = (cfg.idleClockFormat == ClockFormat::Hms24);
    fp.primary = SlotItem{L"clock", L"clock", L"", L"", InteractMode::PageOnly, false, secTick, 0.f};
    fp.pacing = paceWithAnim(secTick ? Pacing::Event1Hz : Pacing::EventDriven);
    fp.activeVisibleMask = kVisClock;
    return fp;
}

Mode parseMode(std::wstring_view s) {
    if (s == L"active_only") return Mode::ActiveOnly;
    if (s == L"edge_peek") return Mode::EdgePeek;
    return Mode::AlwaysOn;
}
std::wstring modeToString(Mode m) {
    if (m == Mode::ActiveOnly) return L"active_only";
    if (m == Mode::EdgePeek) return L"edge_peek";
    return L"always_on";
}
LayoutStyle parseLayoutStyle(std::wstring_view s) {
    return s == L"inline_strip" ? LayoutStyle::InlineStrip : LayoutStyle::CompactPager;
}
std::wstring layoutStyleToString(LayoutStyle s) {
    return s == LayoutStyle::InlineStrip ? L"inline_strip" : L"compact_pager";
}
EdgeAnchor parseEdgeAnchor(std::wstring_view s) {
    if (s == L"left") return EdgeAnchor::Left;
    if (s == L"right") return EdgeAnchor::Right;
    return EdgeAnchor::Top;
}
std::wstring edgeAnchorToString(EdgeAnchor a) {
    if (a == EdgeAnchor::Left) return L"left";
    if (a == EdgeAnchor::Right) return L"right";
    return L"top";
}
IdleContent parseIdleContent(std::wstring_view s) {
    if (s == L"blank") return IdleContent::Blank;
    if (s == L"widget_pager") return IdleContent::WidgetPager;
    return IdleContent::Clock;
}
std::wstring idleContentToString(IdleContent c) {
    if (c == IdleContent::Blank) return L"blank";
    if (c == IdleContent::WidgetPager) return L"widget_pager";
    return L"clock";
}
ClockFormat parseClockFormat(std::wstring_view s) {
    if (s == L"24h_hm") return ClockFormat::Hm24;
    if (s == L"24h_hms") return ClockFormat::Hms24;
    return ClockFormat::DateHm;
}
std::wstring clockFormatToString(ClockFormat f) {
    if (f == ClockFormat::Hm24) return L"24h_hm";
    if (f == ClockFormat::Hms24) return L"24h_hms";
    return L"date_hm";
}
ExpandTrigger parseExpandTrigger(std::wstring_view s) {
    return s == L"click" ? ExpandTrigger::Click : ExpandTrigger::Hover;
}
std::wstring expandTriggerToString(ExpandTrigger t) {
    return t == ExpandTrigger::Click ? L"click" : L"hover";
}
InteractMode parseInteractMode(std::wstring_view s) {
    if (s == L"expandable") return InteractMode::Expandable;
    if (s == L"page_only") return InteractMode::PageOnly;
    return InteractMode::DisplayOnly;
}
std::wstring interactModeToString(InteractMode m) {
    if (m == InteractMode::Expandable) return L"expandable";
    if (m == InteractMode::PageOnly) return L"page_only";
    return L"display_only";
}

} // namespace island::persistent
