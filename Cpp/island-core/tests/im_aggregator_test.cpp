#include "im_aggregator.h"
#include "music.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace {

int gFailures = 0;

void checkImpl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] im_aggregator_test.cpp:%d: %s\n", line, expr);
        ++gFailures;
    }
}

#define CHECK(expr) checkImpl(static_cast<bool>(expr), #expr, __LINE__)

using namespace island::im_aggregator;
using namespace island::ai_session;

class MockWindowProbe final : public IWindowSystemProbe {
public:
    std::vector<WindowCandidateInfo> windows;
    bool activateOk = true;
    std::string activateError;
    uint64_t lastActivatedHwnd = 0;
    bool lastRestore = false;

    std::optional<WindowCandidateInfo> inspectHwnd(uint64_t hwnd) const override {
        for (const auto& w : windows) {
            if (w.hwnd == hwnd) return w;
        }
        return std::nullopt;
    }

    std::vector<WindowCandidateInfo> enumerateTopLevelWindows() const override { return windows; }

    uint32_t queryParentPid(uint32_t) const override { return 0; }

    bool activateWindow(uint64_t hwnd, bool restoreIfMinimized, std::string& outError) override {
        lastActivatedHwnd = hwnd;
        lastRestore = restoreIfMinimized;
        if (!activateOk) {
            outError = activateError.empty() ? "激活失败" : activateError;
            return false;
        }
        return true;
    }
};

void testSourceIdentification() {
    // 微信
    CHECK(identifySource("WeChat", "", "") == ImSource::WeChat);
    CHECK(identifySource("", "微信", "") == ImSource::WeChat);
    CHECK(identifySource("", "", "C:\\Program Files\\Tencent\\WeChat\\WeChat.exe") == ImSource::WeChat);
    CHECK(identifySource("", "", "Weixin.exe") == ImSource::WeChat);
    CHECK(identifySource("Tencent.WeChat_8wekyb3d8bbwe!App", "微信", "") == ImSource::WeChat);

    // QQ
    CHECK(identifySource("QQ", "", "") == ImSource::QQ);
    CHECK(identifySource("QQNT", "QQ", "") == ImSource::QQ);
    CHECK(identifySource("Tencent.QQ_123!App", "", "") == ImSource::QQ);
    CHECK(identifySource("", "", "QQNT.exe") == ImSource::QQ);
    CHECK(identifySource("", "", "TIM.exe") == ImSource::QQ);

    // Discord
    CHECK(identifySource("com.squirrel.Discord.Discord", "Discord", "") == ImSource::Discord);
    CHECK(identifySource("", "", "Discord.exe") == ImSource::Discord);
    CHECK(identifySource("", "", "DiscordCanary.exe") == ImSource::Discord);

    // Telegram
    CHECK(identifySource("org.telegram.desktop", "Telegram Desktop", "") == ImSource::Telegram);
    CHECK(identifySource("", "电报", "") == ImSource::Telegram);
    CHECK(identifySource("", "", "Telegram.exe") == ImSource::Telegram);

    // 排除非目标 IM 或误判应用
    CHECK(identifySource("WXWork", "企业微信", "WXWork.exe") == ImSource::Unknown);
    CHECK(identifySource("QQMusic", "QQ音乐", "QQMusic.exe") == ImSource::Unknown);
    CHECK(identifySource("QQBrowser", "QQ浏览器", "QQBrowser.exe") == ImSource::Unknown);
    CHECK(identifySource("Microsoft.Windows.Explorer", "资源管理器", "explorer.exe") == ImSource::Unknown);
}

void testGroupingUnreadAndBurstMerge() {
    ImAggregator agg;
    ImAggregatorConfig cfg{};
    cfg.mergeWindowSeconds = 10;
    cfg.privacyMode = false;
    agg.setConfig(cfg);

    // 第 1 条微信消息：张三 -> 弹出
    ImMessageInput m1{};
    m1.appId = "WeChat";
    m1.appName = "微信";
    m1.body = "张三 · 晚上一起吃饭吗？";
    m1.timestampSec = 1000;
    auto r1 = agg.ingest(m1);
    CHECK(r1.accepted);
    CHECK(r1.shouldPopup);
    CHECK(!r1.mergedInBurst);
    CHECK(r1.source == ImSource::WeChat);
    CHECK(r1.conversationUnread == 1);
    CHECK(r1.totalUnread == 1);

    // 3 秒后同一会话第 2 条消息 -> 落入防刷屏合并窗口，不重复弹出但未读 +1、预览更新
    ImMessageInput m2{};
    m2.appId = "WeChat";
    m2.appName = "微信";
    m2.conversation = "张三";
    m2.body = "我订好了七点的位置";
    m2.timestampSec = 1003;
    auto r2 = agg.ingest(m2);
    CHECK(r2.accepted);
    CHECK(!r2.shouldPopup);
    CHECK(r2.mergedInBurst);
    CHECK(r2.conversationId == r1.conversationId);
    CHECK(r2.conversationUnread == 2);
    CHECK(r2.totalUnread == 2);

    // 11 秒后同一会话第 3 条消息 -> 超过合并窗口，再次允许弹出
    ImMessageInput m3 = m2;
    m3.body = "到了叫我";
    m3.timestampSec = 1011;
    auto r3 = agg.ingest(m3);
    CHECK(r3.accepted);
    CHECK(r3.shouldPopup);
    CHECK(!r3.mergedInBurst);
    CHECK(r3.conversationUnread == 3);

    // 不同来源（Discord / QQ / Telegram）分别聚合
    ImMessageInput mQQ{};
    mQQ.appId = "QQNT";
    mQQ.conversation = "产品研发群";
    mQQ.body = "今晚发版确认";
    mQQ.timestampSec = 1012;
    CHECK(agg.ingest(mQQ).accepted);

    ImMessageInput mDiscord{};
    mDiscord.appId = "com.squirrel.Discord.Discord";
    mDiscord.conversation = "#general";
    mDiscord.body = "PR #105 ready for review";
    mDiscord.timestampSec = 1015;
    CHECK(agg.ingest(mDiscord).accepted);

    ImMessageInput mTg{};
    mTg.processName = "Telegram.exe";
    mTg.conversation = "Alice";
    mTg.body = "See you tomorrow";
    mTg.timestampSec = 1020;
    CHECK(agg.ingest(mTg).accepted);

    auto snap = agg.buildSnapshot();
    CHECK(snap.totalUnread == 6);
    CHECK(snap.unreadConversationCount == 4);
    CHECK(snap.wechatUnread == 3);
    CHECK(snap.qqUnread == 1);
    CHECK(snap.discordUnread == 1);
    CHECK(snap.telegramUnread == 1);
    CHECK(snap.conversations.size() == 4);
    // 按最新时间倒序，Telegram (1020) 排在最前
    CHECK(snap.conversations[0].source == ImSource::Telegram);
    CHECK(snap.conversations[0].conversation == "Alice");
    CHECK(snap.conversations[0].displayPreview == "See you tomorrow");
}

void testSourceFilteringAndPrivacyMode() {
    ImAggregator agg;
    ImAggregatorConfig cfg{};
    cfg.enabled = true;
    cfg.wechat = true;
    cfg.qq = false;
    cfg.discord = true;
    cfg.telegram = true;
    cfg.privacyMode = true;
    agg.setConfig(cfg);

    // QQ 已关闭 -> 拒绝进入聚合器
    ImMessageInput qqMsg{};
    qqMsg.appId = "QQNT";
    qqMsg.conversation = "好友A";
    qqMsg.body = "私密内容";
    qqMsg.timestampSec = 2000;
    CHECK(!agg.ingest(qqMsg).accepted);

    // 微信已开启 + 隐私模式 -> 正文被隐藏，仅展示未读数与隐私占位
    ImMessageInput wxMsg{};
    wxMsg.appId = "WeChat";
    wxMsg.conversation = "财务室";
    wxMsg.body = "银行卡验证码 952710";
    wxMsg.timestampSec = 2001;
    auto res = agg.ingest(wxMsg);
    CHECK(res.accepted);
    CHECK(res.displayPreview.find("952710") == std::string::npos);
    CHECK(res.displayPreview.find("隐私保护") != std::string::npos);

    auto snapPrivacy = agg.buildSnapshot();
    CHECK(snapPrivacy.privacyMode);
    CHECK(snapPrivacy.conversations.size() == 1);
    CHECK(snapPrivacy.conversations[0].displayPreview.find("952710") == std::string::npos);
    CHECK(snapPrivacy.conversations[0].latestPreview == "银行卡验证码 952710");

    // 关闭隐私模式后恢复原文展示
    cfg.privacyMode = false;
    agg.setConfig(cfg);
    auto snapNormal = agg.buildSnapshot();
    CHECK(!snapNormal.privacyMode);
    CHECK(snapNormal.conversations[0].displayPreview == "银行卡验证码 952710");

    // 总开关关闭后拒绝所有消息
    cfg.enabled = false;
    agg.setConfig(cfg);
    wxMsg.timestampSec = 2050;
    CHECK(!agg.ingest(wxMsg).accepted);
}

void testReadStateAndCleanup() {
    ImAggregator agg;
    ImMessageInput m1{};
    m1.source = ImSource::WeChat;
    m1.conversation = "会话1";
    m1.body = "消息1";
    m1.timestampSec = 3000;
    auto r1 = agg.ingest(m1);

    ImMessageInput m2{};
    m2.source = ImSource::Discord;
    m2.conversation = "会话2";
    m2.body = "消息2";
    m2.timestampSec = 3005;
    auto r2 = agg.ingest(m2);

    CHECK(agg.totalUnread() == 2);
    CHECK(agg.markConversationRead(r1.conversationId));
    CHECK(!agg.markConversationRead(r1.conversationId)); // 幂等
    CHECK(agg.totalUnread() == 1);

    // 未读优先排序：会话2 排在已读的 会话1 之前
    auto snap = agg.buildSnapshot();
    CHECK(snap.conversations.size() == 2);
    CHECK(snap.conversations[0].id == r2.conversationId);
    CHECK(snap.conversations[1].id == r1.conversationId);

    // 清理已读仅移除 会话1
    CHECK(agg.clearRead() == 1);
    CHECK(agg.conversationCount() == 1);
    CHECK(agg.totalUnread() == 1);

    // 全部已读
    CHECK(agg.markAllRead());
    CHECK(!agg.markAllRead());
    CHECK(agg.totalUnread() == 0);
    CHECK(agg.clearAll());
    CHECK(agg.conversationCount() == 0);
}

void testWindowFocusMock() {
    auto probe = std::make_shared<MockWindowProbe>();
    probe->windows = {
        WindowCandidateInfo{0x1001, 101, true, false, "微信", "WeChat"},
        WindowCandidateInfo{0x2002, 202, true, true, "Discord - #dev", "Discord"},
    };
    auto adapter = std::make_shared<CascadingWindowFocusAdapter>(probe);

    ImAggregator agg;
    agg.setWindowFocusAdapter(adapter);

    ImMessageInput mWx{};
    mWx.source = ImSource::WeChat;
    mWx.conversation = "张三";
    mWx.body = "在吗";
    mWx.timestampSec = 4000;
    auto rWx = agg.ingest(mWx);

    auto focusWx = agg.focusConversation(rWx.conversationId);
    CHECK(focusWx.success);
    CHECK(focusWx.matchedBy == WindowFocusMatch::ProcessName);
    CHECK(focusWx.focusedHwnd == 0x1001);
    CHECK(probe->lastActivatedHwnd == 0x1001);

    // 最小化窗口应携带 restoreIfMinimized = true
    ImMessageInput mDc{};
    mDc.source = ImSource::Discord;
    mDc.conversation = "#dev";
    mDc.body = "ping";
    mDc.timestampSec = 4001;
    auto rDc = agg.ingest(mDc);
    auto focusDc = agg.focusConversation(rDc.conversationId);
    CHECK(focusDc.success);
    CHECK(focusDc.focusedHwnd == 0x2002);
    CHECK(probe->lastRestore);

    // 未运行的 Telegram 窗口返回结构化错误
    auto focusTg = agg.focusSource(ImSource::Telegram);
    CHECK(!focusTg.success);
    CHECK(!focusTg.error.empty());

    // 未注入适配器时返回清晰错误
    ImAggregator noAdapter;
    auto focusNoAdapter = noAdapter.focusSource(ImSource::WeChat);
    CHECK(!focusNoAdapter.success);
    CHECK(focusNoAdapter.error.find("未初始化") != std::string::npos);
}

void testLosslessSettingsPersistence() {
    const auto uniqueTag = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto tempDir = std::filesystem::temp_directory_path() / ("dotisle-im-agg-test-" + uniqueTag);
    std::error_code ec;
    std::filesystem::create_directories(tempDir, ec);
    const auto settingsPath = tempDir / "settings.json";

    // 写入包含未知字段的初始 settings.json
    {
        std::ofstream out(settingsPath, std::ios::binary | std::ios::trunc);
        out << R"({
  "CustomUnknownFlag": true,
  "NestedExtra": {"alpha": 42, "path": "C:\\Users\\Demo\\DotIsle"},
  "ImAggregator": {
    "futureKey": "keep-me",
    "wechat": false
  }
})";
    }

    ImAggregatorConfig loaded{};
    CHECK(loadConfigFromSettingsJson(settingsPath, loaded));
    CHECK(loaded.enabled == true);
    CHECK(loaded.wechat == false);
    CHECK(loaded.qq == true);

    loaded.qq = false;
    loaded.discord = true;
    loaded.telegram = false;
    loaded.mergeWindowSeconds = 999; // 应被 clamp 至 300
    loaded.privacyMode = true;
    CHECK(saveConfigToSettingsJson(settingsPath, loaded));

    // 重新读取并验证未知字段完整保留
    ImAggregatorConfig reloaded{};
    CHECK(loadConfigFromSettingsJson(settingsPath, reloaded));
    CHECK(reloaded.wechat == false);
    CHECK(reloaded.qq == false);
    CHECK(reloaded.discord == true);
    CHECK(reloaded.telegram == false);
    CHECK(reloaded.mergeWindowSeconds == 300);
    CHECK(reloaded.privacyMode == true);

    std::ifstream in(settingsPath, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    const std::string raw = ss.str();
    CHECK(raw.find("\"CustomUnknownFlag\"") != std::string::npos);
    CHECK(raw.find("\"NestedExtra\"") != std::string::npos);
    CHECK(raw.find("\"futureKey\"") != std::string::npos);
    CHECK(raw.find("keep-me") != std::string::npos);

    std::filesystem::remove_all(tempDir, ec);
}

void testRowGeometryHitTest() {
    const auto gUnread = island::ActivityLayout::imRowGeometry(404.f, 0, true);
    CHECK(gUnread.readBox.width > 0.f);
    CHECK(gUnread.focusBox.width > 0.f);
    CHECK(gUnread.hitTest(gUnread.readBox.left + 4.f, gUnread.readBox.top + 4.f) ==
          island::ActivityLayout::ImRowAction::markRead);
    CHECK(gUnread.hitTest(gUnread.focusBox.left + 4.f, gUnread.focusBox.top + 4.f) ==
          island::ActivityLayout::ImRowAction::focus);
    CHECK(gUnread.hitTest(gUnread.rowBox.left + 8.f, gUnread.rowBox.top + 8.f) ==
          island::ActivityLayout::ImRowAction::focus);
    CHECK(gUnread.hitTest(0.f, 0.f) == island::ActivityLayout::ImRowAction::none);

    const auto gRead = island::ActivityLayout::imRowGeometry(404.f, 1, false);
    CHECK(gRead.readBox.width == 0.f);
    CHECK(gRead.focusBox.width > 0.f);
    CHECK(gRead.hitTest(gRead.focusBox.left + 4.f, gRead.focusBox.top + 4.f) ==
          island::ActivityLayout::ImRowAction::focus);
}

} // namespace

int main() {
    testSourceIdentification();
    testGroupingUnreadAndBurstMerge();
    testSourceFilteringAndPrivacyMode();
    testReadStateAndCleanup();
    testWindowFocusMock();
    testLosslessSettingsPersistence();
    testRowGeometryHitTest();

    if (gFailures != 0) {
        std::fprintf(stderr, "im_aggregator_test FAILED with %d failure(s)\n", gFailures);
        return 1;
    }
    std::printf("im_aggregator_test PASSED\n");
    return 0;
}
