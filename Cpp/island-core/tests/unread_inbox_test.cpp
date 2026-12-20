// Pure C++23 unit tests for unified UnreadInbox module + ImAggregator linkage
#include "unread_inbox.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

using namespace island::unread_inbox;
using namespace island::im_aggregator;
namespace fs = std::filesystem;

static int g_failures = 0;
#define CHECK(cond, msg)                                                                                               \
    do {                                                                                                               \
        if (!(cond)) {                                                                                                 \
            std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, msg);                                               \
            ++g_failures;                                                                                              \
        }                                                                                                              \
    } while (0)

namespace {
class MockFocusAdapter : public island::ai_session::IWindowFocusAdapter {
public:
    std::string lastProcessHint;
    island::ai_session::WindowFocusResult focusWindow(const island::ai_session::WindowFocusRequest& req) override {
        if (!req.processNames.empty()) lastProcessHint = req.processNames.front();
        island::ai_session::WindowFocusResult res{};
        res.success = true;
        res.matchedBy = island::ai_session::WindowFocusMatch::ProcessName;
        res.focusedPid = 4242;
        res.matchedTitle = "WeChat";
        return res;
    }
};
} // namespace

int main() {
    // 1. Multi-source ingestion, reverse chronological ordering, deduplication & source filtering
    {
        UnreadInbox inbox;
        auto idSys = inbox.ingest(
            InboxItemInput{InboxSource::System, "Windows", "系统更新", "准备重启", "sys:wu", "", 100, true});
        auto idMail = inbox.ingest(
            InboxItemInput{InboxSource::Mail, "Outlook", "验证码 849201", "请在 5 分钟内使用", "", "", 200, true});
        auto idPlugin = inbox.ingest(
            InboxItemInput{InboxSource::Plugin, "ci.watch", "构建完成", "main #412 通过", "ci:main", "", 300, true});
        CHECK(idSys.has_value() && idMail.has_value() && idPlugin.has_value(), "1. multi-source ingest succeeds");
        CHECK(inbox.totalUnread() == 3, "1. totalUnread is 3");

        // Duplicate dedupeKey collapses into existing entry and increments duplicateCount
        auto idPluginDup = inbox.ingest(
            InboxItemInput{InboxSource::Plugin, "ci.watch", "构建完成", "main #413 通过", "ci:main", "", 350, true});
        CHECK(idPluginDup.has_value() && *idPluginDup == *idPlugin, "1. dedupe collapses into same id");
        CHECK(inbox.totalCount() == 3, "1. totalCount remains 3 after dedupe");
        auto foundPlugin = inbox.find(*idPlugin);
        CHECK(foundPlugin.has_value() && foundPlugin->duplicateCount == 2 && foundPlugin->body == "main #413 通过",
              "1. duplicateCount incremented and body updated");

        auto snapAll = inbox.buildSnapshot(InboxSource::All);
        CHECK(snapAll.items.size() == 3, "1. All snapshot has 3 items");
        CHECK(snapAll.items[0].source == InboxSource::Plugin && snapAll.items[1].source == InboxSource::Mail &&
                  snapAll.items[2].source == InboxSource::System,
              "1. reverse chronological order");
        CHECK(snapAll.systemUnread == 1 && snapAll.mailUnread == 1 && snapAll.pluginUnread == 1 &&
                  snapAll.imUnread == 0,
              "1. per-source unread counts accurate");

        auto snapMail = inbox.buildSnapshot(InboxSource::Mail);
        CHECK(snapMail.items.size() == 1 && snapMail.items[0].source == InboxSource::Mail,
              "1. filtered Mail snapshot returns only Mail items");
    }

    // 2. Muted sources, source toggles, and DND silent collection policy
    {
        UnreadInbox inbox;
        UnreadInboxConfig cfg = inbox.config();
        cfg.mutedSources = {"NoisyApp"};
        cfg.includePlugin = false;
        cfg.collectDuringDnd = false;
        inbox.setConfig(cfg);

        CHECK(!inbox.ingest(InboxItemInput{InboxSource::System, "NoisyApp", "广告", "打折", "", "", 10, true})
                   .has_value(),
              "2. muted app is filtered");
        CHECK(!inbox.ingest(InboxItemInput{InboxSource::Plugin, "ci.watch", "构建", "完成", "", "", 11, true})
                   .has_value(),
              "2. disabled source is filtered");
        CHECK(!inbox.ingest(InboxItemInput{InboxSource::System, "Calendar", "会议", "10分钟后", "", "", 12, true}, true)
                   .has_value(),
              "2. DND blocks ingest when collectDuringDnd=false");

        cfg.collectDuringDnd = true;
        inbox.setConfig(cfg);
        auto silentId =
            inbox.ingest(InboxItemInput{InboxSource::System, "Calendar", "会议", "10分钟后", "", "", 13, true}, true);
        CHECK(silentId.has_value(), "2. DND silently collects when collectDuringDnd=true");
        auto item = inbox.find(*silentId);
        CHECK(item.has_value() && item->collectedSilently && item->unread, "2. collectedSilently flag set");
    }

    // 3. Bidirectional linkage with ImAggregator (sync, markRead, markSourceRead, markAllRead, focusItem)
    {
        ImAggregator im;
        auto focusAdapter = std::make_shared<MockFocusAdapter>();
        im.setWindowFocusAdapter(focusAdapter);

        ImMessageInput msg1{};
        msg1.source = ImSource::WeChat;
        msg1.conversation = "张三";
        msg1.body = "晚上一起吃饭吗";
        msg1.timestampSec = 500;
        auto r1 = im.ingest(msg1);
        CHECK(r1.accepted && im.totalUnread() == 1, "3. IM ingest succeeds");

        ImMessageInput msg2{};
        msg2.source = ImSource::QQ;
        msg2.conversation = "研发群";
        msg2.body = "版本已发";
        msg2.timestampSec = 510;
        auto r2 = im.ingest(msg2);
        CHECK(r2.accepted && im.totalUnread() == 2, "3. second IM ingest succeeds");

        UnreadInbox inbox;
        inbox.syncFromImAggregator(im);
        auto sysId =
            inbox.ingest(InboxItemInput{InboxSource::System, "Windows", "电量低", "剩余 15%", "", "", 520, true});
        CHECK(sysId.has_value(), "3. system item added");
        auto snap = inbox.buildSnapshot();
        CHECK(snap.imUnread == 2 && snap.systemUnread == 1 && snap.totalUnread == 3,
              "3. synced IM conversations reflected in inbox unread counts");

        // Find WeChat item and test focusItem -> ImAggregator::focusConversation
        std::string wechatInboxId;
        for (const auto& it : snap.items) {
            if (it.imConversationId == r1.conversationId) {
                wechatInboxId = it.id;
                break;
            }
        }
        CHECK(!wechatInboxId.empty(), "3. found linked WeChat inbox item");
        auto focusRes = inbox.focusItem(wechatInboxId, im);
        CHECK(focusRes.success && focusRes.focusedPid == 4242, "3. focusItem delegates to ImAggregator");

        // Marking single IM inbox item read also marks ImAggregator conversation read
        CHECK(inbox.markRead(wechatInboxId, &im), "3. markRead on IM item returns true");
        CHECK(im.totalUnread() == 1 && inbox.unreadCountFor(InboxSource::Im) == 1,
              "3. ImAggregator unread decremented in sync");

        // Marking Im source read clears remaining IM unread while keeping System unread
        size_t markedIm = inbox.markSourceRead(InboxSource::Im, &im);
        CHECK(markedIm == 1 && im.totalUnread() == 0 && inbox.unreadCountFor(InboxSource::System) == 1,
              "3. markSourceRead(Im) syncs ImAggregator and leaves System unread");

        // markAllRead + clearRead
        CHECK(inbox.markAllRead(&im) == 1 && inbox.totalUnread() == 0, "3. markAllRead clears all unread");
        CHECK(inbox.clearRead() == 3 && inbox.totalCount() == 0, "3. clearRead removes all read entries");
    }

    // 4. Lossless settings.json persistence
    {
        const fs::path tmpDir = fs::temp_directory_path() / "dotisle_unread_inbox_test";
        std::error_code ec;
        fs::remove_all(tmpDir, ec);
        fs::create_directories(tmpDir, ec);
        const fs::path settingsPath = tmpDir / "settings.json";
        {
            std::ofstream ofs(settingsPath, std::ios::binary);
            ofs << R"({"AlwaysOnTop":true,"UnknownKey":"keep-me","Nested":{"a":1}})";
        }

        UnreadInboxConfig cfg{};
        cfg.enabled = true;
        cfg.maxItems = 80;
        cfg.autoMarkReadOnClick = false;
        cfg.includeIm = true;
        cfg.includeSystem = false;
        cfg.includeMail = true;
        cfg.includePlugin = true;
        cfg.collectDuringDnd = false;
        cfg.mutedSources = {"PromoApp", "AdService"};
        CHECK(saveConfigToSettingsJson(settingsPath, cfg), "4. saveConfigToSettingsJson succeeds");

        // Verify unknown keys preserved
        std::ifstream ifs(settingsPath, std::ios::binary);
        std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        CHECK(content.find("\"UnknownKey\":\"keep-me\"") != std::string::npos, "4. unknown keys preserved");
        CHECK(content.find("\"AlwaysOnTop\":true") != std::string::npos, "4. existing keys preserved");

        UnreadInboxConfig loaded{};
        CHECK(loadConfigFromSettingsJson(settingsPath, loaded), "4. loadConfigFromSettingsJson succeeds");
        CHECK(loaded == cfg, "4. round-trip config matches exactly");

        fs::remove_all(tmpDir, ec);
    }

    // 5. UTF-8 BOM settings.json & non-ASCII (Chinese) path atomic write
    {
        const fs::path unicodeDir = fs::temp_directory_path() / fs::path(u8"dotisle_未读收件箱_测试");
        std::error_code ec;
        fs::remove_all(unicodeDir, ec);
        fs::create_directories(unicodeDir, ec);
        const fs::path unicodeSettings = unicodeDir / fs::path(u8"设置_中文.json");
        {
            std::ofstream ofs(unicodeSettings, std::ios::binary);
            ofs << "\xEF\xBB\xBF" << R"({"Theme":"dark","KeepMe":123})";
        }

        UnreadInboxConfig cfg{};
        cfg.enabled = true;
        cfg.maxItems = 60;
        cfg.includeIm = false;
        cfg.includeMail = true;
        cfg.mutedSources = {"广告推送"};
        CHECK(saveConfigToSettingsJson(unicodeSettings, cfg), "5. saveConfigToSettingsJson on BOM + CJK path succeeds");

        fs::path leftoverTmp = unicodeSettings;
        leftoverTmp += ".tmp";
        CHECK(!fs::exists(leftoverTmp, ec), "5. no leftover .tmp file after atomic rename");

        std::ifstream ifs(unicodeSettings, std::ios::binary);
        std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        CHECK(content.find("\"Theme\":\"dark\"") != std::string::npos, "5. existing keys preserved with BOM");
        CHECK(content.find("\"KeepMe\":123") != std::string::npos, "5. numeric key preserved with BOM");

        UnreadInboxConfig loaded{};
        CHECK(loadConfigFromSettingsJson(unicodeSettings, loaded),
              "5. loadConfigFromSettingsJson reads BOM + CJK path");
        CHECK(loaded == cfg, "5. round-trip config matches on BOM + CJK path");

        fs::remove_all(unicodeDir, ec);
    }

    // 6. Corrupted / empty settings.json immutability + fresh file creation
    {
        const fs::path tmpDir = fs::temp_directory_path() / "dotisle_unread_inbox_corrupt_test";
        std::error_code ec;
        fs::remove_all(tmpDir, ec);
        fs::create_directories(tmpDir, ec);

        UnreadInboxConfig cfg{};
        cfg.enabled = true;
        cfg.maxItems = 120;
        cfg.autoMarkReadOnClick = false;

        const fs::path corruptPath = tmpDir / "corrupt.json";
        const std::string broken = "{broken unread json";
        {
            std::ofstream ofs(corruptPath, std::ios::binary);
            ofs << broken;
        }
        CHECK(!saveConfigToSettingsJson(corruptPath, cfg), "6. saveConfigToSettingsJson aborts on corrupted file");
        {
            std::ifstream ifs(corruptPath, std::ios::binary);
            std::string after((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
            CHECK(after == broken, "6. corrupted settings.json preserved byte-identically");
        }

        const fs::path emptyPath = tmpDir / "empty.json";
        { std::ofstream ofs(emptyPath, std::ios::binary); }
        CHECK(!saveConfigToSettingsJson(emptyPath, cfg), "6. saveConfigToSettingsJson aborts on empty file");
        CHECK(fs::file_size(emptyPath, ec) == 0, "6. empty settings.json remains untouched");

        const fs::path freshPath = tmpDir / "fresh.json";
        CHECK(saveConfigToSettingsJson(freshPath, cfg), "6. saveConfigToSettingsJson creates new file when absent");
        UnreadInboxConfig loaded{};
        CHECK(loadConfigFromSettingsJson(freshPath, loaded) && loaded == cfg,
              "6. fresh file round-trips autoMarkReadOnClick");

        fs::remove_all(tmpDir, ec);
    }

    if (g_failures == 0) {
        std::printf("unread_inbox_test: ALL PASSED\n");
        return 0;
    }
    std::fprintf(stderr, "unread_inbox_test: %d FAILURES\n", g_failures);
    return 1;
}
