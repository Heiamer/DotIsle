#pragma once
#include "renderer.h"
#include <algorithm>
#include <cmath>

namespace island::workbench_ui {

enum class Glyph {
    home,
    close,
    pin,
    check,
    focus,
    note,
    previous,
    play,
    pause,
    next,
    calendar,
    todos,
    quick,
    spark,
    refresh,
    shuffle,
    volume,
    plus,
    stopwatch
};

inline bool active(const Frame &frame) noexcept {
    return frame.workbenchOpen && frame.activity && frame.activity->enabled && frame.activity->workbench &&
           !frame.layoutPreview && !frame.bottom && !frame.hiddenStrip && !frame.sideHiddenStrip;
}

inline bool musicAvailable(const Playback *live) noexcept {
    return live && live->ready && !live->failed && !live->key.empty();
}

inline float musicProgress(const Playback *live) noexcept {
    if (!musicAvailable(live) || !live->canSeek || !std::isfinite(live->duration) || live->duration <= 0. ||
        !std::isfinite(live->position))
        return 0.f;
    return static_cast<float>(std::clamp(live->position / live->duration, 0., 1.));
}

inline float musicProgress(const Frame &frame) noexcept {
    if (frame.pressed == Control::seek && std::isfinite(frame.progress) && frame.progress >= 0.f &&
        frame.progress <= 1.f)
        return frame.progress;
    return musicProgress(frame.live.get());
}

inline bool hasDraft(std::wstring_view draft) noexcept {
    return draft.find_first_not_of(L" \t\r\n　") != std::wstring_view::npos;
}
inline std::wstring playbackClock(double seconds) {
    const int value = static_cast<int>(std::clamp(std::isfinite(seconds) ? seconds : 0., 0., 359999.));
    const int remainder = value % 60;
    return std::to_wstring(value / 60) + L":" + (remainder < 10 ? L"0" : L"") + std::to_wstring(remainder);
}

// 轻量线性图标，两条渲染路径共享轮廓，大小由布局矩形推导。
template <class Painter> void glyph(Painter &p, Glyph kind, Box b, unsigned rgb, float alpha = 1.f) {
    const float s = std::min(b.width, b.height) * .58f;
    const float x = b.left + (b.width - s) * .5f, y = b.top + (b.height - s) * .5f;
    const auto line = [&](float x1, float y1, float x2, float y2) {
        p.line(x + s * x1, y + s * y1, x + s * x2, y + s * y2, rgb, alpha, 1.6f);
    };
    switch (kind) {
    case Glyph::home:
        line(.12f, .45f, .5f, .12f);
        line(.5f, .12f, .88f, .45f);
        line(.24f, .38f, .24f, .86f);
        line(.76f, .38f, .76f, .86f);
        line(.24f, .86f, .76f, .86f);
        line(.43f, .86f, .43f, .6f);
        line(.43f, .6f, .6f, .6f);
        line(.6f, .6f, .6f, .86f);
        break;
    case Glyph::close:
        line(.25f, .25f, .75f, .75f);
        line(.75f, .25f, .25f, .75f);
        break;
    case Glyph::pin:
        line(.3f, .2f, .7f, .2f);
        line(.35f, .2f, .35f, .55f);
        line(.65f, .2f, .65f, .55f);
        line(.25f, .55f, .75f, .55f);
        line(.5f, .55f, .5f, .9f);
        break;
    case Glyph::check:
        p.circle(x + s * .5f, y + s * .5f, s * .34f, rgb, alpha, 1.4f);
        break;
    case Glyph::focus:
        p.circle(x + s * .5f, y + s * .5f, s * .36f, rgb, alpha, 1.6f);
        line(.43f, .32f, .66f, .5f);
        line(.66f, .5f, .43f, .68f);
        line(.43f, .68f, .43f, .32f);
        break;
    case Glyph::note:
        line(.4f, .7f, .4f, .2f);
        line(.4f, .2f, .8f, .1f);
        line(.8f, .1f, .8f, .6f);
        p.round({x + s * .15f, y + s * .65f, s * .25f, s * .16f}, 3.f, rgb, alpha);
        p.round({x + s * .55f, y + s * .55f, s * .25f, s * .16f}, 3.f, rgb, alpha);
        break;
    case Glyph::previous:
        p.triangle(x + s * .05f, y + s * .5f, x + s * .47f, y + s * .18f, x + s * .47f, y + s * .82f, rgb,
                   alpha);
        p.triangle(x + s * .47f, y + s * .5f, x + s * .89f, y + s * .18f, x + s * .89f, y + s * .82f, rgb,
                   alpha);
        break;
    case Glyph::next:
        p.triangle(x + s * .11f, y + s * .18f, x + s * .53f, y + s * .5f, x + s * .11f, y + s * .82f, rgb,
                   alpha);
        p.triangle(x + s * .53f, y + s * .18f, x + s * .95f, y + s * .5f, x + s * .53f, y + s * .82f, rgb,
                   alpha);
        break;
    case Glyph::play:
        p.triangle(x + s * .25f, y + s * .08f, x + s * .85f, y + s * .5f, x + s * .25f, y + s * .92f, rgb,
                   alpha);
        break;
    case Glyph::pause:
        p.round({x + s * .18f, y + s * .12f, s * .22f, s * .76f}, 1.f, rgb, alpha);
        p.round({x + s * .6f, y + s * .12f, s * .22f, s * .76f}, 1.f, rgb, alpha);
        break;
    case Glyph::calendar:
        line(.2f, .25f, .8f, .25f);
        line(.2f, .25f, .2f, .8f);
        line(.8f, .25f, .8f, .8f);
        line(.2f, .8f, .8f, .8f);
        line(.35f, .12f, .35f, .32f);
        line(.65f, .12f, .65f, .32f);
        line(.2f, .43f, .8f, .43f);
        break;
    case Glyph::todos:
        line(.2f, .25f, .3f, .35f);
        line(.3f, .35f, .43f, .15f);
        line(.55f, .25f, .85f, .25f);
        line(.2f, .6f, .3f, .7f);
        line(.3f, .7f, .43f, .5f);
        line(.55f, .6f, .85f, .6f);
        break;
    case Glyph::quick:
        line(.2f, .8f, .27f, .6f);
        line(.27f, .6f, .75f, .15f);
        line(.75f, .15f, .9f, .3f);
        line(.9f, .3f, .42f, .75f);
        line(.42f, .75f, .2f, .8f);
        line(.55f, .82f, .88f, .82f);
        break;
    case Glyph::spark:
        p.triangle(x + s * .46f, y + s * .10f, x + s * .56f, y + s * .44f, x + s * .36f, y + s * .44f, rgb, alpha);
        p.triangle(x + s * .46f, y + s * .90f, x + s * .56f, y + s * .56f, x + s * .36f, y + s * .56f, rgb, alpha);
        p.triangle(x + s * .08f, y + s * .50f, x + s * .38f, y + s * .40f, x + s * .38f, y + s * .60f, rgb, alpha);
        p.triangle(x + s * .84f, y + s * .50f, x + s * .54f, y + s * .40f, x + s * .54f, y + s * .60f, rgb, alpha);
        p.round({x + s * .74f, y + s * .14f, s * .18f, s * .18f}, s * .09f, rgb, alpha * .9f);
        break;
    case Glyph::refresh:
        p.arc(x + s * .5f, y + s * .5f, s * .34f, -.4f, 4.7f, rgb, alpha, 1.6f);
        line(.66f, .16f, .84f, .32f);
        line(.84f, .32f, .64f, .38f);
        break;
    case Glyph::shuffle:
        line(.1f, .25f, .28f, .25f);
        line(.28f, .25f, .68f, .75f);
        line(.68f, .75f, .9f, .75f);
        line(.1f, .75f, .28f, .75f);
        line(.28f, .75f, .68f, .25f);
        line(.68f, .25f, .9f, .25f);
        line(.76f, .13f, .9f, .25f);
        line(.9f, .25f, .76f, .37f);
        break;
    case Glyph::volume:
        line(.16f, .4f, .35f, .4f);
        line(.35f, .4f, .56f, .23f);
        line(.56f, .23f, .56f, .77f);
        line(.56f, .77f, .35f, .6f);
        line(.35f, .6f, .16f, .6f);
        line(.16f, .6f, .16f, .4f);
        p.arc(x + s * .55f, y + s * .5f, s * .28f, -.7f, .7f, rgb, alpha, 1.5f);
        p.arc(x + s * .55f, y + s * .5f, s * .45f, -.7f, .7f, rgb, alpha, 1.5f);
        break;
    case Glyph::stopwatch:
        p.circle(x + s * .5f, y + s * .56f, s * .34f, rgb, alpha, 1.5f);
        line(.4f, .06f, .6f, .06f);
        line(.5f, .06f, .5f, .2f);
        line(.77f, .2f, .86f, .29f);
        line(.5f, .56f, .5f, .35f);
        break;
    case Glyph::plus:
        line(.5f, .2f, .5f, .8f);
        line(.2f, .5f, .8f, .5f);
        break;
    }
}

inline std::wstring shortenQuotaLabel(std::wstring_view raw) {
    std::wstring out(raw);
    const auto replaceAll = [&](std::wstring_view from, std::wstring_view to) {
        size_t pos = 0;
        while ((pos = out.find(from, pos)) != std::wstring::npos) {
            out.replace(pos, from.size(), to);
            pos += to.size();
        }
    };
    replaceAll(L"Gemini Models", L"Gemini");
    replaceAll(L"Claude and GPT models", L"Claude & GPT");
    replaceAll(L" · 5 小时", L" · 5小时");
    return out;
}

template <class Painter> void paintDock(const Frame &frame, Painter &p) {
    using L = WorkbenchLayout;
    const auto &view = frame.workbenchView;
    const auto page = view.page;
    const unsigned navInk = frame.highContrast ? frame.hcWindowText : 0xf4f5f7u;
    const unsigned mint = frame.highContrast ? frame.hcHighlight : 0xa9e6cdu;
    const auto dock = L::dock(page);
    p.round(dock, 13.f, frame.highContrast ? frame.hcWindowBg : 0x111215u, 1.f);
    p.strokeRound(dock, 13.f, navInk, frame.highContrast ? .85f : .14f, 1.f);
    const auto selected = L::navigationSelection(page, frame.workbenchPreviousPage, frame.workbenchPageMix);
    p.round(selected, 14.f, navInk, .23f);
    constexpr Glyph icons[]{Glyph::home,      Glyph::note,  Glyph::calendar,
                            Glyph::stopwatch, Glyph::todos, Glyph::spark};
    constexpr std::wstring_view names[]{L"首页", L"音乐", L"日程", L"专注", L"待办", L"额度"};
    for (unsigned i = 0; i < 6u; ++i) {
        const auto slot = L::navigationSlot(i, page, frame.workbenchPreviousPage, frame.workbenchPageMix);
        const float fraction = std::clamp((slot.width - 27.f) / 22.f, 0.f, 1.f);
        const float center = slot.left + slot.width * .5f;
        glyph(p, icons[i], {center - 12.f - 9.f * fraction, slot.top + 1.f, 24.f, 24.f}, navInk);
        if (fraction > .02f)
            p.text({center - 1.f, slot.top, 26.f, slot.height}, names[i], 9.f, 600, navInk, fraction, false);
    }
    const auto pinBox = L::pinFor(page), closeBox = L::closeFor(page);
    glyph(p, Glyph::pin, pinBox, frame.workbenchPinned ? mint : navInk, !frame.workbenchPending ? 1.f : .36f);
    glyph(p, Glyph::close, closeBox, navInk, !frame.workbenchPending ? 1.f : .36f);
}

template <class Painter> void paint(const Frame &frame, Painter &p) {
    using L = WorkbenchLayout;
    const auto &s = *frame.activity->workbench;
    const auto &view = frame.workbenchView;
    const auto *live = frame.live.get();
    const unsigned pri = frame.highContrast ? frame.hcWindowText : 0xf4f5f7u;
    const unsigned sec = frame.highContrast ? frame.hcWindowText : 0xaeb3bdu;
    const unsigned mut = frame.highContrast ? frame.hcWindowText : 0x7d8390u;
    const unsigned orange = frame.highContrast ? frame.hcHighlight : 0xffa43bu;
    const unsigned blue = frame.highContrast ? frame.hcHighlight : 0x73a9ffu;
    const unsigned coral = frame.highContrast ? frame.hcHighlight : 0xff453au;
    const unsigned green = frame.highContrast ? frame.hcHighlight : 0x34c759u;
    const unsigned purple = frame.highContrast ? frame.hcHighlight : 0xc084fcu;
    const unsigned mint = frame.highContrast ? frame.hcHighlight : 0xa9e6cdu;
    const unsigned cpuInk = frame.highContrast ? frame.hcWindowText : 0x93debbu;
    const unsigned memoryInk = frame.highContrast ? frame.hcWindowText : 0xe9d48bu;
    const unsigned cpuGraph = frame.highContrast ? frame.hcHighlight : cpuInk;
    const unsigned memoryGraph = frame.highContrast ? frame.hcHighlight : memoryInk;
    const auto text = [&](Box b, std::wstring_view value, float size = 12.f, unsigned rgb = 0u,
                          bool center = false, bool trailing = false) {
        p.text(b, value, size, size >= 15.f ? 600 : 500, rgb ? rgb : sec, 1.f, center, trailing);
    };
    const auto icon = [&](Box b, Glyph g, unsigned rgb = 0u, bool enabled = true, bool fill = false) {
        const auto alpha = enabled && !frame.workbenchPending ? 1.f : .36f;
        if (fill)
            p.round(b, std::min(b.width, b.height) * .5f, rgb ? rgb : pri, .13f * alpha);
        glyph(p, g, b, rgb ? rgb : pri, alpha);
    };
    const auto drawMutedSlash = [&](Box b, unsigned rgb, float alpha = 1.f) {
        p.line(b.left + b.width * .24f, b.top + b.height * .24f, b.left + b.width * .76f,
               b.top + b.height * .76f, rgb, alpha, 1.6f);
    };
    const auto rail = [&](Box b, float value, unsigned rgb, float thickness = 3.6f) {
        const Box line{b.left, b.top + b.height * .5f - thickness * .5f, b.width, thickness};
        p.round(line, thickness * .5f, pri, .18f);
        const float clamped = std::isfinite(value) ? std::clamp(value, 0.f, 1.f) : 0.f;
        if (clamped > 0.f)
            p.round({line.left, line.top, std::max(thickness, line.width * clamped), line.height},
                    thickness * .5f, rgb, 1.f);
    };
    const auto timerGlyph = s.timerRunning ? Glyph::pause : Glyph::play;
    const std::wstring idleTimer = std::to_wstring(view.rest ? view.restMinutes : view.focusMinutes) + L":00";
    const auto timerValue = s.timerId.empty()      ? std::wstring_view(idleTimer)
                            : s.timerValue.empty() ? std::wstring_view(L"—")
                                                   : std::wstring_view(s.timerValue);
    const auto timerStatus = s.timerId.empty()             ? L"待开始"
                             : s.timerAction == L"next"    ? L"等待下一轮"
                             : s.timerAction == L"restart" ? L"已完成"
                             : s.timerRunning              ? L"进行中"
                                                           : L"已暂停";
    const auto homeTodos = [&](Box pane) {
        text(L::paneHeader(pane), L"待办", 12.f, blue);
        if (!s.todosEnabled || s.todos.empty()) {
            text(L::homeAuxTitle(pane), s.todosEnabled ? L"暂无待办" : L"待办未开启", 12.f);
            return;
        }
        for (unsigned row = 0; row < L::visibleRows && row < s.todos.size(); ++row) {
            icon(L::homeTodoComplete(row, pane), Glyph::check, sec, !s.todos[row].id.empty());
            text(L::homeTodoTitle(row, pane), s.todos[row].title, 12.f, pri);
        }
    };
    const auto page = view.page;
    auto resolvedView = view;
    resolvedView.lead = L::lead(view, live);
    const auto timerAction = s.timerAction == L"next"      ? L"下一轮"
                             : s.timerAction == L"restart" ? L"重新开始"
                             : s.timerRunning              ? L"暂停"
                                                           : L"继续";
    if (page == WorkbenchPage::home) {
        const auto lead = L::lead(view, live);
        if (lead == WorkbenchLead::todos)
            homeTodos(L::leadPane());
        else {
            const float shift = L::playerShift(resolvedView);
            p.artwork(L::shifted(L::homeCover(), shift), 8.f, live ? live->artwork : nullptr);
            p.text(L::shifted(L::homeMusicTitle(), shift),
                   musicAvailable(live) ? std::wstring_view(live->title) : L"空闲", 11.5f, 600, pri, 1.f, false);
            text(L::shifted(L::homeMusicArtist(), shift),
                 musicAvailable(live) ? std::wstring_view(live->artist) : L"音乐", 9.5f, sec);
            if (musicAvailable(live)) {
                icon(L::shifted(L::homeMusicButton(1), shift), Glyph::previous);
                icon(L::shifted(L::homeMusicButton(2), shift), live->playing ? Glyph::pause : Glyph::play);
                icon(L::shifted(L::homeMusicButton(3), shift), Glyph::next);
                const bool validDur = std::isfinite(live->duration) && live->duration > 0.;
                const double posSec = std::isfinite(live->position) ? std::max(0., live->position) : 0.;
                const double remSec = validDur ? std::max(0., live->duration - posSec) : 0.;
                text({22.f + shift, 84.f, 28.f, 14.f}, validDur ? playbackClock(posSec) : L"—", 8.f, sec);
                rail(L::shifted(L::homeSeek(), shift),
                     live->canSeek && validDur
                         ? musicProgress(frame)
                         : (validDur ? static_cast<float>(std::clamp(posSec / live->duration, 0., 1.)) : 0.f),
                     pri, 3.6f);
                text({144.f + shift, 84.f, 30.f, 14.f},
                     validDur ? std::wstring_view(L"-" + playbackClock(remSec)) : L"—", 8.f, sec, false, true);
            }
        }
        p.round(view.rest ? L::restMode() : L::focusMode(), 8.f, orange, .13f);
        text(L::focusMode(), L"专注", 10.f, view.rest ? sec : orange, true);
        text(L::restMode(), L"休息", 10.f, view.rest ? orange : sec, true);
        const int minutes = view.rest ? view.restMinutes : view.focusMinutes;
        text(L::homeTimerValue(view),
             s.timerId.empty() ? std::wstring_view(std::to_wstring(minutes) + L":00") : timerValue,
             timerValue.size() > 5u ? 16.f : 22.f, orange, true);
        const auto ruler = L::duration();
        for (int offset = -10; offset <= 10; ++offset) {
            const float x = ruler.left + ruler.width * (static_cast<float>(offset + 10) / 20.f);
            const int minute = minutes + offset;
            const bool major = minute % 5 == 0;
            p.line(x, ruler.top + 10.f, x, ruler.top + (major ? 24.f : 19.f), orange, major ? .7f : .35f, 1.f);
            if (major && minute > 0 && minute <= (view.rest ? 30 : 60))
                text({x - 10.f, ruler.top - 1.f, 20.f, 10.f}, std::to_wstring(minute), 8.f, sec, true);
        }
        p.line(ruler.left + ruler.width * .5f, ruler.top + 10.f, ruler.left + ruler.width * .5f,
               ruler.top + 29.f, orange, 1.f, 1.5f);
        p.triangle(ruler.left + ruler.width * .5f - 3.f, ruler.top + 33.f, ruler.left + ruler.width * .5f + 3.f,
                   ruler.top + 33.f, ruler.left + ruler.width * .5f, ruler.top + 29.f, orange, 1.f);
        p.round(L::timerControl(view), 8.f, orange, .12f);
        text(L::timerControl(view), s.timerId.empty() ? L"开始" : timerAction, 11.f, orange, true);
        icon(L::homeMuteButton(), Glyph::volume, orange, true, true);
        icon(L::homeFocusPage(), Glyph::stopwatch, sec, true, true);
        for (unsigned row = 0; row < 3u; ++row) {
            const auto b = L::audioRow(row, view);
            if (row >= s.audioRows.size()) {
                if (row == 0)
                    text(b, L"音量暂无读数", 10.f, sec);
                else if (row == 1 && s.audioRows.size() == 1u) {
                    p.round(b, 11.f, pri, .05f);
                    text({b.left + 8.f, b.top, b.width - 16.f, b.height}, L"暂无活动音频应用", 8.5f, sec, true);
                }
                continue;
            }
            const auto &audio = s.audioRows[row];
            p.round(b, 11.f, pri, .09f);
            if (audio.level >= 0)
                p.round({b.left, b.top, b.width * static_cast<float>(std::clamp(audio.level, 0, 100)) / 100.f,
                         b.height},
                        11.f, pri, .12f);
            glyph(p, Glyph::volume, {b.left + 3.f, b.top + 3.f, 16.f, 16.f}, audio.muted ? sec : pri);
            text({b.left + 22.f, b.top, b.width - 49.f, b.height}, audio.name, 9.f, pri);
            text({b.left + b.width - 28.f, b.top, 24.f, b.height},
                 audio.level < 0 ? L"—" : std::wstring_view(std::to_wstring(audio.level) + L"%"), 9.f, sec,
                 true);
        }
        const auto cpu = L::cpuBox(view), mem = L::memoryBox(view);
        p.round(cpu, 8.f, frame.highContrast ? frame.hcWindowBg : 0x0b1110u, 1.f);
        p.round(mem, 8.f, frame.highContrast ? frame.hcWindowBg : 0x11110cu, 1.f);
        const auto cpuIcon = L::systemIcon(cpu), memIcon = L::systemIcon(mem);
        const auto outline = [&](Box b, unsigned color) {
            p.line(b.left, b.top, b.left + b.width, b.top, color, 1.f, 1.f);
            p.line(b.left + b.width, b.top, b.left + b.width, b.top + b.height, color, 1.f, 1.f);
            p.line(b.left + b.width, b.top + b.height, b.left, b.top + b.height, color, 1.f, 1.f);
            p.line(b.left, b.top + b.height, b.left, b.top, color, 1.f, 1.f);
        };
        outline(cpuIcon, cpuGraph);
        outline(memIcon, memoryGraph);
        for (unsigned i = 0; i < 3u; ++i) {
            const float x = cpuIcon.left + 2.f + 2.5f * static_cast<float>(i);
            p.line(x, cpuIcon.top - 2.f, x, cpuIcon.top, cpuGraph, 1.f, 1.f);
            p.line(x, cpuIcon.top + cpuIcon.height, x, cpuIcon.top + cpuIcon.height + 2.f, cpuGraph, 1.f, 1.f);
        }
        p.line(memIcon.left + 2.f, memIcon.top + 3.f, memIcon.left + 7.f, memIcon.top + 3.f, memoryGraph, 1.f,
               1.f);
        text(L::systemValue(cpu),
             s.cpuPercent < 0 ? L"CPU —" : std::wstring_view(std::to_wstring(s.cpuPercent) + L"%"), 10.f,
             cpuInk, true);
        text(L::systemValue(mem),
             s.memPercent < 0 ? L"内存 —" : std::wstring_view(std::to_wstring(s.memPercent) + L"%"), 10.f,
             memoryInk, true);
        const auto drawSparkline = [&](Box card, const std::vector<int> &history, int currentPct,
                                       unsigned lineColor) {
            const float x0 = card.left + 6.f;
            const float plotW = card.width - 12.f;
            const float yBottom = card.top + card.height - 9.f;
            const float plotH = 44.f;
            // 两条克制水平参考线（50% 与底线），让 CPU/内存折线走势层次分明
            p.line(x0, yBottom - plotH * .5f, x0 + plotW, yBottom - plotH * .5f, pri, .08f, .75f);
            p.line(x0, yBottom, x0 + plotW, yBottom, pri, .10f, .75f);
            if (history.size() > 1u) {
                float lastX = x0, lastY = yBottom;
                for (size_t i = 1; i < history.size(); ++i) {
                    const float x1 = x0 + plotW * static_cast<float>(i - 1u) / static_cast<float>(history.size() - 1u);
                    const float x2 = x0 + plotW * static_cast<float>(i) / static_cast<float>(history.size() - 1u);
                    const float y1 = yBottom - plotH * static_cast<float>(std::clamp(history[i - 1u], 0, 100)) / 100.f;
                    const float y2 = yBottom - plotH * static_cast<float>(std::clamp(history[i], 0, 100)) / 100.f;
                    p.line(x1, y1, x2, y2, lineColor, 1.f, 1.45f);
                    lastX = x2;
                    lastY = y2;
                }
                p.round({lastX - 2.2f, lastY - 2.2f, 4.4f, 4.4f}, 2.2f, lineColor, 1.f);
            } else if (currentPct >= 0 || !history.empty()) {
                const int pct = !history.empty() ? history.back() : currentPct;
                const float y = yBottom - plotH * static_cast<float>(std::clamp(pct, 0, 100)) / 100.f;
                p.line(x0, y, x0 + plotW, y, lineColor, .85f, 1.45f);
                p.round({x0 + plotW - 2.2f, y - 2.2f, 4.4f, 4.4f}, 2.2f, lineColor, 1.f);
            }
        };
        drawSparkline(cpu, s.cpuHistory, s.cpuPercent, cpuGraph);
        drawSparkline(mem, s.memHistory, s.memPercent, memoryGraph);
        const auto separator = L::audioSystemDivider(view);
        p.round(separator, .5f, pri, .14f);
        std::wstring month = s.dateLabel;
        const auto year = month.find(L'年');
        if (year != std::wstring::npos)
            month = month.substr(year + 1u);
        const auto monthEnd = month.find(L'月');
        if (monthEnd != std::wstring::npos)
            month = month.substr(0, monthEnd + 1u);
        text(L::homeMonth(resolvedView), month, 13.f, pri);
        constexpr std::wstring_view weeks[]{L"一", L"二", L"三", L"四", L"五", L"六", L"日"};
        const bool valid = s.dayOfMonth > 0 && s.daysInMonth > 0 && s.firstWeekday >= 0 && s.firstWeekday < 7;
        const int weekday = valid ? (s.firstWeekday + s.dayOfMonth - 1) % 7 : 0;
        for (unsigned i = 0; i < 7u; ++i) {
            text(L::homeWeekday(i, resolvedView), weeks[i], 8.f, sec, true);
            if (!valid)
                continue;
            const int day = s.dayOfMonth - weekday + static_cast<int>(i);
            const int value = day < 1               ? s.daysInPreviousMonth + day
                              : day > s.daysInMonth ? day - s.daysInMonth
                                                    : day;
            if (value < 1)
                continue;
            const Box cell = L::homeDay(i, resolvedView);
            if (day == s.dayOfMonth)
                p.round(cell, 7.f, pri, .17f);
            text(cell, std::to_wstring(value), 10.f,
                 day == s.dayOfMonth                ? blue
                 : day >= 1 && day <= s.daysInMonth ? pri
                                                    : sec,
                 true);
        }
        p.round(L::homeScheduleDivider(resolvedView), .5f, pri, .15f);
        if (s.meetingTitle.empty())
            glyph(p, Glyph::calendar, L::homeCalendarEmpty(resolvedView), sec, .65f);
        text(L::homeSchedule(resolvedView),
             !frame.workbenchActionMessage.empty() ? std::wstring_view(frame.workbenchActionMessage)
             : s.meetingTitle.empty()              ? L"今天暂无日程"
                                                   : std::wstring_view(s.meetingTitle),
             10.f, sec, true);
    } else if (page == WorkbenchPage::music) {
        const auto cover = L::musicCover();
        p.artwork(cover, 10.f, live ? live->artwork : nullptr);
        const bool hasTrack = musicAvailable(live);
        p.text(L::musicTitle, hasTrack ? std::wstring_view(live->title) : L"暂无播放", 14.5f, 600, pri, 1.f,
               false);
        text(L::musicArtist, hasTrack ? std::wstring_view(live->artist) : L"打开播放器自动同步", 11.5f, sec);
        // 迷你 6 条音谱波形（播放时错落律动，暂停时静默微点）
        constexpr float waveHeights[]{4.f, 9.f, 12.f, 7.f, 10.f, 5.f};
        for (unsigned i = 0; i < 6u; ++i) {
            const float h = hasTrack && live->playing ? waveHeights[i] : 2.f;
            p.round({228.f + static_cast<float>(i) * 4.5f, 44.f - h * .5f, 2.f, h}, 1.f, pri,
                    hasTrack && live->playing ? .82f : .35f);
        }
        if (hasTrack) {
            const bool validDur = std::isfinite(live->duration) && live->duration > 0.;
            const double posSec = std::isfinite(live->position) ? std::max(0., live->position) : 0.;
            const double remSec = validDur ? std::max(0., live->duration - posSec) : 0.;
            text({24.f, 84.f, 32.f, 16.f}, validDur ? playbackClock(posSec) : L"—", 9.f, sec);
            rail(L::seekTrack,
                 live->canSeek && validDur
                     ? musicProgress(frame)
                     : (validDur ? static_cast<float>(std::clamp(posSec / live->duration, 0., 1.)) : 0.f),
                 pri, 4.4f);
            text({222.f, 84.f, 36.f, 16.f},
                 validDur ? std::wstring_view(L"-" + playbackClock(remSec)) : L"—", 9.f, sec, false, true);
            if (live->shuffleActive)
                p.round(L::shuffleButton, 14.f, mint, .16f);
            icon(L::shuffleButton, Glyph::shuffle, live->shuffleActive ? mint : sec, live->canChangeShuffle);
            icon(L::previousButton, Glyph::previous, pri);
            p.round(L::playButton, 18.f, pri, .17f);
            icon(L::playButton, live->playing ? Glyph::pause : Glyph::play, pri);
            icon(L::nextButton, Glyph::next, pri);
            icon(L::volumeButton, Glyph::volume, frame.muted ? mut : pri);
            if (frame.muted)
                drawMutedSlash(L::volumeButton, sec, .9f);
        } else {
            rail(L::seekTrack, 0.f, sec, 4.4f);
        }
        // 右侧多行通透歌词（直接浮于磨砂底面，无厚重黑框）
        if (hasTrack && (!live->line.empty() || !live->prevLine.empty() || !live->nextLine.empty())) {
            if (!live->prevLine.empty())
                p.text({282.f, 36.f, 254.f, 22.f}, live->prevLine, 12.f, 500, pri, .32f, false);
            const std::wstring_view nowLine = !live->line.empty() ? std::wstring_view(live->line)
                                                                  : std::wstring_view(live->nextLine);
            p.text(L::musicLyric, nowLine, 15.f, 600, pri, 1.f, false);
            const bool hasSub = !live->translation.empty() && live->translation != nowLine;
            const bool hasNext = !live->nextLine.empty() && live->nextLine != nowLine;
            if (hasSub) {
                p.text({282.f, 96.f, 254.f, 22.f}, live->translation, 12.f, 500, pri, .50f, false);
                if (hasNext)
                    p.text({282.f, 120.f, 254.f, 20.f}, live->nextLine, 11.5f, 500, pri, .26f, false);
            } else if (hasNext) {
                p.text({282.f, 96.f, 254.f, 22.f}, live->nextLine, 12.f, 500, pri, .44f, false);
            }
        } else {
            p.text({282.f, 58.f, 254.f, 24.f}, L"暂无同步歌词", 13.f, 600, pri, .45f, false);
            p.text({282.f, 82.f, 254.f, 20.f},
                   hasTrack ? L"支持切歌、随机、静音与进度拖动" : L"播放带歌词曲目时将自动浮现", 11.f, 500,
                   pri, .26f, false);
        }
    } else if (page == WorkbenchPage::focus) {
        const bool idle = s.timerId.empty();
        const int minutes = view.rest ? view.restMinutes : view.focusMinutes;
        glyph(p, Glyph::stopwatch, {28.f, 22.f, 17.f, 18.f}, orange);
        const std::wstring stageLabel =
            std::wstring(idle && view.rest ? L"休息 · " : L"专注 · ") + timerStatus;
        p.text(L::focusLabel, stageLabel, 12.f, 600, orange, 1.f, false);
        const int pct = static_cast<int>(std::lround(std::clamp(s.timerProgress, 0.f, 1.f) * 100.f));
        text({214.f, 22.f, 70.f, 18.f},
             idle ? std::wstring_view(L"单轮计时") : std::wstring_view(std::to_wstring(pct) + L"%"), 10.5f,
             sec, false, true);
        p.text(L::focusValue, timerValue, timerValue.size() > 6u ? 30.f : 44.f, 600, pri, 1.f, false);
        text(L::focusTitle,
             !s.timerTitle.empty() ? std::wstring_view(s.timerTitle)
             : idle                ? (view.rest ? L"拖动右侧刻度调整休息时长" : L"拖动右侧刻度调整专注时长")
                                   : L"专注计时进行中",
             11.5f, sec);
        rail(L::focusRail, idle ? 0.f : s.timerProgress, orange, 4.5f);

        p.round({298.f, 22.f, 1.f, 112.f}, .5f, pri, .10f);

        // 右侧无边框轻量化模式切换 + 橙色时长刻度尺 + 主操作胶囊（与首页完全同源）
        const float modeAlpha = idle ? 1.f : .45f;
        p.round(view.rest ? L::focusPageRestMode : L::focusPageFocusMode, 11.f, orange, .18f * modeAlpha);
        p.text(L::focusPageFocusMode, L"专注", 11.f, 600, view.rest ? sec : orange, modeAlpha, true);
        p.text(L::focusPageRestMode, L"休息", 11.f, 600, view.rest ? orange : sec, modeAlpha, true);

        const auto ruler = L::focusPageDuration;
        if (idle) {
            for (int offset = -10; offset <= 10; ++offset) {
                const float x = ruler.left + 8.f + (ruler.width - 16.f) * (static_cast<float>(offset + 10) / 20.f);
                const int minute = minutes + offset;
                const bool major = minute % 5 == 0;
                p.line(x, ruler.top + 11.f, x, ruler.top + (major ? 26.f : 21.f), orange, major ? .75f : .35f,
                       1.f);
                if (major && minute > 0 && minute <= (view.rest ? 30 : 60))
                    text({x - 10.f, ruler.top - 1.f, 20.f, 10.f}, std::to_wstring(minute), 8.f, sec, true);
            }
            const float midX = ruler.left + ruler.width * .5f;
            p.line(midX, ruler.top + 11.f, midX, ruler.top + 31.f, orange, 1.f, 1.5f);
            p.triangle(midX - 3.f, ruler.top + 35.f, midX + 3.f, ruler.top + 35.f, midX, ruler.top + 31.f, orange,
                       1.f);
        } else {
            const float progressClamped = std::clamp(s.timerProgress, 0.f, 1.f);
            constexpr unsigned ticks = 21u;
            for (unsigned i = 0; i < ticks; ++i) {
                const float frac = static_cast<float>(i) / static_cast<float>(ticks - 1u);
                const float x = ruler.left + 8.f + (ruler.width - 16.f) * frac;
                const bool lit = frac <= progressClamped;
                const bool major = (i % 5u) == 0u;
                p.line(x, ruler.top + (major ? 5.f : 9.f), x, ruler.top + 21.f, lit ? orange : pri,
                       lit ? .90f : .18f, major ? 1.5f : 1.1f);
            }
            text({ruler.left, ruler.top + 24.f, ruler.width, 13.f},
                 s.timerRunning ? L"当前轮次进行中" : L"计时已暂停，点击下方继续", 9.5f, sec, true);
        }

        const bool canControl = (idle || !s.timerAction.empty()) && !frame.workbenchPending;
        const float btnAlpha = canControl ? 1.f : .38f;
        const std::wstring_view focusBtnText =
            idle ? (view.rest ? std::wstring_view(L"开始休息") : std::wstring_view(L"开始专注")) : timerAction;
        const float iconInset = focusBtnText.size() <= 2u ? 56.f : 44.f;
        p.round(L::focusButton, 15.f, orange, .18f * btnAlpha);
        glyph(p, idle ? Glyph::play : timerGlyph,
              {L::focusButton.left + iconInset, L::focusButton.top + 5.f, 20.f, 20.f}, orange, btnAlpha);
        p.text({L::focusButton.left + iconInset + 22.f, L::focusButton.top,
                L::focusButton.width - iconInset - 30.f, L::focusButton.height},
               focusBtnText, 12.f, 600, orange, btnAlpha, false);

        p.round(L::focusPageMuteButton, 15.f, frame.muted ? pri : orange, frame.muted ? .10f : .16f);
        icon(L::focusPageMuteButton, Glyph::volume, frame.muted ? sec : orange);
        if (frame.muted)
            drawMutedSlash(L::focusPageMuteButton, sec, .9f);
    } else if (page == WorkbenchPage::todos) {
        const auto offset = std::min<unsigned>(
            view.todoOffset,
            s.todos.size() > L::visibleRows ? static_cast<unsigned>(s.todos.size() - L::visibleRows) : 0u);
        p.text(L::todosLabel, L"待办", 14.5f, 600, blue, 1.f, false);
        const std::wstring countLabel =
            !s.todosEnabled ? L"未开启" : (L"共 " + std::to_wstring(s.todos.size()) + L" 项");
        text({70.f, 17.f, 80.f, 20.f}, countLabel, 11.f, sec);
        if (s.todosEnabled && s.todos.size() > L::visibleRows) {
            const auto firstIdx = offset + 1u;
            const auto lastIdx = std::min<size_t>(s.todos.size(), offset + L::visibleRows);
            const std::wstring rangeText =
                std::to_wstring(firstIdx) + L"–" + std::to_wstring(lastIdx) + L" / " + std::to_wstring(s.todos.size());
            text({324.f, 17.f, 68.f, 20.f}, rangeText, 10.f, sec, false, true);
        }
        const bool canPrev = offset > 0u;
        const bool canNext = offset + L::visibleRows < s.todos.size();
        p.round(L::previousTodosButton, 12.f, pri, canPrev ? .10f : .04f);
        icon(L::previousTodosButton, Glyph::previous, canPrev ? pri : mut, canPrev);
        p.round(L::nextTodosButton, 12.f, pri, canNext ? .10f : .04f);
        icon(L::nextTodosButton, Glyph::next, canNext ? pri : mut, canNext);
        const float addAlpha = s.todosEnabled && !frame.workbenchPending ? 1.f : .36f;
        p.round(L::quickButton, 12.f, blue, .18f * addAlpha);
        glyph(p, Glyph::plus, {L::quickButton.left + 8.f, L::quickButton.top + 3.f, 18.f, 18.f}, blue, addAlpha);
        p.text({L::quickButton.left + 26.f, L::quickButton.top, L::quickButton.width - 34.f, L::quickButton.height},
               L"新建", 11.f, 600, blue, addAlpha, true);
        if (!s.todosEnabled || s.todos.empty()) {
            p.text({24.f, 70.f, 512.f, 22.f},
                   s.todosEnabled ? L"暂无待办，点右上角「新建」记一件事" : L"待办功能未开启", 13.f, 500, pri,
                   .50f, true);
            p.text({24.f, 94.f, 512.f, 18.f},
                   s.todosEnabled ? L"支持快速完成、延后 10 分钟或发起单轮专注" : L"可在控制中心重新启用待办模块",
                   10.5f, 500, pri, .28f, true);
        }
        for (unsigned row = 0; row < L::visibleRows && row + offset < s.todos.size(); ++row) {
            const auto &todo = s.todos[row + offset];
            const auto rowBox = L::todoRow(row);
            p.round(rowBox, 8.f, pri, frame.highContrast ? .14f : .06f);
            const bool validRow = s.todosEnabled && !todo.id.empty();
            icon(L::todoComplete(row), Glyph::check, sec, validRow);
            auto title = L::todoTitle(row);
            if (!todo.clock.empty())
                title.width -= 56.f;
            text(title, todo.title, 12.5f, pri);
            if (!todo.clock.empty())
                text(L::todoClock(row), todo.clock, 10.5f, sec, false, true);
            const auto snoozeBox = L::todoSnooze(row);
            const float rowAlpha = validRow && !frame.workbenchPending ? 1.f : .36f;
            p.round(snoozeBox, 11.f, pri, .10f * rowAlpha);
            p.text(snoozeBox, L"延后10分钟", 10.f, 500, pri, .88f * rowAlpha, true);
            const auto focusBox = L::todoFocus(row);
            p.round(focusBox, 11.f, blue, .18f * rowAlpha);
            glyph(p, Glyph::focus, {focusBox.left + 8.f, focusBox.top + 2.5f, 17.f, 17.f}, blue, rowAlpha);
            p.text({focusBox.left + 26.f, focusBox.top, focusBox.width - 32.f, focusBox.height}, L"专注", 10.5f,
                   600, blue, rowAlpha, true);
        }
    } else if (page == WorkbenchPage::calendar) {
        // 左侧日程议程（与官网日历一致：大日期抬头 + 彩色左竖条通透日程卡 + 内嵌绿色加入胶囊）
        constexpr std::wstring_view weekdayFull[]{L"周一", L"周二", L"周三", L"周四", L"周五", L"周六", L"周日"};
        const bool validDate =
            s.dayOfMonth > 0 && s.daysInMonth > 0 && s.firstWeekday >= 0 && s.firstWeekday < 7;
        std::wstring monthShort = s.dateLabel;
        const auto yearPos = monthShort.find(L'年');
        if (yearPos != std::wstring::npos)
            monthShort = monthShort.substr(yearPos + 1u);
        const auto monthEnd = monthShort.find(L'月');
        if (monthEnd != std::wstring::npos)
            monthShort = monthShort.substr(0, monthEnd + 1u);
        const std::wstring dayHeading =
            validDate ? (monthShort + std::to_wstring(s.dayOfMonth) + L"日") : s.dateLabel;
        p.text({24.f, 16.f, 92.f, 22.f}, dayHeading, 14.5f, 600, pri, 1.f, false);
        if (validDate) {
            const int wd = (s.firstWeekday + s.dayOfMonth - 1) % 7;
            const float wdX = dayHeading.size() >= 5u ? 96.f : 82.f;
            p.text({wdX, 18.f, 54.f, 19.f}, weekdayFull[wd], 12.f, 500, pri, .50f, false);
        }
        p.text(L::meetingLabel, L"今日日程", 9.5f, 600, pri, .48f, false);
        if (!s.meetingTitle.empty()) {
            const Box eventCard{24.f, 56.f, 260.f, 46.f};
            p.round(eventCard, 9.f, blue, frame.highContrast ? .22f : .18f);
            p.round({eventCard.left + 4.f, eventCard.top + 6.f, 3.f, eventCard.height - 12.f}, 1.5f, blue, .95f);
            auto titleBox = L::meetingTitle;
            auto timeBox = L::meetingTime;
            if (!s.canJoin || s.meetingId.empty()) {
                titleBox.width = 236.f;
                timeBox.width = 236.f;
            }
            p.text(titleBox, s.meetingTitle, 13.f, 600, pri, 1.f, false);
            p.text(timeBox, s.meetingTime.empty() ? L"全天日程" : std::wstring_view(s.meetingTime), 10.f, 500,
                   pri, .76f, false);
            if (s.canJoin && !s.meetingId.empty()) {
                p.round(L::meetingButton, 12.f, green, 1.f);
                p.text(L::meetingButton, L"加入", 10.5f, 600,
                       frame.highContrast ? frame.hcHighlightText : 0xffffffu, 1.f, true);
            }
        } else {
            p.text({24.f, 64.f, 260.f, 20.f}, L"今天暂无日程", 12.5f, 500, pri, .50f, false);
            p.text({24.f, 86.f, 260.f, 18.f}, L"日历同步后将自动展示会议与加入入口", 10.f, 500, pri, .28f,
                   false);
        }
        // 右侧悬浮月历网格（无暗框，珊瑚红月份 + 实心珊瑚红今日圆点，与官网液态玻璃日历同款）
        p.text(L::calendarHeading(), monthShort.empty() ? std::wstring_view(s.dateLabel) : std::wstring_view(monthShort),
               13.f, 600, coral, 1.f, false);
        if (!s.dateLabel.empty() && yearPos != std::wstring::npos) {
            p.text({470.f, 18.f, 62.f, 18.f}, s.dateLabel.substr(0, yearPos + 1u), 10.f, 500, pri, .42f, false,
                   true);
        }
        constexpr std::wstring_view weeks[]{L"一", L"二", L"三", L"四", L"五", L"六", L"日"};
        for (unsigned i = 0; i < 7u; ++i)
            p.text(L::calendarWeekday(i), weeks[i], 8.5f, 500, pri, .46f, true);
        if (s.daysInMonth > 0 && s.daysInMonth <= 31 && s.firstWeekday >= 0 && s.firstWeekday < 7) {
            const unsigned totalCells = static_cast<unsigned>(s.firstWeekday + s.daysInMonth);
            const unsigned totalRows = (totalCells + 6u) / 7u;
            const unsigned gridSlots = totalRows * 7u;
            for (unsigned idx = 0; idx < gridSlots; ++idx) {
                const int day = static_cast<int>(idx) - s.firstWeekday + 1;
                const auto b = L::calendarCell(idx, totalRows);
                const bool weekend = (idx % 7u) >= 5u;
                if (day >= 1 && day <= s.daysInMonth) {
                    const bool isToday = day == s.dayOfMonth;
                    if (isToday) {
                        const float d = std::min(b.width - 8.f, b.height + 2.f);
                        p.round({b.left + (b.width - d) * .5f, b.top + (b.height - d) * .5f, d, d}, d * .5f, coral,
                                1.f);
                    }
                    p.text(b, std::to_wstring(day), 10.f, isToday ? 600 : 500,
                           isToday ? (frame.highContrast ? frame.hcHighlightText : 0xffffffu) : pri,
                           isToday ? 1.f : (weekend ? .52f : .92f), true);
                } else if (day < 1 && s.daysInPreviousMonth > 0) {
                    const int prevDay = s.daysInPreviousMonth + day;
                    if (prevDay >= 1)
                        p.text(b, std::to_wstring(prevDay), 9.5f, 500, pri, .24f, true);
                } else if (day > s.daysInMonth) {
                    p.text(b, std::to_wstring(day - s.daysInMonth), 9.5f, 500, pri, .24f, true);
                }
            }
        }
    } else if (page == WorkbenchPage::quota) {
        const auto quotaTone = [&](float pct) noexcept -> unsigned {
            if (pct < 0.f) return sec;
            return pct <= 10.f ? coral : pct <= 30.f ? orange : green;
        };
        const auto fmtPct = [](float pct, bool oneDecimal) -> std::wstring {
            if (pct < 0.f) return L"—";
            const float clamped = std::clamp(pct, 0.f, 100.f);
            wchar_t buf[24]{};
            if (oneDecimal)
                std::swprintf(buf, 24, L"%.1f%%", clamped);
            else
                std::swprintf(buf, 24, L"%.0f%%", clamped);
            return buf;
        };
        glyph(p, Glyph::spark, {24.f, 17.f, 18.f, 20.f}, purple);
        p.text(L::quotaLabel, L"AI 额度", 14.5f, 600, pri, 1.f, false);

        const unsigned rowCount = static_cast<unsigned>(std::min<size_t>(s.quotaRows.size(), 4u));
        const unsigned selectedIdx = rowCount > 0u ? std::min(view.quotaIndex, rowCount - 1u) : 0u;
        if (rowCount > 1u) {
            for (unsigned i = 0; i < rowCount; ++i) {
                const auto &qr = s.quotaRows[i];
                const auto tab = L::quotaProviderTab(i, rowCount);
                const bool activeTab = i == selectedIdx;
                p.round(tab, 11.f, activeTab ? purple : pri, activeTab ? .22f : .07f);
                const float pct = qr.hourPct >= 0.f ? qr.hourPct : (qr.weekPct >= 0.f ? qr.weekPct : qr.percent);
                std::wstring label = qr.name.empty() ? qr.provider : qr.name;
                if (label.size() > 7u) label = label.substr(0, 6u) + L"…";
                if (pct >= 0.f) label += L" " + fmtPct(pct, false);
                p.text({tab.left + 5.f, tab.top, tab.width - 10.f, tab.height}, label, 9.5f,
                       activeTab ? 600 : 500, activeTab ? pri : sec, 1.f, true);
            }
        } else if (rowCount == 1u) {
            const auto &qr = s.quotaRows[0];
            if (!qr.plan.empty()) {
                const Box planPill{114.f, 17.f, 56.f, 20.f};
                p.round(planPill, 10.f, purple, .18f);
                p.text(planPill, qr.plan, 9.5f, 600, purple, 1.f, true);
            }
        }

        const float refreshAlpha = s.quotaPending ? .45f : 1.f;
        p.round(L::quotaRefreshButton, 12.f, purple, .18f * refreshAlpha);
        p.text(L::quotaRefreshButton, s.quotaPending ? L"刷新中" : L"刷新", 10.5f, 600, purple, refreshAlpha, true);
        p.round(L::quotaSettingsButton, 12.f, pri, .10f);
        p.text(L::quotaSettingsButton, L"控制中心", 10.5f, 500, pri, .92f, true);

        if (rowCount == 0u) {
            p.round({264.f, 54.f, 32.f, 32.f}, 16.f, purple, .15f);
            glyph(p, Glyph::spark, {268.f, 58.f, 24.f, 24.f}, purple, .92f);
            const std::wstring_view headline =
                !s.quotaEnabled  ? L"AI 额度监控未开启"
                : s.quotaPending ? L"正在检测 AI 额度…"
                                 : L"暂未检测到运行中的 AI 额度来源";
            p.text({24.f, 92.f, 512.f, 22.f}, headline, 13.f, 600, pri, .78f, true);
            p.text({24.f, 114.f, 512.f, 18.f}, L"在控制中心启用或添加来源后，点右上角刷新即可实时查看", 10.5f,
                   500, pri, .38f, true);
        } else {
            const auto &active = s.quotaRows[selectedIdx];
            const float heroPct = active.hourPct >= 0.f ? active.hourPct
                                : active.weekPct >= 0.f ? active.weekPct
                                                        : active.percent;
            const unsigned heroCol = quotaTone(heroPct);

            // 左侧主摘要：品牌徽标 + 名称/套餐 + 大号余量数字
            const Box logoBox{26.f, 52.f, 24.f, 24.f};
            if (!p.brandLogo(logoBox, active.provider)) {
                p.round(logoBox, 8.f, purple, .18f);
                glyph(p, Glyph::spark, logoBox, purple);
            }
            p.text({56.f, 51.f, 130.f, 16.f}, active.name.empty() ? active.provider : active.name, 12.f, 600, pri,
                   1.f, false);
            p.text({56.f, 66.f, 130.f, 13.f},
                   !active.plan.empty()     ? std::wstring_view(active.plan)
                   : !active.status.empty() ? std::wstring_view(active.status)
                                            : L"剩余可用",
                   9.5f, 500, sec, .85f, false);

            const std::wstring heroText =
                heroPct >= 0.f ? fmtPct(heroPct, false)
                               : (!active.detail.empty() ? active.detail : L"—");
            p.text({26.f, 82.f, 160.f, 38.f}, heroText, heroText.size() > 5u ? 20.f : 32.f, 600, heroCol, 1.f,
                   false);
            p.text({26.f, 122.f, 160.f, 16.f},
                   s.quotaPending ? L"正在更新额度读数…" : (heroPct >= 0.f ? L"当前窗口剩余额度" : L"状态摘要"),
                   9.5f, 500, pri, .46f, false);

            p.round({194.f, 50.f, 1.f, 88.f}, .5f, pri, .10f);

            // 右侧细粒度额度轨道（最多 3 条，展示名称、重置倒计时、精确百分比与语义色进度条）
            struct TrackRow {
                std::wstring label;
                std::wstring reset;
                float remaining = -1.f;
                std::wstring fallback;
            };
            std::vector<TrackRow> tracks;
            for (const auto &m : active.metrics) {
                if (tracks.size() >= 3u) break;
                tracks.push_back({shortenQuotaLabel(m.label.empty() ? active.name : m.label), m.resetText, m.remaining, m.value});
            }
            if (tracks.empty()) {
                if (active.hourPct >= 0.f)
                    tracks.push_back({L"5 小时窗口", active.status, active.hourPct, {}});
                if (active.weekPct >= 0.f)
                    tracks.push_back({L"每周额度", {}, active.weekPct, {}});
                if (tracks.empty())
                    tracks.push_back({active.name.empty() ? L"额度状态" : active.name, active.status,
                                      active.percent, active.detail});
            }
            const size_t n = tracks.size();
            constexpr float areaTop = 48.f, areaH = 92.f;
            const float rowStep = n == 1u ? 56.f : n == 2u ? 44.f : 30.f;
            const float rowH = n == 1u ? 48.f : n == 2u ? 38.f : 27.f;
            const float startY = areaTop + (areaH - (rowStep * static_cast<float>(n - 1u) + rowH)) * .5f;
            for (size_t i = 0; i < n; ++i) {
                const auto &tr = tracks[i];
                const float y = startY + static_cast<float>(i) * rowStep;
                const Box strip{206.f, y, 330.f, rowH};
                p.round(strip, 8.f, pri, .05f);
                const unsigned col = quotaTone(tr.remaining);
                const std::wstring pctStr =
                    tr.remaining >= 0.f ? fmtPct(tr.remaining, true) : (tr.fallback.empty() ? L"—" : tr.fallback);
                const float textY = y + (n == 3u ? 2.f : 5.f);
                p.text({strip.left + 10.f, textY, 134.f, 16.f}, tr.label, 11.f, 600, pri, 1.f, false);
                if (!tr.reset.empty())
                    p.text({strip.left + 138.f, textY + 1.f, 134.f, 14.f}, tr.reset, 9.f, 500, pri, .50f, false,
                           true);
                p.text({strip.left + strip.width - 56.f, textY, 46.f, 16.f}, pctStr, 11.f, 600, col, 1.f, false,
                       true);
                const float barY = y + rowH - (n == 3u ? 7.f : 11.f);
                rail({strip.left + 10.f, barY, strip.width - 20.f, 5.f},
                     tr.remaining >= 0.f ? (tr.remaining / 100.f) : 0.f, col, 4.2f);
            }
        }
    }
    paintDock(frame, p);
}

} // namespace island::workbench_ui
