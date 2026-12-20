#pragma once

#include "i18n.h"
#include "music.h"

#include <cstdint>

namespace island {

// Computes locale-aware dynamic pill widths for ActivityLayout, cached by i18n::localeGeneration()
// so renderer.cpp and host.cpp stay strictly synchronized for both visual bounds and pointer hit-testing.
inline ActivityLayout::ActivityPillMetrics currentActivityPillMetrics(bool clipboardPaused = false) {
    struct Cached {
        uint64_t gen = UINT64_MAX;
        ActivityLayout::ActivityPillMetrics running{};
        ActivityLayout::ActivityPillMetrics paused{};
    };
    thread_local Cached cache{};
    const uint64_t gen = i18n::localeGeneration();
    if (cache.gen != gen) {
        const bool en = i18n::isEnglish();
        ActivityLayout::ActivityPillMetrics base{};
        base.todoNewW = ActivityLayout::measurePillWidth(
            i18n::tr("island.card.todo.btn.new", en ? L"+ New" : L"+ 新建"), 11.f, 9.f, 52.f, 96.f);
        base.todoFooterW = ActivityLayout::measurePillWidth(
            i18n::tr("island.card.todo.btn.manage", en ? L"Manage ›" : L"管理清单 ›"), 11.5f, 8.f, 80.f, 132.f);
        base.inboxMarkAllW = ActivityLayout::measurePillWidth(
            i18n::tr("island.card.inbox.btn.markAllRead", en ? L"Mark All Read" : L"全部已读"), 11.f, 9.f, 68.f, 118.f);
        base.inboxFooterW = ActivityLayout::measurePillWidth(
            i18n::tr("island.card.inbox.btn.allNotifications", en ? L"All Alerts ›" : L"全部通知 ›"), 11.5f, 8.f, 98.f,
            140.f);
        base.clipboardClearW = ActivityLayout::measurePillWidth(
            i18n::tr("island.card.clipboard.btn.clear", en ? L"Clear" : L"清空"), 10.5f, 8.f, 48.f, 76.f);
        base.aiApproveW = ActivityLayout::measurePillWidth(
            i18n::tr("island.card.aiSession.btn.approve", en ? L"Approve" : L"批准"), 9.8f, 7.f, 36.f, 68.f);
        base.aiRejectW = ActivityLayout::measurePillWidth(
            i18n::tr("island.card.aiSession.btn.reject", en ? L"Reject" : L"拒绝"), 9.8f, 7.f, 36.f, 60.f);
        base.aiFocusW = ActivityLayout::measurePillWidth(
            i18n::tr("island.card.aiSession.btn.focus", en ? L"Open" : L"跳转"), 9.8f, 7.f, 36.f, 56.f);
        base.imFocusW = ActivityLayout::measurePillWidth(i18n::tr("island.card.im.btn.focus", en ? L"Open" : L"跳转"),
                                                         9.8f, 7.f, 36.f, 56.f);
        base.imReadW = ActivityLayout::measurePillWidth(i18n::tr("island.card.im.btn.read", en ? L"Read" : L"已读"),
                                                        9.8f, 7.f, 36.f, 56.f);

        cache.running = base;
        cache.running.clipboardPauseW = ActivityLayout::measurePillWidth(
            i18n::tr("island.card.clipboard.btn.pause", en ? L"Pause" : L"暂停"), 10.5f, 8.f, 48.f, 84.f);

        cache.paused = base;
        cache.paused.clipboardPauseW = ActivityLayout::measurePillWidth(
            i18n::tr("island.card.clipboard.btn.resume", en ? L"Resume" : L"恢复"), 10.5f, 8.f, 48.f, 84.f);
        cache.gen = gen;
    }
    return clipboardPaused ? cache.paused : cache.running;
}

} // namespace island
