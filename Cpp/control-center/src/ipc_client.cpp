#include "cc/ipc_client.h"
#include "cc/runtime_bridge.h"

#include <algorithm>
#include <cstdlib>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "utf8_util.h"
#endif

namespace dotisle::cc {

namespace {

std::string readEnvPipeOverride() {
#ifdef _WIN32
    wchar_t buf[512]{};
    const DWORD len = GetEnvironmentVariableW(L"LYRICISLAND_TEST_PIPE", buf, 512);
    if (len == 0 || len >= 512) return {};
    return island::wideToUtf8(std::wstring_view(buf, len));
#else
    if (const char* v = std::getenv("LYRICISLAND_TEST_PIPE"); v && *v != '\0') {
        return std::string(v);
    }
    return {};
#endif
}

} // namespace

bool isValidPipeName(std::string_view pipeName) noexcept {
    if (pipeName.empty() || pipeName.size() > kMaxPipeNameLength) return false;
    if (pipeName == ".") return false;
    if (pipeName.contains("..")) return false;
    for (char ch : pipeName) {
        const auto uc = static_cast<unsigned char>(ch);
        if (uc <= 0x20 || uc >= 0x7f) return false;
        if (ch == '\\' || ch == '/') return false;
    }
    return true;
}

std::string resolvePipeName(std::string_view envOverride) {
    if (!envOverride.empty()) {
        return isValidPipeName(envOverride) ? std::string(envOverride) : std::string(kDefaultSettingsPipeName);
    }
    const auto env = readEnvPipeOverride();
    if (!env.empty() && isValidPipeName(env)) return env;
    return std::string(kDefaultSettingsPipeName);
}

std::string buildWindowsPipePath(std::string_view pipeName) {
    return std::string(R"(\\.\pipe\)") + std::string(pipeName);
}

std::string encodeV1Request(std::string_view command, const JsonValue& value) {
    JsonValue req = JsonValue::object();
    req.set("version", 1);
    req.set("command", std::string(command));
    req.set("value", value);
    return stringifyJson(req, false) + "\n";
}

std::string encodeUpdateSettingRequest(std::string_view key, const JsonValue& value) {
    JsonValue payload = JsonValue::object();
    payload.set("key", std::string(key));
    payload.set("value", value);
    return encodeV1Request("update", payload);
}

std::string encodeGesturePracticeRequest(std::string_view sessionId, std::string_view action) {
    JsonValue payload = JsonValue::object();
    payload.set("id", std::string(sessionId));
    payload.set("action", std::string(action));
    return encodeV1Request("gesturePractice", payload);
}

std::string encodeWidgetAddRequest(const DesktopWidgetItem& widget) {
    return encodeV1Request("widgetAdd", widget.toJson());
}

std::string encodeWidgetUpdateRequest(const DesktopWidgetItem& widget) {
    return encodeV1Request("widgetUpdate", widget.toJson());
}

std::string encodeWidgetRemoveRequest(std::string_view widgetId) {
    JsonValue payload = JsonValue::object();
    payload.set("id", std::string(widgetId));
    return encodeV1Request("widgetRemove", payload);
}

std::string encodeHistoryMarkReadRequest(std::string_view id) {
    JsonValue payload = JsonValue::object();
    payload.set("id", std::string(id));
    return encodeV1Request("historyMarkRead", payload);
}

std::string encodeHistoryMarkAllReadRequest() {
    return encodeV1Request("historyMarkAllRead", JsonValue(nullptr));
}

std::string encodeHistoryDismissRequest(std::string_view id) {
    JsonValue payload = JsonValue::object();
    payload.set("id", std::string(id));
    return encodeV1Request("historyDismiss", payload);
}

std::string encodeHistoryClearRequest(std::string_view kind) {
    JsonValue payload = JsonValue::object();
    if (!kind.empty()) {
        payload.set("kind", std::string(kind));
    }
    return encodeV1Request("historyClear", payload);
}

std::string encodeExtensionSetEnabledRequest(std::string_view extId, bool enabled) {
    JsonValue payload = JsonValue::object();
    payload.set("id", std::string(extId));
    payload.set("enabled", enabled);
    return encodeV1Request("extensionSetEnabled", payload);
}

std::string encodeReminderPluginConfigureRequest(std::string_view extId, const JsonValue& fields) {
    JsonValue payload = fields.isObject() ? fields : JsonValue::object();
    payload.set("id", std::string(extId));
    return encodeV1Request("reminderPluginConfigure", payload);
}

std::string encodeHydrationRecordRequest() {
    return encodeV1Request("hydrationRecord", JsonValue(nullptr));
}

std::string encodeAiQuotaConfigureRequest(const AiQuotaMonitorSettings& cfg) {
    return encodeV1Request("aiQuotaConfigure", cfg.toJson());
}

std::string encodeAiQuotaRefreshRequest() {
    return encodeV1Request("aiQuotaRefresh", JsonValue(nullptr));
}

std::string encodeAiSessionConfigureRequest(const AiSessionMonitorSettings& cfg) {
    return encodeV1Request("aiSessionConfigure", cfg.toJson());
}

std::string encodeAiSessionRefreshRequest() {
    return encodeV1Request("aiSessionRefresh", JsonValue(nullptr));
}

std::string encodeAiSessionAckRequest(std::string_view sessionId) {
    JsonValue payload = JsonValue::object();
    if (sessionId.empty() || sessionId == "*") {
        payload.set("all", true);
    } else {
        payload.set("id", std::string(sessionId));
    }
    return encodeV1Request("aiSessionAck", payload);
}

std::string encodeAiSessionDismissRequest(std::string_view sessionId) {
    JsonValue payload = JsonValue::object();
    payload.set("id", std::string(sessionId));
    return encodeV1Request("aiSessionDismiss", payload);
}

std::string encodeAiSessionListRequest() {
    return encodeV1Request("aiSessionList", JsonValue(nullptr));
}

std::string encodeAiSessionApprovalDecisionRequest(std::string_view sessionId, std::string_view approvalId,
                                                   std::string_view decision, std::string_view reason) {
    JsonValue payload = JsonValue::object();
    payload.set("sessionId", std::string(sessionId));
    if (!approvalId.empty()) payload.set("approvalId", std::string(approvalId));
    payload.set("decision", std::string(decision));
    if (!reason.empty()) payload.set("reason", std::string(reason));
    return encodeV1Request("aiSessionApprovalDecision", payload);
}

std::string encodeAiSessionFocusWindowRequest(std::string_view sessionId) {
    JsonValue payload = JsonValue::object();
    payload.set("sessionId", std::string(sessionId));
    return encodeV1Request("aiSessionFocusWindow", payload);
}

std::string encodeImAggregatorConfigureRequest(const ImAggregatorSettings& cfg) {
    return encodeV1Request("imAggregatorConfigure", cfg.toJson());
}

std::string encodeImAggregatorSnapshotRequest() {
    return encodeV1Request("imAggregatorSnapshot", JsonValue(nullptr));
}

std::string encodeImAggregatorMarkReadRequest(std::string_view conversationId) {
    JsonValue payload = JsonValue::object();
    payload.set("conversationId", std::string(conversationId));
    return encodeV1Request("imAggregatorMarkRead", payload);
}

std::string encodeImAggregatorMarkAllReadRequest() {
    return encodeV1Request("imAggregatorMarkAllRead", JsonValue::object());
}

std::string encodeImAggregatorClearReadRequest() {
    return encodeV1Request("imAggregatorClearRead", JsonValue::object());
}

std::string encodeImAggregatorFocusWindowRequest(std::string_view conversationId, std::string_view source) {
    JsonValue payload = JsonValue::object();
    if (!conversationId.empty()) payload.set("conversationId", std::string(conversationId));
    if (!source.empty()) payload.set("source", std::string(source));
    return encodeV1Request("imAggregatorFocusWindow", payload);
}

std::string encodeUpdateChannelRequest(std::string_view channel) {
    return encodeV1Request("updateChannel", JsonValue(normalizeUpdateChannel(channel)));
}

std::string encodeUpdateSourceRequest(std::string_view source) {
    return encodeV1Request("updateSource", JsonValue(normalizeUpdateSource(source)));
}

std::string encodeUpdateCheckRequest() {
    return encodeV1Request("updateCheck", JsonValue(nullptr));
}

std::string encodeUpdateDownloadRequest() {
    return encodeV1Request("updateDownload", JsonValue(nullptr));
}

std::string encodeUpdateCancelRequest() {
    return encodeV1Request("updateCancel", JsonValue(nullptr));
}

std::string encodeUpdateInstallRequest() {
    return encodeV1Request("updateInstall", JsonValue(nullptr));
}

std::string encodeToggleAutoStartRequest() {
    return encodeV1Request("toggleAutoStart", JsonValue(nullptr));
}

std::string encodeCollectLogsRequest() {
    return encodeV1Request("collectLogs", JsonValue(nullptr));
}

std::string encodeSynchronizeRequest() {
    return encodeV1Request("synchronize", JsonValue(nullptr));
}

std::string encodeReloadSettingsRequest() {
    return encodeV1Request("reloadSettings", JsonValue(nullptr));
}

std::string encodeRenderRetryRequest() {
    return encodeV1Request("renderRetry", JsonValue(nullptr));
}

std::string encodePageSeenRequest(std::uint64_t requestId) {
    JsonValue payload = JsonValue::object();
    payload.set("requestId", static_cast<double>(requestId));
    return encodeV1Request("pageSeen", payload);
}

std::string encodeResetAppearanceRequest() {
    return encodeV1Request("resetAppearance", JsonValue(nullptr));
}

std::string encodeResetSettingsColorsRequest() {
    return encodeV1Request("resetSettingsColors", JsonValue(nullptr));
}

std::string encodeTimerCreateRequest(std::string_view mode, std::string_view name, int focusSeconds, int restSeconds,
                                     int rounds) {
    JsonValue payload = JsonValue::object();
    payload.set("mode", mode.empty() ? std::string("pomodoro") : std::string(mode));
    if (!name.empty()) {
        payload.set("name", std::string(name));
    }
    const int clampedFocus = std::clamp(focusSeconds, 60, 14400);
    const int clampedRest = std::clamp(restSeconds, 60, 3600);
    const int clampedRounds = std::clamp(rounds, 1, 16);
    payload.set("focus", clampedFocus);
    payload.set("duration", clampedFocus);
    payload.set("rest", clampedRest);
    payload.set("rounds", clampedRounds);
    return encodeV1Request("timerCreate", payload);
}

std::string encodeTimerActionRequest(std::string_view timerId, std::string_view action) {
    JsonValue payload = JsonValue::object();
    payload.set("id", std::string(timerId));
    payload.set("action", std::string(action));
    return encodeV1Request("timerAction", payload);
}

std::string encodeMediaControlRequest(std::string_view action, double seconds) {
    JsonValue payload = JsonValue::object();
    payload.set("action", std::string(action));
    if (action == "seek") {
        payload.set("seconds", std::max(0.0, seconds));
    }
    return encodeV1Request("media", payload);
}

std::string encodeUpdatePersistentRequest(const PersistentBarSettings& cfg) {
    return encodeV1Request("updatePersistent", cfg.toJson());
}

IpcResponse decodeV1Response(std::string_view line) {
    IpcResponse resp{};
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) {
        line.remove_suffix(1);
    }
    auto parsed = parseJson(line);
    if (!parsed || !parsed->isObject()) {
        resp.success = false;
        resp.error = "Invalid JSON response";
        return resp;
    }
    resp.payload = std::move(*parsed);
    if (const auto* ok = resp.payload.find("success"); ok && ok->isBool()) {
        resp.success = ok->asBool();
    }
    if (!resp.success) {
        if (const auto* msg = resp.payload.find("message"); msg && msg->isString()) {
            resp.error = msg->asString();
        } else if (const auto* err = resp.payload.find("error"); err && err->isString()) {
            resp.error = err->asString();
        } else {
            resp.error = "Request rejected by island core";
        }
    }
    return resp;
}

void applyStateSnapshot(const JsonValue& statePayload, IslandLiveSnapshot& live, SettingsStore& store) {
    if (!statePayload.isObject()) return;
    live.connected = true;
    if (const auto* v = statePayload.find("version"); v && v->isString() && !v->asString().empty()) {
        live.version = v->asString();
    }
    if (const auto* v = statePayload.find("islandVisible"); v && v->isBool()) {
        live.islandVisible = v->asBool();
    }
    if (const auto* v = statePayload.find("expanded"); v && v->isBool()) {
        live.expanded = v->asBool();
    }
    if (const auto* v = statePayload.find("foregroundFullscreen"); v && v->isBool()) {
        live.foregroundFullscreen = v->asBool();
    }
    if (const auto* v = statePayload.find("isPlaying"); v && v->isBool()) {
        live.isPlaying = v->asBool();
    }
    if (const auto* v = statePayload.find("title"); v && v->isString() && !v->asString().empty()) {
        live.title = v->asString();
    }
    if (const auto* v = statePayload.find("artist"); v && v->isString() && !v->asString().empty()) {
        live.artist = v->asString();
    }
    if (const auto* v = statePayload.find("currentLine"); v && v->isString() && !v->asString().empty()) {
        live.currentLine = v->asString();
    }
    if (const auto* v = statePayload.find("position"); v && v->isNumber()) {
        live.position = std::max(0.0, v->asNumber());
    }
    if (const auto* v = statePayload.find("duration"); v && v->isNumber()) {
        live.duration = std::max(1.0, v->asNumber());
    }
    if (const auto* v = statePayload.find("dataDirectory"); v && v->isString()) {
        if (isSafeLocalDataDirectoryPath(v->asString())) {
            live.dataDirectory = v->asString();
        }
    }
    if (const auto* rh = statePayload.find("renderHealth"); rh && rh->isObject()) {
        if (const auto* tripped = rh->find("tripped"); tripped && tripped->isBool()) {
            live.renderHealth.tripped = tripped->asBool();
        }
        if (const auto* failures = rh->find("failures"); failures && failures->isNumber()) {
            live.renderHealth.failures = std::max(0, static_cast<int>(failures->asNumber()));
        }
        if (const auto* err = rh->find("lastError"); err) {
            if (err->isString()) {
                live.renderHealth.lastError = err->asString();
            } else if (err->isNull()) {
                live.renderHealth.lastError.clear();
            }
        }
        if (const auto* logPath = rh->find("logPath"); logPath) {
            if (logPath->isString()) {
                live.renderHealth.logPath = logPath->asString();
            } else if (logPath->isNull()) {
                live.renderHealth.logPath.clear();
            }
        }
    }
    if (const auto* pp = statePayload.find("pendingPage"); pp) {
        if (pp->isString()) {
            live.pendingPage = pp->asString();
        } else if (pp->isNull()) {
            live.pendingPage.clear();
        }
    }
    if (const auto* pr = statePayload.find("pendingRequestId"); pr && pr->isNumber()) {
        live.pendingRequestId = static_cast<std::uint64_t>(std::max(0.0, pr->asNumber()));
    }
    if (const auto* settings = statePayload.find("settings"); settings && settings->isObject()) {
        store.applyFromJsonObject(*settings);
    }
    if (const auto* displays = statePayload.find("displays"); displays && displays->isArray()) {
        live.displays.clear();
        for (const auto& entry : displays->asArray()) {
            if (!entry.isObject()) continue;
            DisplayInfo d{};
            if (const auto* id = entry.find("id"); id && id->isString()) d.id = id->asString();
            if (const auto* dev = entry.find("device"); dev && dev->isString()) d.device = dev->asString();
            if (const auto* lbl = entry.find("label"); lbl && lbl->isString()) d.label = lbl->asString();
            if (const auto* pri = entry.find("primary"); pri && pri->isBool()) d.primary = pri->asBool();
            if (!d.id.empty() || !d.label.empty()) {
                live.displays.push_back(std::move(d));
            }
        }
    }
    if (const auto* widgets = statePayload.find("desktopWidgets"); widgets && widgets->isArray()) {
        auto& list = store.settings().desktopWidgets;
        list.clear();
        const bool darkDefault = (store.settings().settingsTheme == "Dark");
        for (const auto& entry : widgets->asArray()) {
            if (!entry.isObject()) continue;
            if (list.size() >= kMaxDesktopWidgets) break;
            list.push_back(DesktopWidgetItem::fromJson(entry, darkDefault));
        }
        store.syncToRaw();
    }

    // Phase 4: Notifications, Mailbox, Reminders & AI Quota live runtime snapshot
    if (const auto* ns = statePayload.find("notificationState"); ns && ns->isObject()) {
        if (const auto* acc = ns->find("access"); acc && acc->isString()) {
            live.notificationAccess = acc->asString();
        }
        if (const auto* lst = ns->find("listening"); lst && lst->isBool()) {
            live.notificationListening = lst->asBool();
        }
        if (const auto* msg = ns->find("message"); msg && msg->isString()) {
            live.notificationStatusMessage = msg->asString();
        }
    }
    const auto* historyArr = statePayload.find("notificationHistory");
    if (!historyArr) {
        historyArr = statePayload.find("history");
    }
    if (historyArr && historyArr->isArray()) {
        live.notificationHistory.clear();
        for (const auto& entry : historyArr->asArray()) {
            if (!entry.isObject()) continue;
            auto item = NotificationHistoryItem::fromJson(entry);
            if (!item.id.empty() || !item.title.empty()) {
                live.notificationHistory.push_back(std::move(item));
            }
        }
        live.unreadNotificationCount = countUnreadInboxItems(live.notificationHistory);
    }
    if (const auto* unread = statePayload.find("unreadNotificationCount"); unread && unread->isNumber()) {
        live.unreadNotificationCount = std::max(0, static_cast<int>(unread->asNumber()));
    } else if (const auto* unreadShort = statePayload.find("unreadCount"); unreadShort && unreadShort->isNumber()) {
        live.unreadNotificationCount = std::max(0, static_cast<int>(unreadShort->asNumber()));
    }
    if (const auto* hyd = statePayload.find("hydrationToday"); hyd && hyd->isObject()) {
        if (const auto* ml = hyd->find("drankMl"); ml && ml->isNumber()) {
            live.hydrationDrankMl = std::max(0, static_cast<int>(ml->asNumber()));
        }
    }
    if (const auto* rp = statePayload.find("reminderPlugins"); rp && rp->isObject()) {
        store.settings().reminderPlugins = ReminderPluginConfig::fromJson(*rp, store.settings().reminderPlugins);
        store.syncToRaw();
    }
    if (const auto* quota = statePayload.find("aiQuota"); quota && quota->isObject()) {
        if (const auto* qSettings = quota->find("settings"); qSettings && qSettings->isObject()) {
            store.settings().aiQuotaMonitor =
                AiQuotaMonitorSettings::fromJson(*qSettings, store.settings().aiQuotaMonitor);
            store.syncToRaw();
        }
        const auto* readings = quota->find("readings");
        if (!readings) {
            readings = quota->find("items");
        }
        if (readings && readings->isArray()) {
            live.aiQuotaReadings.clear();
            for (const auto& entry : readings->asArray()) {
                if (!entry.isObject()) continue;
                live.aiQuotaReadings.push_back(AiQuotaReading::fromJson(entry));
            }
        }
    }
    if (const auto* aiSess = statePayload.find("aiSessions"); aiSess && aiSess->isObject()) {
        if (const auto* sSettings = aiSess->find("settings"); sSettings && sSettings->isObject()) {
            store.settings().aiSessionMonitor =
                AiSessionMonitorSettings::fromJson(*sSettings, store.settings().aiSessionMonitor);
            store.syncToRaw();
        }
        if (const auto* wp = aiSess->find("watchPath"); wp && wp->isString()) {
            live.aiSessionWatchPath = wp->asString();
        }
        if (const auto* list = aiSess->find("sessions"); list && list->isArray()) {
            live.aiSessions.clear();
            for (const auto& entry : list->asArray()) {
                if (!entry.isObject()) continue;
                auto item = AiSessionItem::fromJson(entry);
                if (!item.id.empty()) {
                    live.aiSessions.push_back(std::move(item));
                }
            }
        }
        if (const auto* recent = aiSess->find("recentApprovals"); recent && recent->isArray()) {
            live.aiSessionRecentApprovals.clear();
            for (const auto& entry : recent->asArray()) {
                if (!entry.isObject()) continue;
                auto rec = AiApprovalRecord::fromJson(entry);
                if (!rec.sessionId.empty() || !rec.approvalId.empty()) {
                    live.aiSessionRecentApprovals.push_back(std::move(rec));
                }
            }
        }
        if (const auto* sum = aiSess->find("summary"); sum && sum->isObject()) {
            if (const auto* v = sum->find("activeCount"); v && v->isNumber()) {
                live.aiSessionActiveCount = std::max(0, static_cast<int>(v->asNumber()));
            }
            if (const auto* v = sum->find("awaitingApprovalCount"); v && v->isNumber()) {
                live.aiSessionApprovalCount = std::max(0, static_cast<int>(v->asNumber()));
            }
            if (const auto* v = sum->find("unreadCount"); v && v->isNumber()) {
                live.aiSessionUnreadCount = std::max(0, static_cast<int>(v->asNumber()));
            }
            std::uint64_t inTok = 0;
            std::uint64_t outTok = 0;
            if (const auto* v = sum->find("totalInputTokens"); v && v->isNumber()) {
                inTok = static_cast<std::uint64_t>(std::max(0.0, v->asNumber()));
            }
            if (const auto* v = sum->find("totalOutputTokens"); v && v->isNumber()) {
                outTok = static_cast<std::uint64_t>(std::max(0.0, v->asNumber()));
            }
            live.aiSessionTotalTokens = inTok + outTok;
        }
    }

    if (const auto* imAgg = statePayload.find("imAggregator"); imAgg && imAgg->isObject()) {
        if (const auto* imCfg = imAgg->find("settings"); imCfg && imCfg->isObject()) {
            store.settings().imAggregator = ImAggregatorSettings::fromJson(*imCfg, store.settings().imAggregator);
            store.syncToRaw();
        }
        if (const auto* convs = imAgg->find("conversations"); convs && convs->isArray()) {
            live.imConversations.clear();
            for (const auto& entry : convs->asArray()) {
                if (!entry.isObject()) continue;
                auto item = ImConversationItem::fromJson(entry);
                if (!item.id.empty()) {
                    live.imConversations.push_back(std::move(item));
                }
            }
        }
        if (const auto* sum = imAgg->find("summary"); sum && sum->isObject()) {
            if (const auto* v = sum->find("totalUnread"); v && v->isNumber()) {
                live.imTotalUnread = std::max(0, static_cast<int>(v->asNumber()));
            }
            if (const auto* v = sum->find("wechatUnread"); v && v->isNumber()) {
                live.imWechatUnread = std::max(0, static_cast<int>(v->asNumber()));
            }
            if (const auto* v = sum->find("qqUnread"); v && v->isNumber()) {
                live.imQqUnread = std::max(0, static_cast<int>(v->asNumber()));
            }
            if (const auto* v = sum->find("dingTalkUnread"); v && v->isNumber()) {
                live.imDingTalkUnread = std::max(0, static_cast<int>(v->asNumber()));
            }
            if (const auto* v = sum->find("feishuUnread"); v && v->isNumber()) {
                live.imFeishuUnread = std::max(0, static_cast<int>(v->asNumber()));
            }
            if (const auto* v = sum->find("discordUnread"); v && v->isNumber()) {
                live.imDiscordUnread = std::max(0, static_cast<int>(v->asNumber()));
            }
            if (const auto* v = sum->find("telegramUnread"); v && v->isNumber()) {
                live.imTelegramUnread = std::max(0, static_cast<int>(v->asNumber()));
            }
        }
    }

    // Phase 5: System, Hotkeys & Updates live runtime snapshot
    if (const auto* v = statePayload.find("bundleVersion"); v && v->isString() && !v->asString().empty()) {
        live.version = v->asString();
    }
    if (const auto* v = statePayload.find("quickHotkeyActive"); v && v->isBool()) {
        live.quickHotkeyActive = v->asBool();
        live.quickHotkeyActiveKnown = true;
    }
    if (const auto* v = statePayload.find("islandExpandHotkeyActive"); v && v->isBool()) {
        live.islandExpandHotkeyActive = v->asBool();
        live.islandExpandHotkeyActiveKnown = true;
    }
    if (const auto* v = statePayload.find("islandToggleVisibleHotkeyActive"); v && v->isBool()) {
        live.islandToggleVisibleHotkeyActive = v->asBool();
        live.islandToggleVisibleHotkeyActiveKnown = true;
    }
    if (const auto* v = statePayload.find("islandCycleHotkeyActive"); v && v->isBool()) {
        live.islandCycleHotkeyActive = v->asBool();
        live.islandCycleHotkeyActiveKnown = true;
    }
    if (const auto* v = statePayload.find("clipboardHotkeyActive"); v && v->isBool()) {
        live.clipboardHotkeyActive = v->asBool();
        live.clipboardHotkeyActiveKnown = true;
    }
    if (const auto* v = statePayload.find("clipboardHotkeyError"); v && v->isString()) {
        live.clipboardHotkeyError = v->asString();
    } else if (const auto* vNull = statePayload.find("clipboardHotkeyError"); vNull && vNull->isNull()) {
        live.clipboardHotkeyError.clear();
    }
    if (const auto* v = statePayload.find("settingsDark"); v && v->isBool()) {
        live.settingsDark = v->asBool();
        live.settingsDarkKnown = true;
    }
    if (const auto* v = statePayload.find("updateChannel"); v && v->isString() && !v->asString().empty()) {
        store.settings().updateChannel = normalizeUpdateChannel(v->asString());
        store.syncToRaw();
    }
    if (const auto* v = statePayload.find("updateSource"); v && v->isString() && !v->asString().empty()) {
        store.settings().updateSource = normalizeUpdateSource(v->asString());
        store.syncToRaw();
    }
    if (const auto* su = statePayload.find("softwareUpdate"); su && su->isObject()) {
        live.softwareUpdate = SoftwareUpdateState::fromJson(*su, live.softwareUpdate);
    }
    if (const auto* rn = statePayload.find("releaseNotes"); rn && rn->isString() && !rn->asString().empty()) {
        live.softwareUpdate.releaseNotes = rn->asString();
        if (const auto* ver = statePayload.find("version");
            ver && ver->isString() && !ver->asString().empty() && live.softwareUpdate.version.empty()) {
            live.softwareUpdate.version = ver->asString();
        }
    }
    const auto* gp = statePayload.find("gesturePractice");
    if (!gp) {
        gp = statePayload.find("practice");
    }
    if (gp && gp->isObject()) {
        GesturePracticeLiveState next{};
        if (const auto* id = gp->find("id"); id && id->isString()) {
            next.id = id->asString();
        }
        if (const auto* idx = gp->find("index"); idx && idx->isNumber()) {
            next.index = std::max(0, static_cast<int>(idx->asNumber()));
        }
        if (const auto* tot = gp->find("total"); tot && tot->isNumber()) {
            next.total = std::max(0, static_cast<int>(tot->asNumber()));
        }
        if (const auto* stp = gp->find("step"); stp && stp->isString()) {
            next.step = stp->asString();
        }
        next.active = !next.id.empty() && next.total > 0;
        live.gesturePractice = std::move(next);
    } else if (statePayload.find("settings") != nullptr) {
        // Full `state` snapshot omits `gesturePractice` when no practice session is active.
        live.gesturePractice = GesturePracticeLiveState{};
    }
    if (const auto* p = statePayload.find("path"); p && p->isString() && !p->asString().empty()) {
        live.lastDiagnosticsPath = p->asString();
    }

    // Step 5: Multi-monitor & lightweight plugin cards snapshot
    if (const auto* mm = statePayload.find("multiMonitor"); mm && mm->isObject()) {
        store.settings().multiMonitor = MultiMonitorSettings::fromJson(*mm, store.settings().multiMonitor);
        store.syncToRaw();
        if (const auto* pri = mm->find("primaryMonitorId"); pri && pri->isString()) {
            live.multiMonitorPrimaryId = pri->asString();
        }
        if (const auto* act = mm->find("activeMonitorId"); act && act->isString()) {
            live.multiMonitorActiveId = act->asString();
        }
        if (const auto* insts = mm->find("instances"); insts && insts->isArray()) {
            int visibleCount = 0;
            for (const auto& entry : insts->asArray()) {
                if (entry.isObject()) {
                    const auto* vis = entry.find("visible");
                    if (!vis || !vis->isBool() || vis->asBool()) ++visibleCount;
                }
            }
            live.multiMonitorActiveInstanceCount = visibleCount;
        }
    }
    if (const auto* pc = statePayload.find("pluginCards"); pc && pc->isObject()) {
        if (const auto* dir = pc->find("pluginsDir"); dir && dir->isString()) {
            live.pluginsDirectory = dir->asString();
        }
        if (const auto* plist = pc->find("plugins"); plist && plist->isArray()) {
            live.pluginManifests.clear();
            for (const auto& entry : plist->asArray()) {
                if (!entry.isObject()) continue;
                auto item = PluginCardManifestItem::fromJson(entry);
                if (!item.id.empty()) {
                    store.settings().plugins.setEnabled(item.id, item.enabled);
                    live.pluginManifests.push_back(std::move(item));
                }
            }
            store.syncToRaw();
        }
        if (const auto* clist = pc->find("cards"); clist && clist->isArray()) {
            live.activePluginCards.clear();
            for (const auto& entry : clist->asArray()) {
                if (!entry.isObject()) continue;
                auto card = PluginCardRuntimeItem::fromJson(entry);
                if (!card.pluginId.empty() && !card.cardId.empty()) {
                    live.activePluginCards.push_back(std::move(card));
                }
            }
        }
    }

    // Step 6: Clipboard history, File Shelf & Unified Unread Inbox live snapshot
    if (const auto* cb = statePayload.find("clipboard"); cb && cb->isObject()) {
        live.clipboard = ClipboardLiveState::fromJson(*cb);
        auto& ccfg = store.settings().clipboard;
        if (const auto* v = cb->find("enabled"); v && v->isBool()) ccfg.enabled = v->asBool();
        if (const auto* v = cb->find("paused"); v && v->isBool()) ccfg.paused = v->asBool();
        if (const auto* v = cb->find("autoPaste"); v && v->isBool()) ccfg.autoPaste = v->asBool();
        if (const auto* v = cb->find("ignoreSensitive"); v && v->isBool()) ccfg.ignoreSensitive = v->asBool();
        if (const auto* v = cb->find("historyLimit"); v && v->isNumber()) {
            ccfg.historyLimit = static_cast<int>(v->asNumber());
        }
        if (const auto* v = cb->find("hotkey"); v && v->isString()) {
            ccfg.hotkey = v->asString();
            store.settings().hotkeys.clipboard = ccfg.hotkey;
        }
        if (const auto* arr = cb->find("excludedApps"); arr && arr->isArray()) {
            ccfg.excludedApps.clear();
            for (const auto& item : arr->asArray()) {
                if (item.isString() && !item.asString().empty()) ccfg.excludedApps.push_back(item.asString());
            }
        }
        store.syncToRaw();
    } else {
        if (const auto* v = statePayload.find("clipboardCount"); v && v->isNumber()) {
            live.clipboard.totalCount = std::max(0, static_cast<int>(v->asNumber()));
        }
        if (const auto* v = statePayload.find("clipboardPinnedCount"); v && v->isNumber()) {
            live.clipboard.pinnedCount = std::max(0, static_cast<int>(v->asNumber()));
        }
        if (const auto* v = statePayload.find("clipboardPaused"); v && v->isBool()) {
            live.clipboard.paused = v->asBool();
        }
    }

    if (const auto* sh = statePayload.find("shelf"); sh && sh->isObject()) {
        live.fileShelf = FileShelfLiveState::fromJson(*sh);
        store.settings().fileShelf = FileShelfSettings::fromJson(*sh, store.settings().fileShelf);
        store.syncToRaw();
    }

    if (const auto* inbox = statePayload.find("unreadInbox"); inbox && inbox->isObject()) {
        live.unreadInbox = UnreadInboxLiveState::fromJson(*inbox);
        store.settings().unreadInbox = UnreadInboxSettings::fromJson(*inbox, store.settings().unreadInbox);
        store.syncToRaw();
    }

    if (const auto* cal = statePayload.find("calendarSync"); cal && cal->isObject()) {
        live.calendarSync = CalendarSyncLiveState::fromJson(*cal);
        store.settings().calendarSync = CalendarSyncSettings::fromJson(*cal, store.settings().calendarSync);
        store.syncToRaw();
    }

    if (const auto* timers = statePayload.find("timers"); timers && timers->isArray()) {
        const JsonValue* chosen = nullptr;
        for (const auto& entry : timers->asArray()) {
            if (!entry.isObject()) continue;
            if (!chosen) chosen = &entry;
            if (const auto* mode = entry.find("mode"); mode && mode->isString() && mode->asString() == "pomodoro") {
                chosen = &entry;
                if (const auto* run = entry.find("running"); run && run->isBool() && run->asBool()) {
                    break;
                }
            }
        }
        if (chosen) {
            FocusTimerLiveState ft = live.focusTimer;
            if (const auto* v = chosen->find("id"); v && v->isString()) ft.id = v->asString();
            if (const auto* v = chosen->find("mode"); v && v->isString()) ft.mode = v->asString();
            if (const auto* v = chosen->find("name"); v && v->isString()) ft.name = v->asString();
            if (const auto* v = chosen->find("phase"); v && v->isString()) ft.phase = v->asString();
            if (const auto* v = chosen->find("round"); v && v->isNumber())
                ft.round = std::max(1, static_cast<int>(v->asNumber()));
            if (const auto* v = chosen->find("rounds"); v && v->isNumber())
                ft.rounds = std::max(1, static_cast<int>(v->asNumber()));
            if (const auto* v = chosen->find("focus"); v && v->isNumber())
                ft.focusSeconds = std::max(60, static_cast<int>(v->asNumber()));
            if (const auto* v = chosen->find("rest"); v && v->isNumber())
                ft.restSeconds = std::max(60, static_cast<int>(v->asNumber()));
            if (const auto* v = chosen->find("duration"); v && v->isNumber())
                ft.durationSeconds = std::max(60, static_cast<int>(v->asNumber()));
            if (const auto* v = chosen->find("elapsedMs"); v && v->isNumber())
                ft.elapsedMs = std::max(0.0, v->asNumber());
            if (const auto* v = chosen->find("running"); v && v->isBool()) ft.running = v->asBool();
            if (const auto* v = chosen->find("finished"); v && v->isBool()) ft.finished = v->asBool();
            live.focusTimer = std::move(ft);
        } else {
            live.focusTimer.id.clear();
            live.focusTimer.running = false;
            live.focusTimer.finished = false;
            live.focusTimer.elapsedMs = 0.0;
        }
    }
    if (const auto* fs = statePayload.find("focusStats"); fs && fs->isObject()) {
        if (const auto* v = fs->find("todayMs"); v && v->isNumber()) {
            live.focusTimer.todayFocusMs = std::max(0.0, v->asNumber());
        }
    }

    // Persistent Mode Plan A live telemetry & configuration snapshot
    if (const auto* v = statePayload.find("residentCpu"); v && v->isNumber()) {
        live.residentCpu = std::clamp(v->asNumber(), 0.0, 100.0);
    }
    if (const auto* v = statePayload.find("residentCpuFreqGhz"); v && v->isNumber()) {
        live.residentCpuFreqGhz = std::max(0.0, v->asNumber());
    }
    if (const auto* v = statePayload.find("residentGpu"); v && v->isNumber()) {
        live.residentGpu = std::clamp(v->asNumber(), 0.0, 100.0);
    }
    if (const auto* v = statePayload.find("residentGpuVramGib"); v && v->isNumber()) {
        live.residentGpuVramGib = std::max(0.0, v->asNumber());
    }
    if (const auto* v = statePayload.find("residentMem"); v && v->isNumber()) {
        live.residentMem = std::clamp(v->asNumber(), 0.0, 100.0);
    }
    if (const auto* v = statePayload.find("residentMemUsedGib"); v && v->isNumber()) {
        live.residentMemUsedGib = std::max(0.0, v->asNumber());
    }
    if (const auto* v = statePayload.find("residentNetTxKbps"); v && v->isNumber()) {
        live.residentNetTxKbps = std::max(0.0, v->asNumber());
    }
    if (const auto* v = statePayload.find("residentNetRxKbps"); v && v->isNumber()) {
        live.residentNetRxKbps = std::max(0.0, v->asNumber());
    }
    if (const auto* v = statePayload.find("residentWeatherTemp"); v && v->isNumber()) {
        live.residentWeatherTemp = v->asNumber();
    }
    if (const auto* v = statePayload.find("residentMicMuted"); v && v->isBool()) {
        live.residentMicMuted = v->asBool();
    }
    if (const auto* per = statePayload.find("persistent"); per && per->isObject()) {
        store.settings().persistent = PersistentBarSettings::fromJson(*per, store.settings().persistent);
        store.syncToRaw();
    }
}

std::string encodeSetMultiMonitorConfigRequest(const MultiMonitorSettings& cfg) {
    return encodeV1Request("setMultiMonitorConfig", cfg.toJson());
}

std::string encodeSetMonitorPolicyRequest(const MonitorIslandPolicyItem& policy) {
    return encodeV1Request("setMonitorPolicy", policy.toJson());
}

std::string encodeSetPluginEnabledRequest(std::string_view pluginId, bool enabled) {
    JsonValue val = JsonValue::object();
    val.set("pluginId", std::string(pluginId));
    val.set("enabled", enabled);
    return encodeV1Request("setPluginEnabled", val);
}

std::string encodeReloadPluginsRequest() {
    return encodeV1Request("reloadPlugins", JsonValue(nullptr));
}

std::string encodePushPluginCardRequest(const PluginCardRuntimeItem& card, int ttlSeconds) {
    JsonValue val = JsonValue::object();
    val.set("pluginId", card.pluginId);
    val.set("cardId", card.cardId);
    val.set("title", card.title);
    val.set("subtitle", card.subtitle);
    val.set("badge", card.badge);
    if (card.progress >= 0.0) val.set("progress", card.progress);
    if (!card.accentColor.empty()) val.set("accentColor", card.accentColor);
    if (!card.compactText.empty()) val.set("compactText", card.compactText);
    val.set("ttlSeconds", ttlSeconds);
    if (!card.actions.empty()) {
        JsonArray acts;
        for (const auto& act : card.actions) {
            acts.push_back(act.toJson());
        }
        val.set("actions", JsonValue(std::move(acts)));
    }
    return encodeV1Request("pushPluginCard", val);
}

std::string encodeRemovePluginCardRequest(std::string_view pluginId, std::string_view cardId) {
    JsonValue val = JsonValue::object();
    val.set("pluginId", std::string(pluginId));
    val.set("cardId", std::string(cardId));
    return encodeV1Request("removePluginCard", val);
}

std::string encodeGetClipboardStateRequest(std::string_view query) {
    JsonValue val = JsonValue::object();
    if (!query.empty()) val.set("query", std::string(query));
    return encodeV1Request("getClipboardState", val);
}

std::string encodeSetClipboardConfigRequest(const ClipboardSettings& cfg) {
    return encodeV1Request("setClipboardConfig", cfg.toConfigPayload());
}

std::string encodePinClipboardItemRequest(std::string_view id, std::optional<bool> pinned) {
    JsonValue val = JsonValue::object();
    val.set("id", std::string(id));
    if (pinned.has_value()) val.set("pinned", *pinned);
    return encodeV1Request("pinClipboardItem", val);
}

std::string encodeDeleteClipboardItemRequest(std::string_view id) {
    JsonValue val = JsonValue::object();
    val.set("id", std::string(id));
    return encodeV1Request("deleteClipboardItem", val);
}

std::string encodeClearClipboardHistoryRequest(bool includePinned) {
    JsonValue val = JsonValue::object();
    val.set("includePinned", includePinned);
    return encodeV1Request("clearClipboardHistory", val);
}

std::string encodePasteClipboardItemRequest(std::string_view id, bool autoPaste) {
    JsonValue val = JsonValue::object();
    val.set("id", std::string(id));
    val.set("autoPaste", autoPaste);
    return encodeV1Request("pasteClipboardItem", val);
}

std::string encodeGetShelfStateRequest() {
    return encodeV1Request("getShelfState", JsonValue(nullptr));
}

std::string encodeSetShelfConfigRequest(const FileShelfSettings& cfg) {
    return encodeV1Request("setShelfConfig", cfg.toJson());
}

std::string encodeShelfRemoveRequest(std::string_view id) {
    JsonValue val = JsonValue::object();
    val.set("id", std::string(id));
    return encodeV1Request("shelfRemove", val);
}

std::string encodeShelfClearRequest() {
    return encodeV1Request("shelfClear", JsonValue(nullptr));
}

std::string encodeShelfOpenFolderRequest(std::string_view id) {
    JsonValue val = JsonValue::object();
    val.set("id", std::string(id));
    return encodeV1Request("shelfOpenFolder", val);
}

std::string encodeShelfCopyPathsRequest(std::string_view id) {
    JsonValue val = JsonValue::object();
    if (!id.empty()) val.set("id", std::string(id));
    return encodeV1Request("shelfCopyPaths", val);
}

std::string encodeGetUnreadInboxStateRequest(std::string_view source) {
    JsonValue val = JsonValue::object();
    val.set("source", std::string(source.empty() ? "all" : source));
    return encodeV1Request("getUnreadInboxState", val);
}

std::string encodeSetUnreadInboxConfigRequest(const UnreadInboxSettings& cfg) {
    return encodeV1Request("setUnreadInboxConfig", cfg.toJson());
}

std::string encodeInboxMarkReadRequest(std::string_view id) {
    JsonValue val = JsonValue::object();
    val.set("id", std::string(id));
    return encodeV1Request("inboxMarkRead", val);
}

std::string encodeInboxMarkSourceReadRequest(std::string_view source) {
    JsonValue val = JsonValue::object();
    val.set("source", std::string(source.empty() ? "all" : source));
    return encodeV1Request("inboxMarkSourceRead", val);
}

std::string encodeInboxMarkAllReadRequest() {
    return encodeV1Request("inboxMarkAllRead", JsonValue(nullptr));
}

std::string encodeInboxClearReadRequest() {
    return encodeV1Request("inboxClearRead", JsonValue(nullptr));
}

std::string encodeGetCalendarStateRequest() {
    return encodeV1Request("getCalendarState", JsonValue(nullptr));
}

std::string encodeSetCalendarConfigRequest(const CalendarSyncSettings& cfg) {
    return encodeV1Request("setCalendarConfig", cfg.toJson());
}

std::string encodeAddCalendarSourceRequest(const CalendarSourceItem& src) {
    return encodeV1Request("addCalendarSource", src.toConfigJson());
}

std::string encodeRemoveCalendarSourceRequest(std::string_view sourceId) {
    JsonValue val = JsonValue::object();
    val.set("id", std::string(sourceId));
    return encodeV1Request("removeCalendarSource", val);
}

std::string encodeSetCalendarSourceEnabledRequest(std::string_view sourceId, bool enabled) {
    JsonValue val = JsonValue::object();
    val.set("id", std::string(sourceId));
    val.set("enabled", enabled);
    return encodeV1Request("setCalendarSourceEnabled", val);
}

std::string encodeSyncCalendarNowRequest() {
    return encodeV1Request("syncCalendarNow", JsonValue(nullptr));
}

std::string encodeDismissCalendarReminderRequest(std::string_view eventId, int snoozeSeconds) {
    JsonValue val = JsonValue::object();
    val.set("eventId", std::string(eventId));
    val.set("snoozeSeconds", snoozeSeconds);
    return encodeV1Request("dismissCalendarReminder", val);
}

std::string encodeJoinCalendarMeetingRequest(std::string_view eventId, std::string_view url) {
    JsonValue val = JsonValue::object();
    if (!eventId.empty()) val.set("eventId", std::string(eventId));
    if (!url.empty()) val.set("url", std::string(url));
    return encodeV1Request("joinCalendarMeeting", val);
}

IpcClient::IpcClient(std::string pipeName) : pipeName_(resolvePipeName(pipeName)) {}

IpcResponse IpcClient::sendCommand(std::string_view command, const JsonValue& value) const {
    const bool readOnly = (command == "state" || command == "ping");
    return sendCommandWithOptions(command, value, readOnly ? 3 : 1, 120);
}

IpcResponse IpcClient::sendCommandWithOptions(std::string_view command, const JsonValue& value, int maxAttempts,
                                              int waitTimeoutMs) const {
#ifdef _WIN32
    const auto fullPathUtf8 = pipePath();
    const std::wstring fullPath = island::utf8ToWide(fullPathUtf8);
    if (fullPath.empty()) {
        return {false, "Failed to convert pipe path", JsonValue::object()};
    }

    const int attempts = std::max(1, maxAttempts);
    const DWORD waitMs = static_cast<DWORD>(std::max(1, waitTimeoutMs));
    const std::string requestLine = encodeV1Request(command, value);

    for (int attempt = 0; attempt < attempts; ++attempt) {
        if (attempt > 0) Sleep(80);
        if (!WaitNamedPipeW(fullPath.c_str(), waitMs)) {
            continue;
        }
        HANDLE pipe = CreateFileW(fullPath.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                  FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
        if (pipe == INVALID_HANDLE_VALUE) {
            continue;
        }

        auto closePipe = [&]() {
            if (pipe != INVALID_HANDLE_VALUE) {
                CloseHandle(pipe);
                pipe = INVALID_HANDLE_VALUE;
            }
        };

        HANDLE evt = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!evt) {
            closePipe();
            continue;
        }

        auto waitIo = [&](OVERLAPPED& ov, DWORD timeoutMs, DWORD& transferred) -> bool {
            const DWORD waitRes = WaitForSingleObject(evt, timeoutMs);
            if (waitRes != WAIT_OBJECT_0) {
                CancelIoEx(pipe, &ov);
                GetOverlappedResult(pipe, &ov, &transferred, TRUE);
                return false;
            }
            return GetOverlappedResult(pipe, &ov, &transferred, FALSE) != FALSE;
        };

        OVERLAPPED ovWrite{};
        ovWrite.hEvent = evt;
        DWORD written = 0;
        BOOL writeOk = WriteFile(pipe, requestLine.data(), static_cast<DWORD>(requestLine.size()), &written, &ovWrite);
        if (!writeOk && GetLastError() == ERROR_IO_PENDING) {
            writeOk = waitIo(ovWrite, 2000, written);
        }
        if (!writeOk || written != requestLine.size()) {
            CloseHandle(evt);
            closePipe();
            continue;
        }

        std::string reply;
        char chunk[4096];
        const ULONGLONG deadline = GetTickCount64() + 3000;
        while (reply.size() < 262144 && GetTickCount64() < deadline) {
            ResetEvent(evt);
            OVERLAPPED ovRead{};
            ovRead.hEvent = evt;
            DWORD readBytes = 0;
            BOOL readOk = ReadFile(pipe, chunk, sizeof(chunk), &readBytes, &ovRead);
            if (!readOk && GetLastError() == ERROR_IO_PENDING) {
                const ULONGLONG now = GetTickCount64();
                const DWORD rem = (deadline > now) ? static_cast<DWORD>(deadline - now) : 0;
                readOk = waitIo(ovRead, rem, readBytes);
            }
            if (!readOk || readBytes == 0) break;
            reply.append(chunk, readBytes);
            if (reply.contains('\n')) break;
        }

        CloseHandle(evt);
        closePipe();
        if (!reply.empty()) {
            return decodeV1Response(reply);
        }
    }
    return {false, "灵动岛未连接，当前处于离线模式", JsonValue::object(), true};
#else
    (void)command;
    (void)value;
    (void)maxAttempts;
    (void)waitTimeoutMs;
    return {false, "Named pipe IPC is only available on Windows", JsonValue::object(), true};
#endif
}

IpcResponse IpcClient::fetchState(IslandLiveSnapshot& live, SettingsStore& store) const {
    auto resp = sendCommand("state", JsonValue(nullptr));
    if (resp.success) {
        applyStateSnapshot(resp.payload, live, store);
    } else {
        live.connected = false;
    }
    return resp;
}

IpcResponse IpcClient::updateSetting(std::string_view key, const JsonValue& value) const {
    JsonValue payload = JsonValue::object();
    payload.set("key", std::string(key));
    payload.set("value", value);
    return sendCommand("update", payload);
}

IpcResponse IpcClient::addWidget(const DesktopWidgetItem& widget) const {
    return sendCommand("widgetAdd", widget.toJson());
}

IpcResponse IpcClient::updateWidget(const DesktopWidgetItem& widget) const {
    return sendCommand("widgetUpdate", widget.toJson());
}

IpcResponse IpcClient::removeWidget(std::string_view widgetId) const {
    JsonValue payload = JsonValue::object();
    payload.set("id", std::string(widgetId));
    return sendCommand("widgetRemove", payload);
}

} // namespace dotisle::cc
