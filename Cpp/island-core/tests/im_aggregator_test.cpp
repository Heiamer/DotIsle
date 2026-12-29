// DotIsle IM 消息聚合引擎与 Windows UIA 正文读取单元测试
#include "im_aggregator.h"
#include "wechat4_logic.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace island::im;

namespace {

int g_failures = 0;

#define CHECK(cond, msg)                                                           \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::fprintf(stderr, "[FAIL] Line %d: %s\n", __LINE__, msg);           \
            ++g_failures;                                                          \
        }                                                                          \
    } while (0)

std::string readAllBytes(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

} // namespace

int main() {
    // 1. 6 大平台 + 企业微信识别与发送者解析
    {
        CHECK(identifyPlatform(L"C:\\Program Files\\Tencent\\WeChat\\WeChat.exe") == ImPlatform::WeChat, "identify WeChat.exe");
        CHECK(identifyPlatform(L"Weixin.exe") == ImPlatform::WeChat, "identify Weixin.exe");
        CHECK(identifyPlatform(L"C:\\Program Files\\Tencent\\QQNT\\QQ.exe") == ImPlatform::QQ, "identify QQNT QQ.exe");
        CHECK(identifyPlatform(L"QQNT", L"QQ") == ImPlatform::QQ, "identify QQNT AUMID");
        CHECK(identifyPlatform(L"Discord.exe") == ImPlatform::Discord, "identify Discord.exe");
        CHECK(identifyPlatform(L"Telegram.exe") == ImPlatform::Telegram, "identify Telegram.exe");
        CHECK(identifyPlatform(L"DingTalk.exe") == ImPlatform::DingTalk, "identify DingTalk.exe");
        CHECK(identifyPlatform(L"Feishu.exe") == ImPlatform::Feishu, "identify Feishu.exe");
        CHECK(identifyPlatform(L"Lark.exe") == ImPlatform::Feishu, "identify Lark.exe");
        CHECK(identifyPlatform(L"WXWork.exe", L"企业微信") == ImPlatform::WeCom, "identify WeCom before WeChat");
        CHECK(identifyPlatform(L"notepad.exe", L"记事本") == ImPlatform::Unknown, "unknown non-IM app");

        CHECK(extractSenderFromMetadata(ImPlatform::WeChat, L"", L"(3) 张三 - 微信") == L"张三", "parse WeChat sender");
        CHECK(extractSenderFromMetadata(ImPlatform::Discord, L"", L"#general - Discord") == L"#general", "parse Discord channel");
        CHECK(extractSenderFromMetadata(ImPlatform::Feishu, L"", L"[2条] 飞书 - 产品研发群") == L"产品研发群", "parse Feishu group");
        CHECK(extractSenderFromMetadata(ImPlatform::Telegram, L"", L"Alice: hello there") == L"Alice", "parse Telegram colon sender");
    }

    // 2. 6 大平台消息聚合、去重、未读计数与按最新时间戳置顶
    {
        ImAggregator agg;
        ImConfig cfg;
        cfg.enabled = true;
        cfg.wechat = true;
        cfg.dedupeWindowSeconds = 8;
        agg.configure(cfg);

        const int64_t baseTs = 1766200000000LL;
        struct Sample {
            ImPlatform p;
            const wchar_t* app;
            const wchar_t* sender;
            const wchar_t* body;
            int64_t ts;
        };
        const Sample samples[] = {
            {ImPlatform::WeChat, L"WeChat.exe", L"张三", L"今晚开会吗？", baseTs + 1000},
            {ImPlatform::QQ, L"QQ.exe", L"李四", L"文件发你了", baseTs + 2000},
            {ImPlatform::Discord, L"Discord.exe", L"#dev", L"PR merged", baseTs + 3000},
            {ImPlatform::Telegram, L"Telegram.exe", L"Bob", L"Ping", baseTs + 4000},
            {ImPlatform::DingTalk, L"DingTalk.exe", L"王五", L"审批通过", baseTs + 5000},
            {ImPlatform::Feishu, L"Feishu.exe", L"研发群", L"发布完成", baseTs + 6000},
        };
        for (const auto& s : samples) {
            ImRawEvent ev;
            ev.platform = s.p;
            ev.appId = s.app;
            ev.sender = s.sender;
            ev.toastBody = s.body;
            ev.timestampMs = s.ts;
            auto r = agg.ingest(ev);
            CHECK(r.accepted && !r.deduplicated && r.shouldPopup, "6-platform ingest accepted");
        }

        auto snap = agg.snapshot();
        CHECK(snap.conversations.size() == 6, "6 conversations aggregated");
        CHECK(snap.totalUnread == 6, "total unread == 6");
        CHECK(snap.conversations.front().platform == ImPlatform::Feishu, "newest message sorted to top");
        CHECK(snap.conversations.back().platform == ImPlatform::WeChat, "oldest message at bottom");

        // 短时间重复刷屏相同内容 -> 自动去重，不重复弹窗、不增加未读
        ImRawEvent dup;
        dup.platform = ImPlatform::WeChat;
        dup.appId = L"WeChat.exe";
        dup.sender = L"张三";
        dup.toastBody = L"今晚开会吗？";
        dup.timestampMs = baseTs + 3000; // within 8s window
        auto dupRes = agg.ingest(dup);
        CHECK(dupRes.accepted && dupRes.deduplicated && !dupRes.shouldPopup, "duplicate within window deduplicated");
        CHECK(agg.snapshot().totalUnread == 6, "duplicate does not increment unread");

        // 同发送者新消息 -> 聚合未读计数 + 置顶
        ImRawEvent nextMsg;
        nextMsg.platform = ImPlatform::WeChat;
        nextMsg.appId = L"WeChat.exe";
        nextMsg.sender = L"张三";
        nextMsg.toastBody = L"8点腾讯会议见";
        nextMsg.timestampMs = baseTs + 9000;
        auto nextRes = agg.ingest(nextMsg);
        CHECK(nextRes.accepted && !nextRes.deduplicated && nextRes.shouldPopup, "distinct message increments unread");

        auto snap2 = agg.snapshot();
        CHECK(snap2.totalUnread == 7, "total unread incremented to 7");
        CHECK(snap2.conversations.front().platform == ImPlatform::WeChat, "updated WeChat conversation moved to top");
        CHECK(snap2.conversations.front().unreadCount == 2, "WeChat conversation unread == 2");
        CHECK(snap2.conversations.front().body == L"8点腾讯会议见", "latest body updated");
    }

    // 3. UIA 成功读取正文 vs 失败/超时/空树/拒绝访问/残缺/关闭开关 -> 严格绝不伪造正文
    {
        ImAggregator agg;
        ImConfig cfg;
        cfg.enabled = true;
        cfg.wechat = true;
        cfg.uiaReadBody = false; // 首先测试关闭状态
        agg.configure(cfg);

        ImRawEvent ev;
        ev.platform = ImPlatform::WeChat;
        ev.appId = L"WeChat.exe";
        ev.sender = L"赵六";
        ev.timestampMs = 1766200100000LL;
        ev.windowHandle = 0x1234;
        auto ing = agg.ingest(ev);
        CHECK(ing.accepted && !ing.shouldProbeUia, "UIA disabled -> shouldProbeUia is false");
        auto c0 = agg.findConversation(ing.conversationId);
        CHECK(c0.has_value() && c0->body.empty() && c0->bodySource == BodySource::None, "UIA disabled -> body strictly empty");
        CHECK(c0->uiaStatus == UiaStatus::Disabled, "UIA disabled status recorded");

        // 开启 UIA 后测试各种失败降级：Timeout / Empty / AccessDenied / WindowMinimized / Invalid
        cfg.uiaReadBody = true;
        agg.configure(cfg);

        const UiaStatus failCases[] = {
            UiaStatus::Timeout,
            UiaStatus::Empty,
            UiaStatus::AccessDenied,
            UiaStatus::WindowMinimized,
            UiaStatus::Unavailable,
            UiaStatus::InvalidPayload,
        };
        for (UiaStatus st : failCases) {
            UiaProbeResult failRes;
            failRes.status = st;
            failRes.hasVerifiedBody = false;
            failRes.body = L"SHOULD_NEVER_BE_USED_FAKE_BODY";
            bool applied = agg.applyUiaResult(ing.conversationId, ing.generation, failRes);
            CHECK(!applied, "failed UIA result must not apply");
            auto conv = agg.findConversation(ing.conversationId);
            CHECK(conv.has_value() && conv->body.empty() && conv->bodySource == BodySource::None,
                  "failed UIA must keep body strictly empty (zero fabrication)");
            CHECK(conv->uiaStatus == st, "honest UIA degradation status recorded");
        }

        // UIA 声称 Ok 但正文全是控制字符/空白 -> 清洗后为空，必须诚实降级为 uia_empty
        UiaProbeResult emptyOk;
        emptyOk.status = UiaStatus::Ok;
        emptyOk.hasVerifiedBody = true;
        emptyOk.body = L"   \x01\x02\r\n\t  ";
        CHECK(!agg.applyUiaResult(ing.conversationId, ing.generation, emptyOk), "whitespace/control-only UIA rejected");
        auto convEmpty = agg.findConversation(ing.conversationId);
        CHECK(convEmpty.has_value() && convEmpty->body.empty() && convEmpty->uiaStatus == UiaStatus::Empty,
              "whitespace/control-only UIA degrades honestly to uia_empty");

        // UIA 真实成功返回正文 -> 正常写入并标记 bodySource == Uia
        UiaProbeResult okRes;
        okRes.status = UiaStatus::Ok;
        okRes.hasVerifiedBody = true;
        okRes.body = L"项目排期已经更新，请确认";
        okRes.reason = L"已通过 UIA 读取实时消息正文";
        CHECK(agg.applyUiaResult(ing.conversationId, ing.generation, okRes), "valid UIA body applied");
        auto convOk = agg.findConversation(ing.conversationId);
        CHECK(convOk.has_value() && convOk->body == L"项目排期已经更新，请确认" && convOk->bodySource == BodySource::Uia,
              "valid UIA body stored accurately");
        CHECK(convOk->uiaStatus == UiaStatus::Ok, "UIA status == Ok");
    }

    // 4. 异步 UIA 工作线程执行、节流保护与优雅停止
    {
        std::atomic<int> probeCalls{0};
        ImAggregator agg(
            [&](const UiaProbeRequest& req) -> UiaProbeResult {
                ++probeCalls;
                UiaProbeResult r;
                if (req.windowHandle == 0xCAFE) {
                    r.status = UiaStatus::Ok;
                    r.hasVerifiedBody = true;
                    r.body = L"异步 UIA 线程读取成功";
                } else {
                    r.status = UiaStatus::WindowMinimized;
                    r.hasVerifiedBody = false;
                }
                return r;
            });
        ImConfig cfg;
        cfg.enabled = true;
        cfg.uiaReadBody = true;
        cfg.uiaThrottleMs = 1500;
        agg.configure(cfg);

        ImRawEvent ev;
        ev.platform = ImPlatform::Feishu;
        ev.appId = L"Feishu.exe";
        ev.sender = L"后端同步群";
        ev.timestampMs = 1766200200000LL;
        ev.windowHandle = 0xCAFE;
        auto ing = agg.ingest(ev);
        CHECK(ing.shouldProbeUia, "async UIA probe requested");

        CHECK(agg.requestUiaProbeAsync(ing.conversationId, 10000), "first async probe enqueued");
        CHECK(!agg.requestUiaProbeAsync(ing.conversationId, 10500), "second probe within throttle window rejected");

        bool gotResult = false;
        for (int i = 0; i < 50; ++i) {
            if (agg.pollUiaResults() > 0) {
                gotResult = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(gotResult && probeCalls.load() == 1, "async UIA worker completed exactly once");
        auto conv = agg.findConversation(ing.conversationId);
        CHECK(conv.has_value() && conv->body == L"异步 UIA 线程读取成功" && conv->bodySource == BodySource::Uia,
              "async UIA result applied to conversation");
        agg.stopWorker();
    }

    // 5. 脏环境边界：非法时间戳、超长/控制字符、乱序时间戳、刷屏去重、已关闭窗口跳回优雅降级
    {
        bool focusInvoked = false;
        ImAggregator agg(
            defaultWindowsUiaProbe,
            [&](uintptr_t hwnd, std::wstring_view, ImPlatform) -> FocusResult {
                focusInvoked = true;
                if (hwnd == 0xDEAD) {
                    return {false, L"目标 IM 窗口已关闭或不可用"};
                }
                return {true, L"已跳回原窗口"};
            });
        {
            ImConfig cfg;
            cfg.enabled = true;
            cfg.wechat = true;
            agg.configure(cfg);
        }

        // 非法时间戳（0 或负数）必须拒绝，严禁捏造当前时间
        ImRawEvent badTs;
        badTs.platform = ImPlatform::QQ;
        badTs.sender = L"Test";
        badTs.timestampMs = 0;
        auto badRes = agg.ingest(badTs);
        CHECK(!badRes.accepted && badRes.rejectReason == L"invalid_timestamp", "reject zero timestamp");

        badTs.timestampMs = -500;
        CHECK(!agg.ingest(badTs).accepted, "reject negative timestamp");

        // 超长 + 控制字符清洗
        std::wstring hugeBody(600, L'A');
        hugeBody.insert(0, L"\x01\x07\x1B  ");
        hugeBody += L"\r\n\tTAIL\x7F";
        ImRawEvent dirty;
        dirty.platform = ImPlatform::DingTalk;
        dirty.appId = L"DingTalk.exe";
        dirty.sender = L"\x02\x03产品经理\x07";
        dirty.toastBody = hugeBody;
        dirty.timestampMs = 1766200500000LL;
        dirty.windowHandle = 0xDEAD;
        auto dirtyRes = agg.ingest(dirty);
        CHECK(dirtyRes.accepted, "dirty event sanitized and accepted");
        auto dirtyConv = agg.findConversation(dirtyRes.conversationId);
        CHECK(dirtyConv.has_value() && dirtyConv->sender == L"产品经理", "control chars stripped from sender");
        CHECK(dirtyConv->body.size() <= 240, "oversized body truncated <= 240");
        CHECK(dirtyConv->body.find(L'\x01') == std::wstring::npos && dirtyConv->body.find(L'\x7F') == std::wstring::npos,
              "control chars stripped from body");

        // 乱序旧时间戳：增加未读计数但不覆盖更新的 body 与 lastTimestampMs
        ImRawEvent older;
        older.platform = ImPlatform::DingTalk;
        older.appId = L"DingTalk.exe";
        older.sender = L"产品经理";
        older.toastBody = L"较早的消息";
        older.timestampMs = 1766200400000LL; // 100s earlier
        auto olderRes = agg.ingest(older);
        CHECK(olderRes.accepted && !olderRes.deduplicated, "out-of-order distinct event accepted");
        auto afterOlder = agg.findConversation(dirtyRes.conversationId);
        CHECK(afterOlder.has_value() && afterOlder->lastTimestampMs == 1766200500000LL,
              "out-of-order older event does not regress timestamp");
        CHECK(afterOlder->body != L"较早的消息", "out-of-order older event does not overwrite newer body");
        CHECK(afterOlder->unreadCount == 2, "unread count reflects both distinct messages");

        // 已关闭窗口跳回失败优雅降级
        auto focusRes = agg.focusConversation(dirtyRes.conversationId);
        CHECK(focusInvoked && !focusRes.success && !focusRes.message.empty(), "closed window focus degrades gracefully");
        CHECK(agg.dismiss(dirtyRes.conversationId), "dismiss removes conversation");
        CHECK(!agg.findConversation(dirtyRes.conversationId).has_value(), "dismissed conversation gone");
    }

    // 6. 三态配置兼容：干净安装 / 5.6.2 升级 / 损坏 settings.json 保留原文件
    {
        auto tmpRoot = std::filesystem::temp_directory_path() / "dotisle_im_settings_test";
        std::error_code ec;
        std::filesystem::remove_all(tmpRoot, ec);
        std::filesystem::create_directories(tmpRoot, ec);

        // 6a. 干净安装（无 settings.json）
        auto cleanPath = tmpRoot / "clean_settings.json";
        auto cleanLoad = loadImConfigFromSettingsFile(cleanPath);
        CHECK(cleanLoad.ok && !cleanLoad.corrupted && !cleanLoad.migratedFromLegacy, "clean install succeeds");
        CHECK(cleanLoad.config.enabled && cleanLoad.config.uiaReadBody && !cleanLoad.config.wechat && cleanLoad.config.qq && cleanLoad.config.wecom,
              "clean install safe defaults (enabled=true, uiaReadBody=true, wechat=false)");
        ImConfig updated = cleanLoad.config;
        updated.uiaReadBody = true;
        updated.discord = false;
        CHECK(saveImConfigToSettingsFile(cleanPath, updated), "clean install save succeeds");
        auto cleanReload = loadImConfigFromSettingsFile(cleanPath);
        CHECK(cleanReload.ok && cleanReload.config.uiaReadBody && !cleanReload.config.discord, "clean reload roundtrip");

        // 6b. 从 5.6.2 升级（无 ImAggregator 字段，含旧版 *MessageHintsEnabled 布尔键）
        auto upgradePath = tmpRoot / "upgrade_562_settings.json";
        {
            std::ofstream ofs(upgradePath, std::ios::binary);
            ofs << R"({"SettingsTheme":"Dark","WeChatMessageHintsEnabled":false,"FeishuMessageHintsEnabled":true,"DingTalkMessageHintsEnabled":false,"WeComMessageHintsEnabled":false})";
        }
        auto upLoad = loadImConfigFromSettingsFile(upgradePath);
        CHECK(upLoad.ok && !upLoad.corrupted && upLoad.migratedFromLegacy, "5.6.2 upgrade detected and migrated");
        CHECK(!upLoad.config.wechat && upLoad.config.feishu && !upLoad.config.dingtalk && !upLoad.config.wecom,
              "legacy *MessageHintsEnabled migrated accurately");
        CHECK(upLoad.config.qq && upLoad.config.discord && upLoad.config.telegram && upLoad.config.uiaReadBody,
              "new platform defaults safely populated");

        // 6c. 损坏 settings.json（必须拒绝写入并逐字节保留原文件）
        auto corruptPath = tmpRoot / "corrupted_settings.json";
        const std::string corruptBytes = "{\"SettingsTheme\":\"Dark\", CORRUPTED_TAIL_DO_NOT_TOUCH\n";
        {
            std::ofstream ofs(corruptPath, std::ios::binary);
            ofs.write(corruptBytes.data(), static_cast<std::streamsize>(corruptBytes.size()));
        }
        auto corruptLoad = loadImConfigFromSettingsFile(corruptPath);
        CHECK(!corruptLoad.ok && corruptLoad.corrupted && !corruptLoad.error.empty(), "corrupted file detected");
        std::wstring saveErr;
        CHECK(!saveImConfigToSettingsFile(corruptPath, updated, &saveErr) && !saveErr.empty(),
              "save refuses to overwrite corrupted settings.json");
        CHECK(readAllBytes(corruptPath) == corruptBytes, "corrupted settings.json preserved byte-for-byte");

        std::filesystem::remove_all(tmpRoot, ec);
    }

    // 7. 审计回归：HSHELL_FLASH 空正文不误吞（1500ms 防抖）与 toastTitle 噪声剥离
    {
        ImAggregator agg;
        ImConfig cfg;
        cfg.enabled = true;
        cfg.wechat = true;
        cfg.dedupeWindowSeconds = 30;
        agg.configure(cfg);

        // 连续两条无正文闪烁信号相隔 2000ms（大于 1500ms 防抖窗，但小于 30s 去重窗）不应被误吞
        ImRawEvent f1;
        f1.platform = ImPlatform::WeChat;
        f1.appId = L"WeChat";
        f1.windowTitle = L"(1) 微信";
        f1.timestampMs = 1766200800000LL;
        auto r1 = agg.ingest(f1);
        CHECK(r1.accepted && !r1.deduplicated && r1.shouldPopup, "first empty-body flash accepted");

        ImRawEvent f2 = f1;
        f2.timestampMs = 1766200802000LL; // +2000ms
        auto r2 = agg.ingest(f2);
        CHECK(r2.accepted && !r2.deduplicated && r2.shouldPopup, "second empty-body flash after 2s not swallowed");

        // toastTitle 噪声（如 "(2) 飞书 - 产品讨论"）应自动剥离为干净的发送者名
        ImRawEvent t1;
        t1.platform = ImPlatform::Feishu;
        t1.appId = L"Feishu";
        t1.toastTitle = L"[3条] 飞书 - 架构评审群";
        t1.toastBody = L"请确认接口变更";
        t1.timestampMs = 1766200805000LL;
        auto rt = agg.ingest(t1);
        CHECK(rt.accepted, "toastTitle event accepted");
        auto conv = agg.findConversation(rt.conversationId);
        CHECK(conv.has_value() && conv->sender == L"架构评审群", "toastTitle stripped cleanly");
    }

    // 8. 微信 4.x UIA 会话智能过滤：免打扰/静音、@我 vs @所有人、折叠聊天、公众号/服务号与对抗边界
    {
        using namespace island::im::wechat4;

        // 8a. 普通好友/非免打扰会话未读 -> 放行
        {
            auto s = parseWeChat4SessionRow(L"张三\n2条未读\n14:30\n今晚一起吃饭吗", L"session_item_wxid_zhangsan");
            CHECK(s.has_value(), "normal friend row parsed");
            CHECK(s->key == L"wxid_zhangsan" && s->unread == 2 && !s->muted && !s->folded && !s->officialAccount,
                  "normal friend metadata accurate");
            CHECK(shouldNotifyWeChatSession(*s), "normal friend unread allowed");
        }

        // 8b. 免打扰/静音群 + 普通未读 -> 拦截（覆盖中英文免打扰标记）
        {
            const wchar_t* mutedRows[] = {
                L"研发大群\n消息免打扰\n5条未读\n15:01\n王五: 大家看下文档",
                L"Design Group\nMuted\n3 unread\n15:02\nAlice: uploaded new mockups",
                L"Ops Alert\nDo Not Disturb\n[4条] 15:03\nCPU normal",
                L"闲聊群\n已静音\n1条未读\n15:04\n哈哈哈哈",
            };
            for (const wchar_t* raw : mutedRows) {
                auto s = parseWeChat4SessionRow(raw, L"session_item_123456@chatroom");
                CHECK(s.has_value() && s->muted, "muted group detected");
                CHECK(!shouldNotifyWeChatSession(*s), "muted group normal unread blocked");
            }
        }

        // 8c. 免打扰群 + 明确个人提及（@我 / 有人@我 / Mentioned you / @You）-> 放行
        {
            const wchar_t* mentionMeRows[] = {
                L"项目核心群\n消息免打扰\n有人@我\n3条未读\n15:10\n李四: 请确认发布清单",
                L"项目核心群\n消息免打扰\n15:11\n[有人@我] 李四: 看下线上日志",
                L"Global Team\nMuted\nMentioned you\n15:12\nBob: please review PR",
                L"Global Team\nDo Not Disturb\n15:13\n[Mentioned you] Bob: check build",
                L"Global Team\nMuted\n15:14\n@You please confirm",
                L"技术讨论群\n免打扰\n15:15\n张三: @我 帮看下这个接口",
            };
            for (const wchar_t* raw : mentionMeRows) {
                auto s = parseWeChat4SessionRow(raw, L"session_item_core@chatroom");
                CHECK(s.has_value() && s->muted && s->mention, "muted group personal mention parsed");
                CHECK(shouldNotifyWeChatSession(*s), "muted group personal mention allowed");
            }
        }

        // 8d. 免打扰群 + 全体成员提及（@所有人 / @All / @全体成员 / @everyone）-> 显式拦截
        {
            const wchar_t* mentionAllRows[] = {
                L"全员通知群\n消息免打扰\n@所有人\n1条未读\n15:20\n行政: 周五下午团建",
                L"全员通知群\n消息免打扰\n15:21\n[@所有人] 行政: 请填写问卷",
                L"全员通知群\n消息免打扰\n2条未读\n15:22\nHR: @所有人 明日放假通知",
                L"All Hands\nMuted\n@All\n15:23\nManager: quarterly update",
                L"All Hands\nDo Not Disturb\n15:24\n[@All] Manager: office closed",
                L"All Hands\nMuted\n15:25\nBob: @everyone please read",
                L"部门群\n静音\n15:26\n[@全体成员] 明天开周会",
            };
            for (const wchar_t* raw : mentionAllRows) {
                auto s = parseWeChat4SessionRow(raw, L"session_item_allhands@chatroom");
                CHECK(s.has_value() && s->muted && s->mentionAll && !s->mention,
                      "muted group @all parsed without personal mention");
                CHECK(!shouldNotifyWeChatSession(*s), "muted group @all explicitly blocked");
            }
        }

        // 8e. 词边界与对抗边界：@alice/@youtube/@我们、正文含“免打扰”、自发消息、空/单行
        {
            auto s1 = parseWeChat4SessionRow(L"静音测试群\n消息免打扰\n2条未读\n16:00\nBob: @youtube @alice @我们 看看这个",
                                             L"session_item_edge@chatroom");
            CHECK(s1.has_value() && s1->muted && !s1->mention && !s1->mentionAll,
                  "word boundary prevents @youtube/@alice/@我们 false match");
            CHECK(!shouldNotifyWeChatSession(*s1), "edge muted group blocked");

            // 正常好友正文里提到“免打扰”不应误判为免打扰会话
            auto s2 = parseWeChat4SessionRow(L"王小明\n1条未读\n16:01\n我刚开了消息免打扰", L"session_item_wxid_xiaoming");
            CHECK(s2.has_value() && !s2->muted && shouldNotifyWeChatSession(*s2),
                  "normal friend mentioning muted keyword in body is NOT falsely muted");

            // 自发消息必须拦截
            auto s3 = parseWeChat4SessionRow(L"张三\n1条未读\n16:02\n我: 好的收到", L"session_item_wxid_zhangsan");
            CHECK(s3.has_value() && s3->selfSent && !shouldNotifyWeChatSession(*s3), "self-sent Chinese message blocked");
            auto s4 = parseWeChat4SessionRow(L"Alice\n1 unread\n16:03\nYou: got it", L"session_item_wxid_alice");
            CHECK(s4.has_value() && s4->selfSent && !shouldNotifyWeChatSession(*s4), "self-sent English message blocked");

            // 单行/无正文
            CHECK(!parseWeChat4SessionRow(L"仅标题无正文", L"session_item_wxid_x").has_value(),
                  "single-line row rejected");
        }

        // 8f. 折叠的聊天过滤：按免打扰处理（普通未读与 @所有人 静默，仅明确 @我 放行）
        {
            auto foldNormal = parseWeChat4SessionRow(L"折叠的聊天\n3条未读\n16:10\n某群: 闲聊消息", L"session_item_foldgroup");
            CHECK(foldNormal.has_value() && foldNormal->folded && foldNormal->muted, "folded chat detected");
            CHECK(!shouldNotifyWeChatSession(*foldNormal), "folded chat normal unread silenced");

            auto foldAll = parseWeChat4SessionRow(L"折叠的聊天\n1条未读\n16:11\n[@所有人] 群公告", L"session_item_foldgroup");
            CHECK(foldAll.has_value() && foldAll->folded && foldAll->mentionAll && !foldAll->mention,
                  "folded chat @all detected");
            CHECK(!shouldNotifyWeChatSession(*foldAll), "folded chat @all silenced");

            auto foldMentionMe = parseWeChat4SessionRow(L"折叠的聊天\n1条未读\n16:12\n[有人@我] 李四: 紧急处理",
                                                        L"session_item_foldgroup");
            CHECK(foldMentionMe.has_value() && foldMentionMe->folded && foldMentionMe->mention,
                  "folded chat personal @me detected");
            CHECK(shouldNotifyWeChatSession(*foldMentionMe), "folded chat explicit @me allowed");

            // 仅通过 AutomationId 识别 foldgroup
            auto foldById = parseWeChat4SessionRow(L"Folded Chats\n2 unread\n16:13\nGroup: hello",
                                                   L"session_item_foldgroup_main");
            CHECK(foldById.has_value() && foldById->folded && !shouldNotifyWeChatSession(*foldById),
                  "folded chat detected by AutomationId and silenced");
        }

        // 8g. 公众号 / 服务号 / 官方通知过滤（AutomationId 前缀/标识 + 兜底会话名 + 非误杀校验）
        {
            const wchar_t* officialIds[] = {
                L"session_item_gh_1234567890ab",
                L"gh_ABCDEF999",
                L"session_item_brandsessionholder",
                L"session_item_brandservicesessionholder",
                L"session_item_notifymessage",
                L"session_item_officialaccounts",
            };
            for (const wchar_t* aid : officialIds) {
                auto s = parseWeChat4SessionRow(L"某资讯号\n1条未读\n16:20\n[有人@我] 推送文章标题", aid);
                CHECK(s.has_value() && s->officialAccount, "official account detected by AutomationId");
                CHECK(!shouldNotifyWeChatSession(*s), "official account blocked even with unread/mention");
            }

            const wchar_t* officialNames[] = {
                L"公众号", L"订阅号", L"服务号", L"服务通知",
                L"微信支付", L"微信运动", L"微信团队", L"腾讯新闻",
            };
            for (const wchar_t* name : officialNames) {
                std::wstring raw = std::wstring(name) + L"\n2条未读\n16:25\n您有一笔新动态";
                auto s = parseWeChat4SessionRow(raw, L"session_item_unknown_id");
                CHECK(s.has_value() && s->officialAccount, "official account detected by fallback title");
                CHECK(!shouldNotifyWeChatSession(*s), "official account fallback title blocked");
            }

            // 正常好友 wxid 含 "_gh_" 但非 gh_ 前缀，且正文提及“公众号”，不应误杀
            auto friendRow = parseWeChat4SessionRow(L"陈七\n1条未读\n16:26\n公众号那篇文章写得不错",
                                                    L"session_item_wxid_gh_friend");
            CHECK(friendRow.has_value() && !friendRow->officialAccount && shouldNotifyWeChatSession(*friendRow),
                  "normal friend with _gh_ in wxid and official keyword in body not falsely filtered");
        }

        // 8h. 元数据与聊天正文分离、个人提及完整词边界、Unicode 折叠（全角/NBSP/全角空格）
        {
            // 普通好友发送“静音”/“DND”/“[1]”/“1条”/“[Muted]”以及多行正文“你好\nDND”/“静音\n已置顶”，不得误判为 muted 或吞消息
            const wchar_t* normalBodies[] = {L"静音", L"DND", L"[1]", L"1条", L"[Muted]"};
            for (const wchar_t* bodyText : normalBodies) {
                std::wstring raw = std::wstring(L"普通好友\n1条未读\n16:30\n") + bodyText;
                auto s = parseWeChat4SessionRow(raw, L"session_item_wxid_friend_body");
                CHECK(s.has_value() && !s->muted && s->unread == 1 && s->body == bodyText &&
                          shouldNotifyWeChatSession(*s),
                      "normal friend body text matching metadata keywords must NOT be swallowed");
            }
            {
                auto multi1 = parseWeChat4SessionRow(L"普通好友\n1条未读\n16:30\n你好\nDND", L"session_item_wxid_multi1");
                CHECK(multi1.has_value() && !multi1->muted && multi1->unread == 1 &&
                          multi1->body == L"你好 DND" && shouldNotifyWeChatSession(*multi1),
                      "normal friend multi-line body '你好\\nDND' must NOT be misclassified as muted");

                auto multi2 = parseWeChat4SessionRow(L"普通好友\n1条未读\n16:30\n静音\n已置顶", L"session_item_wxid_multi2");
                CHECK(multi2.has_value() && !multi2->muted && multi2->unread == 1 &&
                          multi2->body == L"静音 已置顶" && shouldNotifyWeChatSession(*multi2),
                      "normal friend multi-line body '静音\\n已置顶' must NOT be misclassified as muted");
            }

            // 已读会话中好友发送 “[1]” 或 “1条”，不得误当未读计数放行
            auto readBracket = parseWeChat4SessionRow(L"普通好友\n16:31\n[1]", L"session_item_wxid_friend_read");
            CHECK(readBracket.has_value() && readBracket->unread == 0 && readBracket->body == L"[1]" &&
                      !shouldNotifyWeChatSession(*readBracket),
                  "read friend sending '[1]' must not be misclassified as unread count");

            // 生产结构化 UIA 子控件角色采集路径（buildWeChatSessionRowInputFromUia -> parseWeChat4SessionRowStructured）
            {
                std::vector<WeChatUiaChildElement> normalChildren = {
                    WeChatUiaChildElement{50020, L"session_title", L"mmui::XText", L"结构化好友"},
                    WeChatUiaChildElement{50020, L"unread_badge", L"mmui::Badge", L"1条未读"},
                    WeChatUiaChildElement{50020, L"session_preview", L"mmui::XText", L"静音\n已置顶"},
                };
                auto builtNormal = buildWeChatSessionRowInputFromUia(
                    L"", L"session_item_wxid_structured", L"", L"", false, normalChildren);
                CHECK(builtNormal.has_value(), "structured UIA children built into row input");
                auto sp = parseWeChat4SessionRowStructured(*builtNormal);
                CHECK(sp.has_value() && !sp->muted && sp->unread == 1 && sp->body == L"静音\n已置顶" &&
                          shouldNotifyWeChatSession(*sp),
                      "structured UIA child roles keep previewBody isolated from metadata");

                // UIA Image 图标 / ItemStatus 标记免打扰，正文普通未读 -> 准确拦截
                std::vector<WeChatUiaChildElement> mutedChildren = {
                    WeChatUiaChildElement{50020, L"session_title", L"mmui::XText", L"结构化静音群"},
                    WeChatUiaChildElement{50006, L"mute_icon", L"mmui::XImage", L"消息免打扰"},
                    WeChatUiaChildElement{50020, L"unread_count", L"mmui::Badge", L"2条未读"},
                    WeChatUiaChildElement{50020, L"session_preview", L"mmui::XText", L"路人: 大家好"},
                };
                auto builtMuted = buildWeChatSessionRowInputFromUia(
                    L"", L"session_item_struct_mute@chatroom", L"", L"", false, mutedChildren);
                CHECK(builtMuted.has_value(), "structured muted UIA children built");
                auto sm = parseWeChat4SessionRowStructured(*builtMuted);
                CHECK(sm.has_value() && sm->muted && sm->unread == 2 && !shouldNotifyWeChatSession(*sm),
                      "structured UIA Image mute icon silences normal unread");

                // 叶子节点 + ItemStatus 传递免打扰状态
                auto builtStatus = buildWeChatSessionRowInputFromUia(
                    L"状态群\n1条未读\n16:32\n普通消息", L"session_item_status@chatroom",
                    L"", L"消息免打扰", false, {});
                CHECK(builtStatus.has_value(), "leaf node with ItemStatus built");
                auto ss = parseWeChat4SessionRowStructured(*builtStatus);
                CHECK(ss.has_value() && ss->muted && !shouldNotifyWeChatSession(*ss),
                      "UIA ItemStatus mute metadata silences leaf cell");

                // 无子控件、无时间戳的叶子回退："好友\n1条未读\n静音\n已置顶" 不得把正文首行误判为 muted
                auto noTsFriend = buildWeChatSessionRowInputFromUia(
                    L"好友\n1条未读\n静音\n已置顶", L"session_item_wxid_nots", L"", L"", false, {});
                CHECK(noTsFriend.has_value(), "no-timestamp leaf row built");
                auto parsedNoTs = parseWeChat4SessionRowStructured(*noTsFriend);
                CHECK(parsedNoTs.has_value() && !parsedNoTs->muted && parsedNoTs->unread == 1 &&
                          parsedNoTs->body == L"静音 已置顶" && shouldNotifyWeChatSession(*parsedNoTs),
                      "no-timestamp leaf row treats '静音\\n已置顶' conservatively as body, not mute metadata");

                // 无子控件、无时间戳且仅含裸 "[1]" 时，不把 "[1]" 当未读计数，也不把 "静音" 当 mute
                auto noTsBare = buildWeChatSessionRowInputFromUia(
                    L"好友\n[1]\n静音\n已置顶", L"session_item_wxid_nots_bare", L"", L"", false, {});
                CHECK(noTsBare.has_value(), "no-timestamp bare bracket leaf row built");
                auto parsedBare = parseWeChat4SessionRowStructured(*noTsBare);
                CHECK(parsedBare.has_value() && !parsedBare->muted && parsedBare->unread == 0 &&
                          parsedBare->body == L"[1] 静音 已置顶" && !shouldNotifyWeChatSession(*parsedBare),
                      "no-timestamp leaf row does not misparse bare '[1]' as unread or '静音' as mute");

                // 无子控件、无时间戳但 ItemStatus 明确标明免打扰 -> 仍正确静音
                auto noTsMutedStatus = buildWeChatSessionRowInputFromUia(
                    L"好友\n1条未读\n静音\n已置顶", L"session_item_wxid_nots_muted",
                    L"", L"消息免打扰", false, {});
                CHECK(noTsMutedStatus.has_value(), "no-timestamp leaf row with ItemStatus built");
                auto parsedNoTsMuted = parseWeChat4SessionRowStructured(*noTsMutedStatus);
                CHECK(parsedNoTsMuted.has_value() && parsedNoTsMuted->muted &&
                          !shouldNotifyWeChatSession(*parsedNoTsMuted),
                      "no-timestamp leaf row still honors explicit UIA ItemStatus mute metadata");

                // 叶子回退带时间正文：正文末尾或中间出现“16:01”绝不可回推前行为 mute 元数据
                auto bodyWithTime1 = parseWeChat4SessionRow(L"好友\n1条未读\n你好\nDND\n16:01", L"session_item_wxid_bt1");
                CHECK(bodyWithTime1.has_value() && !bodyWithTime1->muted && bodyWithTime1->unread == 1 &&
                          bodyWithTime1->body == L"你好 DND 16:01" && shouldNotifyWeChatSession(*bodyWithTime1),
                      "leaf body '你好\\nDND\\n16:01' with unread must NOT be misclassified as muted");

                auto bodyWithTime2 = parseWeChat4SessionRow(L"好友\n你好\nDND\n16:01", L"session_item_wxid_bt2");
                CHECK(bodyWithTime2.has_value() && !bodyWithTime2->muted &&
                          bodyWithTime2->body == L"你好 DND 16:01",
                      "leaf body '你好\\nDND\\n16:01' keeps full body without mute");

                auto bodyWithTime3 = parseWeChat4SessionRow(L"好友\n1条未读\n静音\n16:01", L"session_item_wxid_bt3");
                CHECK(bodyWithTime3.has_value() && !bodyWithTime3->muted && bodyWithTime3->unread == 1 &&
                          bodyWithTime3->body == L"静音 16:01" && shouldNotifyWeChatSession(*bodyWithTime3),
                      "leaf body '静音\\n16:01' with unread must NOT be swallowed or muted");

                auto bodyWithTime4 = parseWeChat4SessionRow(L"好友\n静音\n16:01", L"session_item_wxid_bt4");
                CHECK(bodyWithTime4.has_value() && !bodyWithTime4->muted && bodyWithTime4->body == L"静音 16:01",
                      "leaf body '静音\\n16:01' keeps full body without mute");

                auto bodyWithTime5 = parseWeChat4SessionRow(
                    L"好友\n1条未读\n你好\nDND\n16:01\n明天见", L"session_item_wxid_bt5");
                CHECK(bodyWithTime5.has_value() && !bodyWithTime5->muted && bodyWithTime5->unread == 1 &&
                          bodyWithTime5->body == L"你好 DND 16:01 明天见" && shouldNotifyWeChatSession(*bodyWithTime5),
                      "leaf body with timestamp in the middle keeps full body and eligible=1");

                // 带前导静音/DND 标记且含时间戳的普通好友正文：未读计数行之后不再识别 mute 标记，绝不吞正文
                auto bodyLeadingMute = parseWeChat4SessionRow(
                    L"好友\n1条未读\n静音\n16:01\n明天见", L"session_item_wxid_bt6");
                CHECK(bodyLeadingMute.has_value() && !bodyLeadingMute->muted && bodyLeadingMute->unread == 1 &&
                          bodyLeadingMute->body == L"静音 16:01 明天见" && shouldNotifyWeChatSession(*bodyLeadingMute),
                      "leaf body '静音\\n16:01\\n明天见' after unread header must NOT be misclassified as muted");

                auto bodyLeadingDnd = parseWeChat4SessionRow(
                    L"好友\n1条未读\nDND\n16:01\n明天见", L"session_item_wxid_bt7");
                CHECK(bodyLeadingDnd.has_value() && !bodyLeadingDnd->muted && bodyLeadingDnd->unread == 1 &&
                          bodyLeadingDnd->body == L"DND 16:01 明天见" && shouldNotifyWeChatSession(*bodyLeadingDnd),
                      "leaf body 'DND\\n16:01\\n明天见' after unread header must NOT be misclassified as muted");

                // 前导静音/DND 后紧跟时间戳、时间戳后仍有正文的普通好友叶子行：
                // 没有未读徽章或提及线索时不得把首行静音当元数据，也不得丢掉时间戳原文。
                auto leadingMuteTail = parseWeChat4SessionRow(
                    L"好友\n静音\n16:01\n明天见", L"session_item_wxid_bt8");
                CHECK(leadingMuteTail.has_value() && !leadingMuteTail->muted && leadingMuteTail->unread == 0 &&
                          leadingMuteTail->body == L"静音 16:01 明天见",
                      "leaf body '静音\\n16:01\\n明天见' keeps leading text and timestamp intact");
                auto leadingDndTail = parseWeChat4SessionRow(
                    L"好友\nDND\n16:01\n明天见", L"session_item_wxid_bt9");
                CHECK(leadingDndTail.has_value() && !leadingDndTail->muted && leadingDndTail->unread == 0 &&
                          leadingDndTail->body == L"DND 16:01 明天见",
                      "leaf body 'DND\\n16:01\\n明天见' keeps leading text and timestamp intact");
                auto leadingMuteTailWithBadge = buildWeChatSessionRowInputFromUia(
                    L"好友\n静音\n16:01\n明天见", L"session_item_wxid_bt10", L"", L"1条未读", false, {});
                CHECK(leadingMuteTailWithBadge.has_value(), "leaf leading mute with explicit unread metadata built");
                auto parsedLeadingMuteTail =
                    leadingMuteTailWithBadge ? parseWeChat4SessionRowStructured(*leadingMuteTailWithBadge) : std::nullopt;
                CHECK(parsedLeadingMuteTail.has_value() && !parsedLeadingMuteTail->muted &&
                          parsedLeadingMuteTail->unread == 1 &&
                          parsedLeadingMuteTail->body == L"静音 16:01 明天见" &&
                          shouldNotifyWeChatSession(*parsedLeadingMuteTail),
                      "leaf leading mute body with explicit UIA unread metadata is notified, not swallowed");

                // 结构化 UIA 子控件角色已经明确标明未读徽章时，兼容裸数字 "2"/"99+"；
                // 静音图标即使 Name 为空也必须生效，不能因文本为空被忽略。
                std::vector<WeChatUiaChildElement> numericBadgeChildren = {
                    WeChatUiaChildElement{50020, L"session_title", L"mmui::XText", L"数字徽章好友"},
                    WeChatUiaChildElement{50020, L"unread_badge", L"mmui::Badge", L"2"},
                    WeChatUiaChildElement{50020, L"session_preview", L"mmui::XText", L"你好"},
                };
                auto builtNumericBadge = buildWeChatSessionRowInputFromUia(
                    L"", L"session_item_wxid_numeric_badge", L"", L"", false, numericBadgeChildren);
                CHECK(builtNumericBadge.has_value(), "structured numeric badge row built");
                auto parsedNumericBadge =
                    builtNumericBadge ? parseWeChat4SessionRowStructured(*builtNumericBadge) : std::nullopt;
                CHECK(parsedNumericBadge.has_value() && !parsedNumericBadge->muted &&
                          parsedNumericBadge->unread == 2 && parsedNumericBadge->body == L"你好" &&
                          shouldNotifyWeChatSession(*parsedNumericBadge),
                      "structured unread_badge child with bare '2' is counted and notified");
                numericBadgeChildren[1].name = L"99+";
                auto builtCappedBadge = buildWeChatSessionRowInputFromUia(
                    L"", L"session_item_wxid_capped_badge", L"", L"", false, numericBadgeChildren);
                auto parsedCappedBadge =
                    builtCappedBadge ? parseWeChat4SessionRowStructured(*builtCappedBadge) : std::nullopt;
                CHECK(parsedCappedBadge.has_value() && parsedCappedBadge->unread == 99 &&
                          shouldNotifyWeChatSession(*parsedCappedBadge),
                      "structured unread_badge child with bare '99+' is counted as 99");
                std::vector<WeChatUiaChildElement> iconByRoleChildren = {
                    WeChatUiaChildElement{50020, L"session_title", L"mmui::XText", L"空名静音群"},
                    WeChatUiaChildElement{50006, L"mute_icon", L"mmui::XImage", L""},
                    WeChatUiaChildElement{50020, L"unread_badge", L"mmui::Badge", L"2"},
                    WeChatUiaChildElement{50020, L"session_preview", L"mmui::XText", L"路人: 你好"},
                };
                auto builtIconByRole = buildWeChatSessionRowInputFromUia(
                    L"", L"session_item_role_mute", L"", L"", false, iconByRoleChildren);
                auto parsedIconByRole =
                    builtIconByRole ? parseWeChat4SessionRowStructured(*builtIconByRole) : std::nullopt;
                CHECK(parsedIconByRole.has_value() && parsedIconByRole->muted && parsedIconByRole->unread == 2 &&
                          !shouldNotifyWeChatSession(*parsedIconByRole),
                      "structured mute_icon role works even when icon Name is empty");

                // 真正的免打扰群：叶子 Name 带明确“消息免打扰”短语，未读徽章来自 HelpText/ItemStatus。
                for (int source = 0; source < 2; ++source) {
                    auto mutedWithExternalBadge = buildWeChatSessionRowInputFromUia(
                        L"研发值班群\n消息免打扰\n14:21\n王五: 例行巡检", L"session_item_123456@chatroom",
                        source == 0 ? L"1条未读" : L"", source == 1 ? L"1条未读" : L"", false, {});
                    CHECK(mutedWithExternalBadge.has_value(), "muted leaf with external unread metadata built");
                    auto parsedMutedExternal =
                        mutedWithExternalBadge ? parseWeChat4SessionRowStructured(*mutedWithExternalBadge) : std::nullopt;
                    CHECK(parsedMutedExternal.has_value() && parsedMutedExternal->muted &&
                              parsedMutedExternal->unread == 1 &&
                              parsedMutedExternal->body == L"王五: 例行巡检" &&
                              !shouldNotifyWeChatSession(*parsedMutedExternal),
                          "genuine muted group with HelpText/ItemStatus unread badge is filtered, not misreported");
                }

                // 普通好友正文含个人提及也不能把前导 DND 升级成静音元数据。
                auto friendDndMention = parseWeChat4SessionRow(
                    L"好友\nDND\n16:01\n明天见 @我", L"session_item_wxid_friend_mention");
                CHECK(friendDndMention.has_value() && !friendDndMention->muted && friendDndMention->mention &&
                          friendDndMention->body == L"DND 16:01 明天见 @我" &&
                          shouldNotifyWeChatSession(*friendDndMention),
                      "ordinary friend DND body with later @me keeps full text and is not muted");
            }

            // 个人提及边界：免打扰会话预览“有人@我们”/“有人@你们”不得误放行
            const wchar_t* falseMentionPreviews[] = {
                L"摸鱼群\n消息免打扰\n1条未读\n16:35\n有人@我们今晚聚餐",
                L"摸鱼群\n消息免打扰\n1条未读\n16:36\n有人@你们明天开会",
                L"摸鱼群\n消息免打扰\n1条未读\n16:37\n路人: @我们一起去",
                L"摸鱼群\n消息免打扰\n1条未读\n16:38\n路人: alice@我",
            };
            for (const wchar_t* raw : falseMentionPreviews) {
                auto s = parseWeChat4SessionRow(raw, L"session_item_mute_boundary@chatroom");
                CHECK(s.has_value() && s->muted && !s->mention && !shouldNotifyWeChatSession(*s),
                      "muted session with non-personal '有人@我们'/'@我们' must NOT bypass mute");
            }

            // Unicode 变体（NBSP、全角空格、全角 ＭＵＴＥＤ / ＤＮＤ / ［消息免打扰］）均识别为免打扰
            const wchar_t* unicodeMutedRows[] = {
                L"全角静音群\nＭＵＴＥＤ\n2条未读\n16:40\n路人: 刷屏",
                L"全角DND群\nＤＮＤ\n2条未读\n16:41\n路人: 刷屏",
                L"NBSP群\nDo\u00A0Not\u00A0Disturb\n2条未读\n16:42\n路人: 刷屏",
                L"全角空格群\n\u3000消息免打扰\u3000\n2条未读\n16:43\n路人: 刷屏",
                L"全角括号群\n［消息免打扰］\n2条未读\n16:44\n路人: 刷屏",
            };
            for (const wchar_t* raw : unicodeMutedRows) {
                auto s = parseWeChat4SessionRow(raw, L"session_item_unicode_mute@chatroom");
                CHECK(s.has_value() && s->muted && !shouldNotifyWeChatSession(*s),
                      "Unicode fullwidth/NBSP muted variants must be recognized and silenced");
            }

            // 全角个人提及（［有人＠我］）在免打扰群仍正确放行
            auto fullwidthMention = parseWeChat4SessionRow(
                L"研发群\nＭＵＴＥＤ\n1条未读\n16:45\n［有人＠我］ 架构师: 请看评审",
                L"session_item_fullwidth_atme@chatroom");
            CHECK(fullwidthMention.has_value() && fullwidthMention->muted && fullwidthMention->mention &&
                      shouldNotifyWeChatSession(*fullwidthMention),
                  "fullwidth personal mention in muted group still allowed");
        }
    }

    // 9. 闪烁事件（HSHELL_FLASH）+ UIA 交叉验证状态机与 ImAggregator 端到端集成
    {
        using namespace island::im::wechat4;

        auto makeDigest = [](const wchar_t* raw, const wchar_t* aid) {
            auto p = parseWeChat4SessionRow(raw, aid);
            CHECK(p.has_value(), "test fixture row must parse");
            return SessionDigest::fromParsed(*p);
        };

        // 9a. 仅免打扰群 / 折叠聊天 / 公众号发生变化 -> 立即抑制误报闪烁，不空等重试
        {
            FlashCrossValidator validator(4, 80);
            WeChatSessionSnapshot base;
            base.available = true;
            base.sessions.push_back(makeDigest(L"好友甲\n10:00\n早安", L"session_item_wxid_a"));
            base.sessions.push_back(makeDigest(L"摸鱼群\n消息免打扰\n1条未读\n10:01\n路人: 1", L"session_item_mute@chatroom"));
            base.sessions.push_back(makeDigest(L"微信支付\n10:02\n昨天的账单", L"session_item_gh_wxpay"));
            validator.seedBaseline(base);

            int probeCalls = 0;
            int sleepCalls = 0;
            WeChatSessionSnapshot mutedChanged = base;
            mutedChanged.sessions[1] = makeDigest(L"摸鱼群\n消息免打扰\n2条未读\n10:05\n[@所有人] 路人: 2", L"session_item_mute@chatroom");
            mutedChanged.sessions[2] = makeDigest(L"微信支付\n1条未读\n10:05\n扣款通知", L"session_item_gh_wxpay");

            auto eval = validator.validateFlash(
                [&](int) {
                    ++probeCalls;
                    return mutedChanged;
                },
                [&](int) { ++sleepCalls; });
            CHECK(eval.verdict == FlashVerdict::SuppressNoise && eval.suppressedNoiseDetected,
                  "muted + official account flash suppressed immediately");
            CHECK(probeCalls == 1 && sleepCalls == 0, "positive noise proof skips unnecessary retries");
        }

        // 9b. 有界重试等待：前 2 次快照未更新，第 3 次出现有效好友新消息 -> 放行并返回真实消息
        {
            FlashCrossValidator validator(4, 60);
            WeChatSessionSnapshot base;
            base.available = true;
            base.sessions.push_back(makeDigest(L"好友甲\n10:00\n旧消息", L"session_item_wxid_a"));
            validator.seedBaseline(base);

            WeChatSessionSnapshot updated = base;
            updated.sessions[0] = makeDigest(L"好友甲\n1条未读\n10:06\n刚发的新消息", L"session_item_wxid_a");

            int probeCalls = 0;
            int totalSleepMs = 0;
            auto eval = validator.validateFlash(
                [&](int attempt) {
                    ++probeCalls;
                    return (attempt < 2) ? base : updated;
                },
                [&](int ms) { totalSleepMs += ms; });
            CHECK(eval.verdict == FlashVerdict::NotifyWithUia && eval.matchedSession.has_value(),
                  "delayed UIA update caught within bounded retries");
            CHECK(eval.matchedSession->title == L"好友甲" && eval.matchedSession->body == L"刚发的新消息",
                  "real sender and body extracted after retry");
            CHECK(probeCalls == 3 && totalSleepMs == 120, "bounded retry count and sleep duration exact");
        }

        // 9c. UIA 持续不可用 -> 重试至上限后诚实回退 FallbackUiaUnavailable（绝不伪造）
        {
            FlashCrossValidator validator(3, 50);
            int probeCalls = 0;
            int sleepCalls = 0;
            auto eval = validator.validateFlash(
                [&](int) {
                    ++probeCalls;
                    return WeChatSessionSnapshot{false, {}};
                },
                [&](int) { ++sleepCalls; });
            CHECK(eval.verdict == FlashVerdict::FallbackUiaUnavailable && !eval.matchedSession.has_value(),
                  "UIA unavailable falls back honestly without fabrication");
            CHECK(probeCalls == 3 && sleepCalls == 2, "UIA unavailable bounded attempts respected");
        }

        // 9d. 首次无基线场景：仅免打扰未读 -> SuppressNoise；免打扰 @我 -> NotifyWithUia
        {
            FlashCrossValidator v1(2, 10);
            WeChatSessionSnapshot onlyFolded;
            onlyFolded.available = true;
            onlyFolded.sessions.push_back(makeDigest(L"折叠的聊天\n5条未读\n11:00\n闲聊", L"session_item_foldgroup"));
            auto e1 = v1.validateFlash([&](int) { return onlyFolded; }, [&](int) {});
            CHECK(e1.verdict == FlashVerdict::SuppressNoise && e1.suppressedNoiseDetected,
                  "no-baseline folded-only unread suppressed");

            FlashCrossValidator v2(2, 10);
            WeChatSessionSnapshot mutedAtMe;
            mutedAtMe.available = true;
            mutedAtMe.sessions.push_back(
                makeDigest(L"研发群\n消息免打扰\n1条未读\n11:01\n[有人@我] 架构师: 请看评审意见", L"session_item_dev@chatroom"));
            auto e2 = v2.validateFlash([&](int) { return mutedAtMe; }, [&](int) {});
            CHECK(e2.verdict == FlashVerdict::NotifyWithUia && e2.matchedSession.has_value() &&
                      e2.matchedSession->mention,
                  "no-baseline muted @me allowed");
        }

        // 9e. ImAggregator 端到端异步闪烁交叉验证（抑制 / 放行 / UIA 不可用回退）
        {
            std::atomic<int> mode{0}; // 0=suppress, 1=valid, 2=unavailable
            ImAggregator agg([&](const UiaProbeRequest&) -> UiaProbeResult {
                UiaProbeResult r;
                int m = mode.load();
                if (m == 0) {
                    r.status = UiaStatus::Empty;
                    r.suppressed = true;
                    r.hasVerifiedBody = false;
                    r.reason = L"仅免打扰会话变化，已抑制误报闪烁提醒";
                } else if (m == 1) {
                    r.status = UiaStatus::Ok;
                    r.hasVerifiedBody = true;
                    r.sender = L"李四";
                    r.body = L"合同已经发到你邮箱";
                    r.sessionKey = L"wxid_lisi";
                } else {
                    r.status = UiaStatus::Unavailable;
                    r.hasVerifiedBody = false;
                    r.suppressed = false;
                }
                return r;
            });
            ImConfig cfg;
            cfg.enabled = true;
            cfg.wechat = true;
            cfg.uiaReadBody = true;
            cfg.uiaThrottleMs = 200;
            agg.configure(cfg);

            auto waitPoll = [&](std::vector<std::wstring>& out) {
                for (int i = 0; i < 60; ++i) {
                    auto u = agg.pollUiaUpdates();
                    if (!u.empty()) {
                        out = std::move(u);
                        return true;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                return false;
            };

            // 场景 A：闪烁被 UIA 判定为免打扰/公众号误报 -> 延迟不弹窗，随后彻底抑制并清理占位会话
            mode.store(0);
            ImRawEvent flashA;
            flashA.platform = ImPlatform::WeChat;
            flashA.appId = L"Weixin.exe";
            flashA.windowTitle = L"微信";
            flashA.timestampMs = 1766201000000LL;
            flashA.windowHandle = 0x5001;
            auto ingA = agg.ingest(flashA);
            CHECK(ingA.accepted && !ingA.shouldPopup && ingA.shouldProbeUia,
                  "WeChat flash with UIA enabled defers immediate popup");
            CHECK(agg.requestUiaProbeAsync(ingA.conversationId, 20000), "flash A probe enqueued");
            std::this_thread::sleep_for(std::chrono::milliseconds(120));
            auto updA = agg.pollUiaUpdates();
            CHECK(updA.empty(), "suppressed WeChat flash emits no popup update");
            CHECK(!agg.findConversation(ingA.conversationId).has_value() && agg.snapshot().totalUnread == 0,
                  "suppressed placeholder conversation removed cleanly");

            // 场景 B：闪烁经 UIA 交叉验证确认为有效新消息 -> 弹出真实发送者、正文与 sessionKey
            mode.store(1);
            ImRawEvent flashB = flashA;
            flashB.timestampMs = 1766201005000LL;
            auto ingB = agg.ingest(flashB);
            CHECK(ingB.accepted && !ingB.shouldPopup && ingB.shouldProbeUia, "flash B deferred for UIA");
            CHECK(agg.requestUiaProbeAsync(ingB.conversationId, 21000), "flash B probe enqueued");
            std::vector<std::wstring> updB;
            CHECK(waitPoll(updB) && updB.size() == 1 && updB[0] == ingB.conversationId,
                  "verified WeChat flash emits popup update");
            auto convB = agg.findConversation(ingB.conversationId);
            CHECK(convB.has_value() && convB->sender == L"李四" && convB->body == L"合同已经发到你邮箱" &&
                      convB->sessionKey == L"wxid_lisi" && convB->bodySource == BodySource::Uia,
                  "verified WeChat flash stores real sender, body, and sessionKey");
            agg.dismissAll();

            // 场景 C：UIA 不可用 -> 诚实触发回退提醒，且绝不伪造正文
            mode.store(2);
            ImRawEvent flashC = flashA;
            flashC.timestampMs = 1766201010000LL;
            auto ingC = agg.ingest(flashC);
            CHECK(ingC.accepted && !ingC.shouldPopup && ingC.shouldProbeUia, "flash C deferred for UIA");
            CHECK(agg.requestUiaProbeAsync(ingC.conversationId, 22000), "flash C probe enqueued");
            std::vector<std::wstring> updC;
            CHECK(waitPoll(updC) && updC.size() == 1 && updC[0] == ingC.conversationId,
                  "UIA unavailable triggers honest fallback reminder");
            auto convC = agg.findConversation(ingC.conversationId);
            CHECK(convC.has_value() && convC->body.empty() && convC->bodySource == BodySource::None &&
                      convC->uiaStatus == UiaStatus::Unavailable,
                  "UIA unavailable keeps body strictly empty (zero fabrication)");

            agg.stopWorker();
        }

        // 9f. 真实集成回归：pollActiveWindows 建立基线 + 生产 evaluateWeChatUiaProbe + 首次闪烁不误弹旧未读 + TTL 过期
        {
            WeChatBaselineCache cache;
            std::mutex cacheMu;
            std::atomic<int64_t> fakeNowMs{10000};
            std::mutex snapMu;
            WeChatSessionSnapshot currentSnap;
            currentSnap.available = true;
            currentSnap.sessions.push_back(makeDigest(L"旧未读好友\n1条未读\n09:00\n很久之前的旧未读", L"session_item_wxid_old"));
            currentSnap.sessions.push_back(makeDigest(L"摸鱼群\n消息免打扰\n1条未读\n09:01\n路人: 旧噪声", L"session_item_mute@chatroom"));

            ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                return evaluateWeChatUiaProbe(
                    req,
                    cache,
                    cacheMu,
                    [&](uintptr_t, int) -> WeChatSessionSnapshot {
                        std::lock_guard<std::mutex> lk(snapMu);
                        return currentSnap;
                    },
                    [&]() -> int64_t { return fakeNowMs.load(); },
                    [](int) {},
                    5000 /* baselineTtlMs */);
            });
            agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                return {ActiveImWindow{ImPlatform::WeChat, 0x7777, L"微信"}};
            });

            ImConfig cfg;
            cfg.enabled = true;
            cfg.wechat = true;
            cfg.uiaReadBody = true;
            cfg.uiaThrottleMs = 200;
            agg.configure(cfg);

            // Step 1: 主动轮询采集首次基线（窗口已有旧普通未读 + 免打扰群）
            agg.pollActiveWindows(10000);
            for (int i = 0; i < 40; ++i) {
                auto u = agg.pollUiaUpdates();
                CHECK(u.empty(), "initial baseline pollActiveWindows must not pop up old unread");
                {
                    std::lock_guard<std::mutex> lk(cacheMu);
                    if (cache.size() == 1) break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            {
                std::lock_guard<std::mutex> lk(cacheMu);
                CHECK(cache.size() == 1, "pollActiveWindows seeded WeChat baseline cache");
            }

            // Step 2: 免打扰群新增噪声并触发首次闪烁 -> 必须命中基线分支并抑制，绝不能把“旧未读好友”当作新消息弹出
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions[1] = makeDigest(
                    L"摸鱼群\n消息免打扰\n2条未读\n09:05\n路人: 新免打扰噪声", L"session_item_mute@chatroom");
            }
            fakeNowMs.store(12000);
            ImRawEvent firstFlash;
            firstFlash.platform = ImPlatform::WeChat;
            firstFlash.appId = L"Weixin.exe";
            firstFlash.windowTitle = L"微信";
            firstFlash.timestampMs = 1766202000000LL;
            firstFlash.windowHandle = 0x7777;
            auto ing1 = agg.ingest(firstFlash);
            CHECK(ing1.accepted && !ing1.shouldPopup && ing1.shouldProbeUia, "first flash deferred");
            CHECK(agg.requestUiaProbeAsync(ing1.conversationId, 12000), "first flash probe enqueued");
            std::this_thread::sleep_for(std::chrono::milliseconds(120));
            auto upd1 = agg.pollUiaUpdates();
            CHECK(upd1.empty(), "first flash with old unread + muted noise suppressed via seeded baseline");
            CHECK(!agg.findConversation(ing1.conversationId).has_value() && agg.snapshot().totalUnread == 0,
                  "suppressed first flash placeholder cleanly removed");

            // Step 3: 真实好友发来新消息 + 闪烁 -> 放行并弹出真实新消息（而非旧未读）
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions.push_back(
                    makeDigest(L"新消息好友\n1条未读\n09:06\n刚发来的真实消息", L"session_item_wxid_new"));
            }
            fakeNowMs.store(14000);
            ImRawEvent secondFlash = firstFlash;
            secondFlash.timestampMs = 1766202003000LL;
            auto ing2 = agg.ingest(secondFlash);
            CHECK(ing2.accepted && !ing2.shouldPopup && ing2.shouldProbeUia, "second flash deferred");
            CHECK(agg.requestUiaProbeAsync(ing2.conversationId, 14000), "second flash probe enqueued");
            std::vector<std::wstring> upd2;
            for (int i = 0; i < 60; ++i) {
                upd2 = agg.pollUiaUpdates();
                if (!upd2.empty()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            CHECK(upd2.size() == 1 && upd2[0] == ing2.conversationId, "real new friend message pops up");
            auto conv2 = agg.findConversation(ing2.conversationId);
            CHECK(conv2.has_value() && conv2->sender == L"新消息好友" && conv2->body == L"刚发来的真实消息" &&
                      conv2->sessionKey == L"wxid_new",
                  "baseline diff extracted the genuinely new friend message, not old unread");

            // Step 4: 基线 TTL 过期清理验证
            {
                std::lock_guard<std::mutex> lk(cacheMu);
                CHECK(cache.getValid(0x7777, 15000, 5000).has_value(), "baseline valid within TTL");
                CHECK(!cache.getValid(0x7777, 25000, 5000).has_value() && cache.size() == 0,
                      "expired baseline evicted after TTL");
            }
            agg.stopWorker();
        }

        // 9g. 探针 A（节流拒绝入队）、队满拒绝入队、探针 B1/B2（首探在途重叠闪烁）全生命周期回归
        {
            // 探针 A：节流 5000ms，2s 后第二次闪烁入队被节流 -> 走诚实回退（不永久 pending、不伪造正文）
            {
                ImAggregator agg([](const UiaProbeRequest&) -> UiaProbeResult {
                    UiaProbeResult r;
                    r.status = UiaStatus::Empty;
                    r.suppressed = true;
                    return r;
                });
                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 5000;
                agg.configure(cfg);

                ImRawEvent f1;
                f1.platform = ImPlatform::WeChat;
                f1.appId = L"Weixin.exe";
                f1.windowTitle = L"微信";
                f1.timestampMs = 1766203000000LL;
                f1.windowHandle = 0x8001;
                auto i1 = agg.ingest(f1);
                CHECK(agg.requestUiaProbeAsync(i1.conversationId, 10000), "probe A first flash enqueued");
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                CHECK(agg.pollUiaUpdates().empty(), "probe A first flash suppressed");

                ImRawEvent f2 = f1;
                f2.timestampMs = 1766203002000LL; // 2s later (>1500ms dedupe, <5000ms throttle)
                auto i2 = agg.ingest(f2);
                CHECK(i2.accepted && !i2.shouldPopup && i2.shouldProbeUia, "probe A second flash ingested");
                CHECK(!agg.requestUiaProbeAsync(i2.conversationId, 12000), "probe A second flash throttled");

                auto u2 = agg.pollUiaUpdates();
                CHECK(u2.size() == 1 && u2[0] == i2.conversationId,
                      "probe A throttled flash emits honest fallback update");
                auto c2 = agg.findConversation(i2.conversationId);
                CHECK(c2.has_value() && !c2->pendingFlashVerification && !c2->flashCreatedPlaceholder &&
                          c2->body.empty() && c2->bodySource == BodySource::None &&
                          c2->uiaStatus == UiaStatus::Throttled,
                      "probe A leaves no permanent pending/placeholder and fabricates zero body");
                agg.stopWorker();
            }

            // 队满拒绝入队（pending >= 16）-> 走诚实回退
            {
                std::mutex gateMu;
                std::condition_variable gateCv;
                bool workerEntered = false;
                bool releaseWorker = false;
                ImAggregator agg([&](const UiaProbeRequest&) -> UiaProbeResult {
                    {
                        std::unique_lock<std::mutex> lk(gateMu);
                        workerEntered = true;
                        gateCv.notify_all();
                        gateCv.wait(lk, [&]() { return releaseWorker; });
                    }
                    UiaProbeResult r;
                    r.status = UiaStatus::Empty;
                    r.suppressed = true;
                    return r;
                });
                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.feishu = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 200;
                agg.configure(cfg);

                // 先占满 worker 线程（1 个执行中）+ 16 个 pending 队列槽位
                for (int k = 0; k < 17; ++k) {
                    ImRawEvent filler;
                    filler.platform = ImPlatform::Feishu;
                    filler.appId = L"Feishu.exe";
                    filler.sender = L"Filler" + std::to_wstring(k);
                    filler.timestampMs = 1766204000000LL + k * 1000LL;
                    filler.windowHandle = 0x9000 + static_cast<uintptr_t>(k);
                    auto fi = agg.ingest(filler);
                    CHECK(agg.requestUiaProbeAsync(fi.conversationId, 30000 + k), "filler queued");
                    if (k == 0) {
                        std::unique_lock<std::mutex> lk(gateMu);
                        gateCv.wait_for(lk, std::chrono::seconds(2), [&]() { return workerEntered; });
                    }
                }

                ImRawEvent wx;
                wx.platform = ImPlatform::WeChat;
                wx.appId = L"Weixin.exe";
                wx.windowTitle = L"微信";
                wx.timestampMs = 1766204050000LL;
                wx.windowHandle = 0x9999;
                auto iwx = agg.ingest(wx);
                CHECK(!agg.requestUiaProbeAsync(iwx.conversationId, 31000), "queue-full rejects WeChat probe");
                auto uwx = agg.pollUiaUpdates();
                CHECK(uwx.size() == 1 && uwx[0] == iwx.conversationId, "queue-full triggers honest fallback");
                auto cwx = agg.findConversation(iwx.conversationId);
                CHECK(cwx.has_value() && !cwx->pendingFlashVerification && !cwx->flashCreatedPlaceholder &&
                          cwx->body.empty() && cwx->bodySource == BodySource::None,
                      "queue-full fallback clears pending/placeholder with zero fabrication");

                {
                    std::lock_guard<std::mutex> lk(gateMu);
                    releaseWorker = true;
                }
                gateCv.notify_all();
                agg.stopWorker();
            }

            // 探针 B1：首探仍在途，2s 后第二次闪烁进入并成功入队且被抑制 -> 占位彻底清除，无幽灵未读
            {
                std::mutex gateMu;
                std::condition_variable gateCv;
                bool firstEntered = false;
                bool releaseFirst = false;
                std::atomic<int> calls{0};
                ImAggregator agg([&](const UiaProbeRequest&) -> UiaProbeResult {
                    int c = ++calls;
                    if (c == 1) {
                        std::unique_lock<std::mutex> lk(gateMu);
                        firstEntered = true;
                        gateCv.notify_all();
                        gateCv.wait(lk, [&]() { return releaseFirst; });
                    }
                    UiaProbeResult r;
                    r.status = UiaStatus::Empty;
                    r.suppressed = true;
                    return r;
                });
                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 200;
                agg.configure(cfg);

                ImRawEvent f1;
                f1.platform = ImPlatform::WeChat;
                f1.appId = L"Weixin.exe";
                f1.windowTitle = L"微信";
                f1.timestampMs = 1766205000000LL;
                f1.windowHandle = 0x8101;
                auto i1 = agg.ingest(f1);
                CHECK(agg.requestUiaProbeAsync(i1.conversationId, 40000), "probe B1 first flash enqueued");
                {
                    std::unique_lock<std::mutex> lk(gateMu);
                    gateCv.wait_for(lk, std::chrono::seconds(2), [&]() { return firstEntered; });
                }

                // 首探仍在途时，2s 后第二次闪烁进入
                ImRawEvent f2 = f1;
                f2.timestampMs = 1766205002000LL;
                auto i2 = agg.ingest(f2);
                CHECK(i2.accepted && !i2.shouldPopup && i2.shouldProbeUia, "probe B1 second flash ingested");
                CHECK(agg.requestUiaProbeAsync(i2.conversationId, 42000), "probe B1 second flash enqueued");
                {
                    auto mid = agg.findConversation(i2.conversationId);
                    CHECK(mid.has_value() && mid->flashCreatedPlaceholder && mid->pendingFlashCount == 2,
                          "probe B1 preserves flashCreatedPlaceholder and tracks pendingFlashCount=2");
                }

                {
                    std::lock_guard<std::mutex> lk(gateMu);
                    releaseFirst = true;
                }
                gateCv.notify_all();

                for (int i = 0; i < 60; ++i) {
                    auto u = agg.pollUiaUpdates();
                    CHECK(u.empty(), "probe B1 suppressed overlapping flashes emit no popup");
                    if (calls.load() >= 2 && !agg.findConversation(i2.conversationId).has_value()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                CHECK(!agg.findConversation(i2.conversationId).has_value() && agg.snapshot().totalUnread == 0,
                      "probe B1 removes placeholder completely with zero ghost unread");
                agg.stopWorker();
            }

            // 探针 B2：首探仍在途，2s 后第二次闪烁进入但被节流 -> 走诚实回退，随后首探旧结果被安全淘汰不破坏状态
            {
                std::mutex gateMu;
                std::condition_variable gateCv;
                bool firstEntered = false;
                bool releaseFirst = false;
                ImAggregator agg([&](const UiaProbeRequest&) -> UiaProbeResult {
                    {
                        std::unique_lock<std::mutex> lk(gateMu);
                        firstEntered = true;
                        gateCv.notify_all();
                        gateCv.wait(lk, [&]() { return releaseFirst; });
                    }
                    UiaProbeResult r;
                    r.status = UiaStatus::Empty;
                    r.suppressed = true;
                    return r;
                });
                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 5000;
                agg.configure(cfg);

                ImRawEvent f1;
                f1.platform = ImPlatform::WeChat;
                f1.appId = L"Weixin.exe";
                f1.windowTitle = L"微信";
                f1.timestampMs = 1766206000000LL;
                f1.windowHandle = 0x8201;
                auto i1 = agg.ingest(f1);
                CHECK(agg.requestUiaProbeAsync(i1.conversationId, 50000), "probe B2 first flash enqueued");
                {
                    std::unique_lock<std::mutex> lk(gateMu);
                    gateCv.wait_for(lk, std::chrono::seconds(2), [&]() { return firstEntered; });
                }

                ImRawEvent f2 = f1;
                f2.timestampMs = 1766206002000LL;
                auto i2 = agg.ingest(f2);
                CHECK(!agg.requestUiaProbeAsync(i2.conversationId, 52000), "probe B2 second flash throttled");
                auto u2 = agg.pollUiaUpdates();
                CHECK(u2.size() == 1 && u2[0] == i2.conversationId,
                      "probe B2 throttled overlapping flash emits honest fallback instead of swallowing");

                {
                    std::lock_guard<std::mutex> lk(gateMu);
                    releaseFirst = true;
                }
                gateCv.notify_all();
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                CHECK(agg.pollUiaUpdates().empty(), "probe B2 stale gen1 result ignored cleanly");
                auto c2 = agg.findConversation(i2.conversationId);
                CHECK(c2.has_value() && !c2->pendingFlashVerification && c2->body.empty() &&
                          c2->uiaStatus == UiaStatus::Throttled,
                      "probe B2 state remains clean after stale gen1 completion");
                agg.stopWorker();
            }
        }

        // 9h. probe_dup 回归：同一条新消息经闪烁与后台 poll 不得重复通知（updates=1, conv=1, totalUnread=1）
        {
            WeChatBaselineCache cache;
            std::mutex cacheMu;
            std::atomic<int64_t> fakeNowMs{10000};
            std::mutex snapMu;
            WeChatSessionSnapshot currentSnap;
            currentSnap.available = true;
            currentSnap.sessions.push_back(makeDigest(L"旧好友\n1条未读\n09:00\n旧消息", L"session_item_wxid_old"));

            ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                return evaluateWeChatUiaProbe(
                    req,
                    cache,
                    cacheMu,
                    [&](uintptr_t, int) -> WeChatSessionSnapshot {
                        std::lock_guard<std::mutex> lk(snapMu);
                        return currentSnap;
                    },
                    [&]() -> int64_t { return fakeNowMs.load(); },
                    [](int) {},
                    60000);
            });
            agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                return {ActiveImWindow{ImPlatform::WeChat, 0x7888, L"微信"}};
            });

            ImConfig cfg;
            cfg.enabled = true;
            cfg.wechat = true;
            cfg.uiaReadBody = true;
            cfg.uiaThrottleMs = 200;
            agg.configure(cfg);

            // Step 1: 首 poll 建基线 -> updates=0
            agg.pollActiveWindows(10000);
            for (int i = 0; i < 40; ++i) {
                CHECK(agg.pollUiaUpdates().empty(), "probe_dup initial poll emits 0 updates");
                {
                    std::lock_guard<std::mutex> lk(cacheMu);
                    if (cache.size() == 1) break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }

            // Step 2: 同一条新消息先经闪烁通道通知 -> updates=1, conv=1, totalUnread=1
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions[0] = makeDigest(L"旧好友\n2条未读\n09:05\n刚发来的新消息", L"session_item_wxid_old");
            }
            fakeNowMs.store(12000);
            ImRawEvent flashEv;
            flashEv.platform = ImPlatform::WeChat;
            flashEv.appId = L"Weixin.exe";
            flashEv.windowTitle = L"微信";
            flashEv.timestampMs = 1766207000000LL;
            flashEv.windowHandle = 0x7888;
            auto ing = agg.ingest(flashEv);
            CHECK(ing.accepted && !ing.shouldPopup && ing.shouldProbeUia, "probe_dup flash ingested");
            CHECK(agg.requestUiaProbeAsync(ing.conversationId, 12000), "probe_dup flash probe queued");

            std::vector<std::wstring> totalUpdates;
            for (int i = 0; i < 60; ++i) {
                auto u = agg.pollUiaUpdates();
                totalUpdates.insert(totalUpdates.end(), u.begin(), u.end());
                if (!totalUpdates.empty()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            CHECK(totalUpdates.size() == 1, "probe_dup flash notifies once");

            // Step 3: 下一轮后台 poll 运行 -> 跨通道去重抑制重复通知
            fakeNowMs.store(15000);
            agg.pollActiveWindows(15000);
            std::this_thread::sleep_for(std::chrono::milliseconds(120));
            auto pollUpd = agg.pollUiaUpdates();
            totalUpdates.insert(totalUpdates.end(), pollUpd.begin(), pollUpd.end());

            auto snapAfter = agg.snapshot();
            CHECK(totalUpdates.size() == 1 && snapAfter.conversations.size() == 1 && snapAfter.totalUnread == 1,
                  "probe_dup flash + poll emits exactly 1 update, 1 conversation, and totalUnread=1");
            CHECK(snapAfter.conversations[0].sender == L"旧好友" &&
                      snapAfter.conversations[0].body == L"刚发来的新消息" &&
                      snapAfter.conversations[0].sessionKey == L"wxid_old",
                  "probe_dup preserves verified sender, body, and sessionKey");

            // Step 4: 反向顺序（poll 先发，延迟闪烁后到）也必须去重
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions.insert(
                    currentSnap.sessions.begin(),
                    makeDigest(L"好友乙\n1条未读\n09:06\n另一条真正的新消息", L"session_item_wxid_beta"));
            }
            fakeNowMs.store(18000);
            agg.pollActiveWindows(18000);
            std::vector<std::wstring> pollUpd2;
            for (int i = 0; i < 60; ++i) {
                pollUpd2 = agg.pollUiaUpdates();
                if (!pollUpd2.empty()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            CHECK(pollUpd2.size() == 1, "probe_dup genuinely new message via poll still notifies once");
            const int unreadBeforeLateFlash = agg.snapshot().totalUnread;
            const size_t convsBeforeLateFlash = agg.snapshot().conversations.size();

            // 模拟延迟闪烁与 poll 拿到完全相同的 (sessionKey, sender, body)
            ImRawEvent lateFlash = flashEv;
            lateFlash.windowTitle = L"微信";
            lateFlash.timestampMs = 1766207010000LL;
            auto ingLate = agg.ingest(lateFlash);
            UiaProbeResult dupFlashRes;
            dupFlashRes.status = UiaStatus::Ok;
            dupFlashRes.hasVerifiedBody = true;
            dupFlashRes.sender = L"好友乙";
            dupFlashRes.body = L"另一条真正的新消息";
            dupFlashRes.sessionKey = L"wxid_beta";
            CHECK(!agg.applyUiaResult(ingLate.conversationId, ingLate.generation, dupFlashRes),
                  "probe_dup late flash matching already-notified poll message is deduplicated");
            CHECK(agg.snapshot().totalUnread == unreadBeforeLateFlash &&
                      agg.snapshot().conversations.size() == convsBeforeLateFlash,
                  "probe_dup late duplicate flash leaves unread and conversation count unchanged");

            agg.stopWorker();
        }

        // 9i. probe_async2 回归：gen1 已完成 NotifyWithUia 但未 drain，gen2 入队并被 Suppressed -> 已验消息必须保留并投递
        {
            std::atomic<int> callIdx{0};
            std::atomic<int> completedCount{0};
            ImAggregator agg([&](const UiaProbeRequest&) -> UiaProbeResult {
                int idx = ++callIdx;
                UiaProbeResult r;
                if (idx == 1) {
                    r.status = UiaStatus::Ok;
                    r.hasVerifiedBody = true;
                    r.sender = L"李四";
                    r.body = L"合同已经发到你邮箱";
                    r.sessionKey = L"wxid_lisi";
                } else {
                    r.status = UiaStatus::Empty;
                    r.suppressed = true;
                    r.hasVerifiedBody = false;
                    r.reason = L"仅免打扰会话变化，已抑制误报闪烁提醒";
                }
                ++completedCount;
                return r;
            });

            ImConfig cfg;
            cfg.enabled = true;
            cfg.wechat = true;
            cfg.uiaReadBody = true;
            cfg.uiaThrottleMs = 200;
            agg.configure(cfg);

            ImRawEvent f1;
            f1.platform = ImPlatform::WeChat;
            f1.appId = L"Weixin.exe";
            f1.windowTitle = L"微信";
            f1.timestampMs = 1766208000000LL;
            f1.windowHandle = 0x8301;
            auto i1 = agg.ingest(f1);
            CHECK(agg.requestUiaProbeAsync(i1.conversationId, 60000), "probe_async2 gen1 enqueued");
            for (int i = 0; i < 60 && completedCount.load() < 1; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            CHECK(completedCount.load() == 1, "probe_async2 gen1 completed before drain");

            // gen1 尚未 drain，此时 gen2 入队并被 Suppressed
            ImRawEvent f2 = f1;
            f2.timestampMs = 1766208002000LL;
            auto i2 = agg.ingest(f2);
            CHECK(agg.requestUiaProbeAsync(i2.conversationId, 62000), "probe_async2 gen2 enqueued");
            for (int i = 0; i < 60 && completedCount.load() < 2; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            CHECK(completedCount.load() == 2, "probe_async2 gen2 completed before drain");

            auto upd = agg.pollUiaUpdates();
            auto snap = agg.snapshot();
            CHECK(upd.size() == 1 && upd[0] == i1.conversationId,
                  "probe_async2 delivers verified gen1 update instead of dropping it");
            CHECK(snap.conversations.size() == 1 && snap.totalUnread == 1,
                  "probe_async2 gen2 suppression only subtracts its own placeholder, preserving gen1");
            CHECK(snap.conversations[0].sender == L"李四" &&
                      snap.conversations[0].body == L"合同已经发到你邮箱" &&
                      snap.conversations[0].bodySource == BodySource::Uia &&
                      !snap.conversations[0].pendingFlashVerification &&
                      snap.conversations[0].pendingFlashCount == 0,
                  "probe_async2 preserves verified body and clears pending flash state cleanly");

            // 逆序验证：gen2 Suppressed 先应用、gen1 NotifyWithUia 后应用
            agg.dismissAll();
            ImRawEvent r1 = f1;
            r1.timestampMs = 1766208010000LL;
            auto ir1 = agg.ingest(r1);
            ImRawEvent r2 = f1;
            r2.timestampMs = 1766208012000LL;
            auto ir2 = agg.ingest(r2);
            UiaProbeResult supRes;
            supRes.status = UiaStatus::Empty;
            supRes.suppressed = true;
            UiaProbeResult okRes;
            okRes.status = UiaStatus::Ok;
            okRes.hasVerifiedBody = true;
            okRes.sender = L"王五";
            okRes.body = L"方案已确认";
            okRes.sessionKey = L"wxid_wangwu";

            CHECK(!agg.applyUiaResult(ir2.conversationId, ir2.generation, supRes),
                  "out-of-order gen2 suppressed returns false");
            CHECK(agg.findConversation(ir1.conversationId).has_value() &&
                      agg.findConversation(ir1.conversationId)->unreadCount == 1,
                  "out-of-order gen2 suppressed keeps gen1 placeholder intact");
            CHECK(agg.applyUiaResult(ir1.conversationId, ir1.generation, okRes),
                  "out-of-order gen1 verified result still delivers cleanly");
            auto convRev = agg.findConversation(ir1.conversationId);
            CHECK(convRev.has_value() && convRev->unreadCount == 1 && convRev->body == L"方案已确认" &&
                      !convRev->pendingFlashVerification && convRev->pendingFlashCount == 0,
                  "out-of-order gen1 preserves unread=1 and verified body");

            agg.stopWorker();
        }

        // 9j. dedup3 回归：同名不同 wxid 且同正文（正/反向）、同人同文未读 1->2、同 key 改名同正文均不漏通知/不漏计未读
        {
            // 子场景 A：同名不同 wxid 且同正文 —— poll A 后 flash B，双方都必须通知且 totalUnread=2
            {
                WeChatBaselineCache cache;
                std::mutex cacheMu;
                std::atomic<int64_t> fakeNowMs{10000};
                std::mutex snapMu;
                WeChatSessionSnapshot currentSnap;
                currentSnap.available = true;

                ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                    return evaluateWeChatUiaProbe(
                        req,
                        cache,
                        cacheMu,
                        [&](uintptr_t, int) -> WeChatSessionSnapshot {
                            std::lock_guard<std::mutex> lk(snapMu);
                            return currentSnap;
                        },
                        [&]() -> int64_t { return fakeNowMs.load(); },
                        [](int) {},
                        60000);
                });
                agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                    return {ActiveImWindow{ImPlatform::WeChat, 0x7901, L"微信"}};
                });

                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 200;
                agg.configure(cfg);

                // 首 poll 建空基线
                agg.pollActiveWindows(10000);
                for (int i = 0; i < 40; ++i) {
                    (void)agg.pollUiaUpdates();
                    {
                        std::lock_guard<std::mutex> lk(cacheMu);
                        if (cache.size() == 1) break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }

                // Poll A (wxid_a, "小明", "你好", 1条未读)
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions.push_back(
                        makeDigest(L"小明\n1条未读\n10:01\n你好", L"session_item_wxid_a"));
                }
                fakeNowMs.store(12000);
                agg.pollActiveWindows(12000);
                std::vector<std::wstring> updA;
                for (int i = 0; i < 60; ++i) {
                    updA = agg.pollUiaUpdates();
                    if (!updA.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                CHECK(updA.size() == 1 && agg.snapshot().totalUnread == 1,
                      "dedup3 poll A notifies once with totalUnread=1");

                // Flash B (wxid_b, 同名 "小明", 同正文 "你好", 1条未读)
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions.insert(
                        currentSnap.sessions.begin(),
                        makeDigest(L"小明\n1条未读\n10:02\n你好", L"session_item_wxid_b"));
                }
                fakeNowMs.store(14000);
                ImRawEvent flashB;
                flashB.platform = ImPlatform::WeChat;
                flashB.appId = L"Weixin.exe";
                flashB.windowTitle = L"微信";
                flashB.timestampMs = 1766209000000LL;
                flashB.windowHandle = 0x7901;
                auto ingB = agg.ingest(flashB);
                CHECK(agg.requestUiaProbeAsync(ingB.conversationId, 14000), "dedup3 flash B queued");
                std::vector<std::wstring> updB;
                for (int i = 0; i < 60; ++i) {
                    updB = agg.pollUiaUpdates();
                    if (!updB.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                auto snapAB = agg.snapshot();
                CHECK(updB.size() == 1 && snapAB.conversations.size() == 2 && snapAB.totalUnread == 2,
                      "dedup3 same-sender different-wxid poll A then flash B notifies both with totalUnread=2");
                agg.stopWorker();
            }

            // 子场景 B：反向（flash A 后 poll B，同名不同 wxid 且同正文）-> 均通知且 totalUnread=2
            {
                WeChatBaselineCache cache;
                std::mutex cacheMu;
                std::atomic<int64_t> fakeNowMs{10000};
                std::mutex snapMu;
                WeChatSessionSnapshot currentSnap;
                currentSnap.available = true;

                ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                    return evaluateWeChatUiaProbe(
                        req,
                        cache,
                        cacheMu,
                        [&](uintptr_t, int) -> WeChatSessionSnapshot {
                            std::lock_guard<std::mutex> lk(snapMu);
                            return currentSnap;
                        },
                        [&]() -> int64_t { return fakeNowMs.load(); },
                        [](int) {},
                        60000);
                });
                agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                    return {ActiveImWindow{ImPlatform::WeChat, 0x7902, L"微信"}};
                });

                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 200;
                agg.configure(cfg);

                // 首 poll 建空基线
                agg.pollActiveWindows(10000);
                for (int i = 0; i < 40; ++i) {
                    (void)agg.pollUiaUpdates();
                    {
                        std::lock_guard<std::mutex> lk(cacheMu);
                        if (cache.size() == 1) break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }

                // Flash A (wxid_a, "小红", "收到")
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions.push_back(
                        makeDigest(L"小红\n1条未读\n10:05\n收到", L"session_item_wxid_red_a"));
                }
                fakeNowMs.store(12000);
                ImRawEvent flashA;
                flashA.platform = ImPlatform::WeChat;
                flashA.appId = L"Weixin.exe";
                flashA.windowTitle = L"微信";
                flashA.timestampMs = 1766209100000LL;
                flashA.windowHandle = 0x7902;
                auto ingA = agg.ingest(flashA);
                CHECK(agg.requestUiaProbeAsync(ingA.conversationId, 12000), "dedup3 reverse flash A queued");
                std::vector<std::wstring> updA;
                for (int i = 0; i < 60; ++i) {
                    updA = agg.pollUiaUpdates();
                    if (!updA.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                CHECK(updA.size() == 1 && agg.snapshot().totalUnread == 1,
                      "dedup3 reverse flash A notifies once");

                // Poll B (wxid_b, 同名 "小红", 同正文 "收到")
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions.insert(
                        currentSnap.sessions.begin(),
                        makeDigest(L"小红\n1条未读\n10:06\n收到", L"session_item_wxid_red_b"));
                }
                fakeNowMs.store(15000);
                agg.pollActiveWindows(15000);
                std::vector<std::wstring> updB;
                for (int i = 0; i < 60; ++i) {
                    updB = agg.pollUiaUpdates();
                    if (!updB.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                auto snapRev = agg.snapshot();
                CHECK(updB.size() == 1 && snapRev.conversations.size() == 2 && snapRev.totalUnread == 2,
                      "dedup3 reverse flash A then poll B notifies both with totalUnread=2");
                agg.stopWorker();
            }

            // 子场景 C & D：同人同文未读 1->2 必须再次通知并累加未读；同 key 改名但同正文必须更新名称并通知
            {
                WeChatBaselineCache cache;
                std::mutex cacheMu;
                std::atomic<int64_t> fakeNowMs{10000};
                std::mutex snapMu;
                WeChatSessionSnapshot currentSnap;
                currentSnap.available = true;

                ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                    return evaluateWeChatUiaProbe(
                        req,
                        cache,
                        cacheMu,
                        [&](uintptr_t, int) -> WeChatSessionSnapshot {
                            std::lock_guard<std::mutex> lk(snapMu);
                            return currentSnap;
                        },
                        [&]() -> int64_t { return fakeNowMs.load(); },
                        [](int) {},
                        60000);
                });
                agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                    return {ActiveImWindow{ImPlatform::WeChat, 0x7903, L"微信"}};
                });

                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 200;
                agg.configure(cfg);

                // 首 poll 建空基线
                agg.pollActiveWindows(10000);
                for (int i = 0; i < 40; ++i) {
                    (void)agg.pollUiaUpdates();
                    {
                        std::lock_guard<std::mutex> lk(cacheMu);
                        if (cache.size() == 1) break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }

                // Round 1: 1条未读 "在吗"
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions.push_back(
                        makeDigest(L"老王\n1条未读\n10:10\n在吗", L"session_item_wxid_wang"));
                }
                fakeNowMs.store(12000);
                agg.pollActiveWindows(12000);
                std::vector<std::wstring> r1;
                for (int i = 0; i < 60; ++i) {
                    r1 = agg.pollUiaUpdates();
                    if (!r1.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                CHECK(r1.size() == 1 && agg.snapshot().totalUnread == 1, "dedup3 round 1 unread=1 notified");

                // Round 2: 同人同文 "在吗"，快照变为 2条未读 -> 必须通知且 unread=2
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions[0] =
                        makeDigest(L"老王\n2条未读\n10:11\n在吗", L"session_item_wxid_wang");
                }
                fakeNowMs.store(15000);
                agg.pollActiveWindows(15000);
                std::vector<std::wstring> r2;
                for (int i = 0; i < 60; ++i) {
                    r2 = agg.pollUiaUpdates();
                    if (!r2.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                auto snap2 = agg.snapshot();
                CHECK(r2.size() == 1 && snap2.conversations.size() == 1 && snap2.totalUnread == 2 &&
                          snap2.conversations[0].unreadCount == 2,
                      "dedup3 same-sender same-body unread 1->2 notifies and stores unread=2");

                // Round 3: 同 key 仅改名（"老王" -> "王总"）同正文 "在吗" 且 observed 未增 -> 仅刷新显示名，不累加未读、不误弹窗
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions[0] =
                        makeDigest(L"王总\n2条未读\n10:12\n在吗", L"session_item_wxid_wang");
                }
                fakeNowMs.store(18000);
                agg.pollActiveWindows(18000);
                std::vector<std::wstring> r3;
                for (int i = 0; i < 40; ++i) {
                    auto u = agg.pollUiaUpdates();
                    r3.insert(r3.end(), u.begin(), u.end());
                    if (agg.snapshot().conversations[0].sender == L"王总") break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                auto snap3 = agg.snapshot();
                CHECK(r3.empty() && snap3.conversations.size() == 1 &&
                          snap3.conversations[0].sender == L"王总" &&
                          snap3.totalUnread == 2 && snap3.conversations[0].unreadCount == 2,
                      "rename-only with same body and unchanged unread refreshes display name without adding unread or popping up");
                agg.stopWorker();
            }
        }

        // 9k. dedup4 回归：首条到账 unread=1 -> markRead 清零 -> 空 poll 后同一好友再发同文 1 条未读 -> 必须重新通知且 unread=1
        {
            WeChatBaselineCache cache;
            std::mutex cacheMu;
            std::atomic<int64_t> fakeNowMs{10000};
            std::mutex snapMu;
            WeChatSessionSnapshot currentSnap;
            currentSnap.available = true;

            ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                return evaluateWeChatUiaProbe(
                    req,
                    cache,
                    cacheMu,
                    [&](uintptr_t, int) -> WeChatSessionSnapshot {
                        std::lock_guard<std::mutex> lk(snapMu);
                        return currentSnap;
                    },
                    [&]() -> int64_t { return fakeNowMs.load(); },
                    [](int) {},
                    60000);
            });
            agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                return {ActiveImWindow{ImPlatform::WeChat, 0x7904, L"微信"}};
            });

            ImConfig cfg;
            cfg.enabled = true;
            cfg.wechat = true;
            cfg.uiaReadBody = true;
            cfg.uiaThrottleMs = 200;
            agg.configure(cfg);

            // 首 poll 建空基线
            agg.pollActiveWindows(10000);
            for (int i = 0; i < 40; ++i) {
                (void)agg.pollUiaUpdates();
                {
                    std::lock_guard<std::mutex> lk(cacheMu);
                    if (cache.size() == 1) break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }

            // Step 1: 首条到账 unread=1
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions.push_back(makeDigest(L"好友丁\n1条未读\n11:00\n收到", L"session_item_wxid_ding"));
            }
            fakeNowMs.store(12000);
            agg.pollActiveWindows(12000);
            std::vector<std::wstring> u1;
            for (int i = 0; i < 60; ++i) {
                u1 = agg.pollUiaUpdates();
                if (!u1.empty()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            CHECK(u1.size() == 1 && agg.snapshot().totalUnread == 1, "dedup4 first message notified with unread=1");

            // Step 2: markRead 清零 + 空 poll（模拟用户已在微信中读完会话）
            CHECK(agg.markRead(u1[0]), "dedup4 markRead succeeds");
            CHECK(agg.snapshot().totalUnread == 0, "dedup4 totalUnread cleared to 0");
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions.clear();
            }
            fakeNowMs.store(15000);
            agg.pollActiveWindows(15000);
            std::this_thread::sleep_for(std::chrono::milliseconds(120));
            CHECK(agg.pollUiaUpdates().empty(), "dedup4 empty poll emits 0 updates");

            // Step 3: 同一好友再发完全相同正文 "收到"（1条未读）-> 必须重新通知且 finalUnread=1
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions.push_back(makeDigest(L"好友丁\n1条未读\n11:02\n收到", L"session_item_wxid_ding"));
            }
            fakeNowMs.store(18000);
            agg.pollActiveWindows(18000);
            std::vector<std::wstring> u2;
            for (int i = 0; i < 60; ++i) {
                u2 = agg.pollUiaUpdates();
                if (!u2.empty()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            auto snapAfter = agg.snapshot();
            CHECK(u2.size() == 1 && snapAfter.totalUnread == 1 &&
                      snapAfter.conversations.size() == 1 && snapAfter.conversations[0].unreadCount == 1,
                  "dedup4 same friend sending identical text after markRead + empty poll notifies with finalUnread=1");

            // Step 4: 不调用 markRead、仅由空 poll 清除未读后再发同文 -> 重通知且不累加旧未读（unread 仍为 1 而非 2）
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions.clear();
            }
            fakeNowMs.store(21000);
            agg.pollActiveWindows(21000);
            std::this_thread::sleep_for(std::chrono::milliseconds(120));
            CHECK(agg.pollUiaUpdates().empty() && agg.snapshot().totalUnread == 0,
                  "empty poll without explicit markRead clears unread to 0");
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions.push_back(makeDigest(L"好友丁\n1条未读\n11:05\n收到", L"session_item_wxid_ding"));
            }
            fakeNowMs.store(24000);
            agg.pollActiveWindows(24000);
            std::vector<std::wstring> u3;
            for (int i = 0; i < 60; ++i) {
                u3 = agg.pollUiaUpdates();
                if (!u3.empty()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            auto snapAfterEmpty = agg.snapshot();
            CHECK(u3.size() == 1 && snapAfterEmpty.totalUnread == 1 &&
                      snapAfterEmpty.conversations.size() == 1 && snapAfterEmpty.conversations[0].unreadCount == 1,
                  "empty poll re-notification does NOT accumulate stale unread");
            agg.stopWorker();
        }

        // 9l. dedup5 回归：其他会话 B 仍存在时，会话 A 消失后再发同文 1 条未读 -> 逐快照清零 A 基线并重新通知 A
        {
            WeChatBaselineCache cache;
            std::mutex cacheMu;
            std::atomic<int64_t> fakeNowMs{10000};
            std::mutex snapMu;
            WeChatSessionSnapshot currentSnap;
            currentSnap.available = true;

            ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                return evaluateWeChatUiaProbe(
                    req,
                    cache,
                    cacheMu,
                    [&](uintptr_t, int) -> WeChatSessionSnapshot {
                        std::lock_guard<std::mutex> lk(snapMu);
                        return currentSnap;
                    },
                    [&]() -> int64_t { return fakeNowMs.load(); },
                    [](int) {},
                    60000);
            });
            agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                return {ActiveImWindow{ImPlatform::WeChat, 0x7905, L"微信"}};
            });

            ImConfig cfg;
            cfg.enabled = true;
            cfg.wechat = true;
            cfg.uiaReadBody = true;
            cfg.uiaThrottleMs = 200;
            agg.configure(cfg);

            // 首 poll 建空基线
            agg.pollActiveWindows(10000);
            for (int i = 0; i < 40; ++i) {
                (void)agg.pollUiaUpdates();
                {
                    std::lock_guard<std::mutex> lk(cacheMu);
                    if (cache.size() == 1) break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }

            // Step 1: A 到账（1条未读，"在吗"）
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions = {makeDigest(L"好友A\n1条未读\n12:00\n在吗", L"session_item_wxid_a")};
            }
            fakeNowMs.store(12000);
            agg.pollActiveWindows(12000);
            std::vector<std::wstring> step1;
            for (int i = 0; i < 60; ++i) {
                step1 = agg.pollUiaUpdates();
                if (!step1.empty()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            CHECK(step1.size() == 1 && agg.snapshot().totalUnread == 1, "dedup5 step1: A arrives with unread=1");

            // Step 2: A 消失（已被用户读完），快照仅余 B（poll 非 Empty！）
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions = {makeDigest(L"好友B\n1条未读\n12:01\n晚安", L"session_item_wxid_b")};
            }
            fakeNowMs.store(15000);
            agg.pollActiveWindows(15000);
            std::vector<std::wstring> step2;
            for (int i = 0; i < 60; ++i) {
                step2 = agg.pollUiaUpdates();
                if (!step2.empty()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            auto snapStep2 = agg.snapshot();
            int aUnreadStep2 = -1;
            int bUnreadStep2 = -1;
            for (const auto& c : snapStep2.conversations) {
                if (c.sessionKey == L"wxid_a") aUnreadStep2 = c.unreadCount;
                if (c.sessionKey == L"wxid_b") bUnreadStep2 = c.unreadCount;
            }
            CHECK(step2.size() == 1 && aUnreadStep2 == 0 && bUnreadStep2 == 1 && snapStep2.totalUnread == 1,
                  "dedup5 step2: B notifies while disappeared A is reconciled to unread=0 even though poll is non-Empty");

            // Step 3: A 再现完全相同正文 "在吗"（1条未读），同时 B 仍存在 -> A 必须再次通知，A unread=1, totalUnread=2
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions = {
                    makeDigest(L"好友A\n1条未读\n12:03\n在吗", L"session_item_wxid_a"),
                    makeDigest(L"好友B\n1条未读\n12:01\n晚安", L"session_item_wxid_b"),
                };
            }
            fakeNowMs.store(18000);
            agg.pollActiveWindows(18000);
            std::vector<std::wstring> step3;
            for (int i = 0; i < 60; ++i) {
                step3 = agg.pollUiaUpdates();
                if (!step3.empty()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            auto snapStep3 = agg.snapshot();
            int aUnreadStep3 = -1;
            int bUnreadStep3 = -1;
            for (const auto& c : snapStep3.conversations) {
                if (c.sessionKey == L"wxid_a") aUnreadStep3 = c.unreadCount;
                if (c.sessionKey == L"wxid_b") bUnreadStep3 = c.unreadCount;
            }
            CHECK(step3.size() == 1 && step3[0] == L"wechat:wxid_a" &&
                      aUnreadStep3 == 1 && bUnreadStep3 == 1 && snapStep3.totalUnread == 2,
                  "dedup5 step3: A reappearing with same text while B persists notifies again with A unread=1 and totalUnread=2");
            agg.stopWorker();
        }

        // 9m. dedup6 回归：部分已读 -> 同文新消息、已读后多条增量、多会话部分回落
        {
            WeChatBaselineCache cache;
            std::mutex cacheMu;
            std::atomic<int64_t> fakeNowMs{30000};
            std::mutex snapMu;
            WeChatSessionSnapshot currentSnap;
            currentSnap.available = true;
            currentSnap.sessions = {makeDigest(L"旧基线好友\n1条未读\n11:50\n旧消息", L"session_item_wxid_base")};

            ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                return evaluateWeChatUiaProbe(
                    req,
                    cache,
                    cacheMu,
                    [&](uintptr_t, int) -> WeChatSessionSnapshot {
                        std::lock_guard<std::mutex> lk(snapMu);
                        return currentSnap;
                    },
                    [&]() -> int64_t { return fakeNowMs.load(); },
                    [](int) {},
                    60000);
            });
            agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                return {ActiveImWindow{ImPlatform::WeChat, 0x7920, L"微信"}};
            });

            ImConfig cfg;
            cfg.enabled = true;
            cfg.wechat = true;
            cfg.uiaReadBody = true;
            cfg.uiaThrottleMs = 200;
            cfg.dedupeWindowSeconds = 60;
            agg.configure(cfg);

            auto runPollStep = [&](int64_t nowMs, bool expectUpdate) -> std::vector<std::wstring> {
                fakeNowMs.store(nowMs);
                agg.pollActiveWindows(nowMs);
                std::vector<std::wstring> updates;
                if (expectUpdate) {
                    for (int i = 0; i < 60; ++i) {
                        updates = agg.pollUiaUpdates();
                        if (!updates.empty()) break;
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    }
                } else {
                    std::this_thread::sleep_for(std::chrono::milliseconds(80));
                    updates = agg.pollUiaUpdates();
                }
                return updates;
            };

            auto unreadOf = [&](std::wstring_view key) -> int {
                auto s = agg.snapshot();
                for (const auto& c : s.conversations) {
                    if (c.sessionKey == key) return c.unreadCount;
                }
                return -1;
            };

            // Seed 旧消息基线
            CHECK(runPollStep(30000, false).empty(), "dedup6 seed baseline emits 0 updates");

            // 9m-1: 部分已读 -> 同文新消息 (probe_dedup6)
            // observed=1 ("好") -> updates=1, stored=1, total=1
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions = {makeDigest(L"好友甲\n1条未读\n12:00\n好", L"session_item_wxid_m1")};
            }
            auto u1 = runPollStep(32000, true);
            CHECK(u1.size() == 1 && u1[0] == L"wechat:wxid_m1" && unreadOf(L"wxid_m1") == 1 &&
                      agg.snapshot().totalUnread == 1,
                  "dedup6 step1: first '好' observed=1 -> updates=1, stored=1, total=1");

            // observed=2 ("好") -> updates=1, stored=2, total=2
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions = {makeDigest(L"好友甲\n2条未读\n12:01\n好", L"session_item_wxid_m1")};
            }
            auto u2 = runPollStep(34000, true);
            CHECK(u2.size() == 1 && u2[0] == L"wechat:wxid_m1" && unreadOf(L"wxid_m1") == 2 &&
                      agg.snapshot().totalUnread == 2,
                  "dedup6 step2: second '好' observed=2 -> updates=1, stored=2, total=2");

            // 部分已读 observed=1 -> updates=0, stored 必须回落到 1, total=1
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions = {makeDigest(L"好友甲\n1条未读\n12:01\n好", L"session_item_wxid_m1")};
            }
            auto u3 = runPollStep(36000, false);
            CHECK(u3.empty() && unreadOf(L"wxid_m1") == 1 && agg.snapshot().totalUnread == 1,
                  "dedup6 step3: partial read observed=1 -> updates=0, stored drops to 1, total=1");

            // 同一好友再来同文新消息 observed=2 -> 必须新通知，stored=2, total=2
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions = {makeDigest(L"好友甲\n2条未读\n12:02\n好", L"session_item_wxid_m1")};
            }
            auto u4 = runPollStep(38000, true);
            CHECK(u4.size() == 1 && u4[0] == L"wechat:wxid_m1" && unreadOf(L"wxid_m1") == 2 &&
                      agg.snapshot().totalUnread == 2,
                  "dedup6 step4: new same-text '好' after partial read observed=2 -> updates=1, stored=2, total=2");

            // 9m-2: 已读后多条增量（部分已读到 1 -> 一次跳到 4；以及全空已读 -> 一次跳到 3）
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions = {makeDigest(L"好友甲\n1条未读\n12:02\n好", L"session_item_wxid_m1")};
            }
            CHECK(runPollStep(40000, false).empty() && unreadOf(L"wxid_m1") == 1,
                  "dedup6 step5a: partial read to 1 before multi-increment");
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions = {makeDigest(L"好友甲\n4条未读\n12:03\n好", L"session_item_wxid_m1")};
            }
            auto u5 = runPollStep(42000, true);
            CHECK(u5.size() == 1 && u5[0] == L"wechat:wxid_m1" && unreadOf(L"wxid_m1") == 4 &&
                      agg.snapshot().totalUnread == 4,
                  "dedup6 step5b: multi-message increment (+3) after partial read -> updates=1, stored=4, total=4");

            // 全空已读 -> 再现 3 条同文未读 -> updates=1, stored=3, total=3
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions.clear();
            }
            CHECK(runPollStep(44000, false).empty() && unreadOf(L"wxid_m1") == 0 && agg.snapshot().totalUnread == 0,
                  "dedup6 step6a: empty poll resets unread to 0");
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions = {makeDigest(L"好友甲\n3条未读\n12:04\n好", L"session_item_wxid_m1")};
            }
            auto u6 = runPollStep(46000, true);
            CHECK(u6.size() == 1 && u6[0] == L"wechat:wxid_m1" && unreadOf(L"wxid_m1") == 3 &&
                      agg.snapshot().totalUnread == 3,
                  "dedup6 step6b: multi-message arrival (3) after full read -> updates=1, stored=3, total=3");

            // 9m-3: 多会话部分回落（A=3, B=2 -> A 回落 1/B 保持 2 -> A 回升 2/B 回落 1 -> B 同文 +2 跳到 3）
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions = {
                    makeDigest(L"好友甲\n3条未读\n12:04\n好", L"session_item_wxid_m1"),
                    makeDigest(L"好友乙\n2条未读\n12:05\n晚安", L"session_item_wxid_m2"),
                };
            }
            auto u7 = runPollStep(48000, true);
            CHECK(u7.size() == 1 && u7[0] == L"wechat:wxid_m2" && unreadOf(L"wxid_m1") == 3 &&
                      unreadOf(L"wxid_m2") == 2 && agg.snapshot().totalUnread == 5,
                  "dedup6 step7a: multi-session B arrives with 2 unread while A stays 3 -> total=5");

            // A 部分回落到 1，B 保持 2 -> updates=0, A=1, B=2, total=3
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions = {
                    makeDigest(L"好友甲\n1条未读\n12:04\n好", L"session_item_wxid_m1"),
                    makeDigest(L"好友乙\n2条未读\n12:05\n晚安", L"session_item_wxid_m2"),
                };
            }
            auto u8 = runPollStep(50000, false);
            CHECK(u8.empty() && unreadOf(L"wxid_m1") == 1 && unreadOf(L"wxid_m2") == 2 &&
                      agg.snapshot().totalUnread == 3,
                  "dedup6 step7b: A partially drops to 1 while B stays 2 -> updates=0, total=3");

            // A 同文回升到 2，同时 B 部分回落到 1 -> 仅 A 通知，A=2, B=1, total=3
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions = {
                    makeDigest(L"好友甲\n2条未读\n12:06\n好", L"session_item_wxid_m1"),
                    makeDigest(L"好友乙\n1条未读\n12:05\n晚安", L"session_item_wxid_m2"),
                };
            }
            auto u9 = runPollStep(52000, true);
            CHECK(u9.size() == 1 && u9[0] == L"wechat:wxid_m1" && unreadOf(L"wxid_m1") == 2 &&
                      unreadOf(L"wxid_m2") == 1 && agg.snapshot().totalUnread == 3,
                  "dedup6 step7c: A rises to 2 while B drops to 1 -> only A notifies, A=2, B=1, total=3");

            // B 同文 +2 跳到 3，A 保持 2 -> 仅 B 通知，A=2, B=3, total=5
            {
                std::lock_guard<std::mutex> lk(snapMu);
                currentSnap.sessions = {
                    makeDigest(L"好友甲\n2条未读\n12:06\n好", L"session_item_wxid_m1"),
                    makeDigest(L"好友乙\n3条未读\n12:07\n晚安", L"session_item_wxid_m2"),
                };
            }
            auto u10 = runPollStep(54000, true);
            CHECK(u10.size() == 1 && u10[0] == L"wechat:wxid_m2" && unreadOf(L"wxid_m1") == 2 &&
                      unreadOf(L"wxid_m2") == 3 && agg.snapshot().totalUnread == 5,
                  "dedup6 step7d: B jumps +2 to 3 with same text while A stays 2 -> only B notifies, A=2, B=3, total=5");

            agg.stopWorker();
        }

        // 9n. dedup7 回归：flash 权威未读入账、同未读数正文/预览刷新不重复计数、随后 poll 正常计数与多条未读增量边界
        {
            // 9n-1: 单次 flash 结果 unreadCount=3 入账 -> 再来 flash 同样结果 3 不重复加占位 -> 随后 poll 同数跳过、增量正常累加
            {
                WeChatBaselineCache cache;
                std::mutex cacheMu;
                std::atomic<int64_t> fakeNowMs{60000};
                std::mutex snapMu;
                WeChatSessionSnapshot currentSnap;
                currentSnap.available = true;

                ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                    return evaluateWeChatUiaProbe(
                        req,
                        cache,
                        cacheMu,
                        [&](uintptr_t, int) -> WeChatSessionSnapshot {
                            std::lock_guard<std::mutex> lk(snapMu);
                            return currentSnap;
                        },
                        [&]() -> int64_t { return fakeNowMs.load(); },
                        [](int) {},
                        60000);
                });
                agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                    return {ActiveImWindow{ImPlatform::WeChat, 0x7930, L"微信"}};
                });

                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 200;
                cfg.dedupeWindowSeconds = 60;
                agg.configure(cfg);

                // 先建空 poll 基线
                agg.pollActiveWindows(60000);
                for (int i = 0; i < 40; ++i) {
                    (void)agg.pollUiaUpdates();
                    {
                        std::lock_guard<std::mutex> lk(cacheMu);
                        if (cache.size() == 1) break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }

                // 单次 flash 到账，权威未读数 unreadCount=3
                const int64_t realNowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::system_clock::now().time_since_epoch())
                                              .count();
                ImRawEvent f1;
                f1.platform = ImPlatform::WeChat;
                f1.appId = L"Weixin.exe";
                f1.windowTitle = L"微信";
                f1.timestampMs = realNowMs - 10000LL;
                f1.windowHandle = 0x7930;
                auto i1 = agg.ingest(f1);
                CHECK(i1.accepted && !i1.shouldPopup && i1.shouldProbeUia, "dedup7 flash1 ingested");

                UiaProbeResult r1;
                r1.status = UiaStatus::Ok;
                r1.hasVerifiedBody = true;
                r1.sender = L"好友丙";
                r1.body = L"连发三条消息";
                r1.sessionKey = L"wxid_bing";
                r1.unreadCount = 3;
                CHECK(agg.applyUiaResult(i1.conversationId, i1.generation, r1),
                      "dedup7 flash1 applyUiaResult returns true");
                auto s1 = agg.snapshot();
                CHECK(s1.conversations.size() == 1 && s1.totalUnread == 3 &&
                          s1.conversations[0].unreadCount == 3 &&
                          s1.conversations[0].lastObservedUiaUnread == 3,
                      "dedup7 flash1 credits authoritative unreadCount=3 to stored and totalUnread");

                // 再来 flash 同样结果 unreadCount=3 -> 不得重复加本次占位，stored 保持 3
                ImRawEvent f2 = f1;
                f2.timestampMs = realNowMs - 8000LL;
                auto i2 = agg.ingest(f2);
                CHECK(i2.accepted && !i2.deduplicated, "dedup7 flash2 ingested after flash debounce");
                CHECK(agg.applyUiaResult(i2.conversationId, i2.generation, r1),
                      "dedup7 flash2 applyUiaResult succeeds");
                auto s2 = agg.snapshot();
                CHECK(s2.conversations.size() == 1 && s2.totalUnread == 3 &&
                          s2.conversations[0].unreadCount == 3 &&
                          s2.conversations[0].lastObservedUiaUnread == 3,
                      "dedup7 repeat flash with same unreadCount=3 keeps stored=3 without double-counting placeholder");

                // 随后 poll 看到同样的 unreadCount=3 -> 跳过不重复通知，stored 仍为 3
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"好友丙\n3条未读\n13:00\n连发三条消息", L"session_item_wxid_bing")};
                }
                fakeNowMs.store(63000);
                agg.pollActiveWindows(63000);
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                auto pSame = agg.pollUiaUpdates();
                auto s3 = agg.snapshot();
                CHECK(pSame.empty() && s3.conversations.size() == 1 && s3.totalUnread == 3 &&
                          s3.conversations[0].unreadCount == 3,
                      "dedup7 subsequent poll with same unreadCount=3 skips cleanly and keeps stored=3");

                // 随后 poll 看到同一会话未读从 3 跳升到 5 (+2) -> 正常通知，复用同一会话，stored=5, total=5
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"好友丙\n5条未读\n13:01\n又发了两条", L"session_item_wxid_bing")};
                }
                fakeNowMs.store(66000);
                agg.pollActiveWindows(66000);
                std::vector<std::wstring> pInc;
                for (int i = 0; i < 60; ++i) {
                    pInc = agg.pollUiaUpdates();
                    if (!pInc.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                auto s4 = agg.snapshot();
                CHECK(pInc.size() == 1 && s4.conversations.size() == 1 && s4.totalUnread == 5 &&
                          s4.conversations[0].unreadCount == 5 &&
                          s4.conversations[0].lastObservedUiaUnread == 5 &&
                          s4.conversations[0].body == L"又发了两条",
                      "dedup7 subsequent poll 3->5 notifies once, reuses conversation, and stores unread=5");

                // 再来 flash 看到 unreadCount=7 (+2) -> 按旧 lastObserved=5 算增量 +2，stored=7
                ImRawEvent f3 = f1;
                f3.timestampMs = realNowMs + 6000LL;
                auto i3 = agg.ingest(f3);
                UiaProbeResult r3 = r1;
                r3.body = L"最新第七条";
                r3.unreadCount = 7;
                CHECK(agg.applyUiaResult(i3.conversationId, i3.generation, r3),
                      "dedup7 flash3 5->7 applyUiaResult returns true");
                auto s5 = agg.snapshot();
                CHECK(s5.conversations.size() == 1 && s5.totalUnread == 7 &&
                          s5.conversations[0].unreadCount == 7 &&
                          s5.conversations[0].lastObservedUiaUnread == 7,
                      "dedup7 flash3 5->7 adds delta +2 to reach stored=7");

                agg.stopWorker();
            }

            // 9n-2: 同一未读数仅正文/预览变化不重复计数（observed=2 -> 同数换正文仍 stored=2 -> 下一轮涨到 3/6 正常补差）
            {
                WeChatBaselineCache cache;
                std::mutex cacheMu;
                std::atomic<int64_t> fakeNowMs{70000};
                std::mutex snapMu;
                WeChatSessionSnapshot currentSnap;
                currentSnap.available = true;

                ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                    return evaluateWeChatUiaProbe(
                        req,
                        cache,
                        cacheMu,
                        [&](uintptr_t, int) -> WeChatSessionSnapshot {
                            std::lock_guard<std::mutex> lk(snapMu);
                            return currentSnap;
                        },
                        [&]() -> int64_t { return fakeNowMs.load(); },
                        [](int) {},
                        60000);
                });
                agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                    return {ActiveImWindow{ImPlatform::WeChat, 0x7931, L"微信"}};
                });

                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 200;
                cfg.dedupeWindowSeconds = 60;
                agg.configure(cfg);

                auto runPoll = [&](int64_t nowMs, bool expectUpdate) -> std::vector<std::wstring> {
                    fakeNowMs.store(nowMs);
                    agg.pollActiveWindows(nowMs);
                    std::vector<std::wstring> u;
                    if (expectUpdate) {
                        for (int i = 0; i < 60; ++i) {
                            u = agg.pollUiaUpdates();
                            if (!u.empty()) break;
                            std::this_thread::sleep_for(std::chrono::milliseconds(10));
                        }
                    } else {
                        std::this_thread::sleep_for(std::chrono::milliseconds(80));
                        u = agg.pollUiaUpdates();
                    }
                    return u;
                };

                // Seed 空基线
                CHECK(runPoll(70000, false).empty(), "dedup7-2 seed empty baseline");

                // 新会话 observed=2 ("旧预览") -> stored=2, total=2
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"好友丁\n2条未读\n14:00\n旧预览", L"session_item_wxid_preview")};
                }
                auto u1 = runPoll(72000, true);
                auto s1 = agg.snapshot();
                CHECK(u1.size() == 1 && s1.conversations.size() == 1 && s1.totalUnread == 2 &&
                          s1.conversations[0].unreadCount == 2 && s1.conversations[0].lastObservedUiaUnread == 2,
                      "dedup7-2 new session observed=2 stores unread=2");

                // 同 key 同 observed=2，仅正文从 "旧预览" 变 "新预览" -> 正文刷新，但 stored 保持 2（不得变 3！）
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"好友丁\n2条未读\n14:00\n新预览", L"session_item_wxid_preview")};
                }
                auto u2 = runPoll(74000, true);
                auto s2 = agg.snapshot();
                CHECK(u2.size() == 1 && s2.conversations.size() == 1 && s2.totalUnread == 2 &&
                          s2.conversations[0].unreadCount == 2 &&
                          s2.conversations[0].lastObservedUiaUnread == 2 &&
                          s2.conversations[0].body == L"新预览",
                      "dedup7-2 same observed=2 preview refresh updates body without incrementing unread to 3");

                // 下轮计数增加到 3 -> 正常补差 +1，stored=3, total=3
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"好友丁\n3条未读\n14:01\n第三条", L"session_item_wxid_preview")};
                }
                auto u3 = runPoll(76000, true);
                auto s3 = agg.snapshot();
                CHECK(u3.size() == 1 && s3.totalUnread == 3 && s3.conversations[0].unreadCount == 3 &&
                          s3.conversations[0].lastObservedUiaUnread == 3,
                      "dedup7-2 subsequent increment 2->3 credits +1 to stored=3");

                // 多条未读增量边界：3 -> 6 (+3) -> stored=6, total=6
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"好友丁\n6条未读\n14:02\n第六条", L"session_item_wxid_preview")};
                }
                auto u4 = runPoll(78000, true);
                auto s4 = agg.snapshot();
                CHECK(u4.size() == 1 && s4.totalUnread == 6 && s4.conversations[0].unreadCount == 6 &&
                          s4.conversations[0].lastObservedUiaUnread == 6,
                      "dedup7-2 multi-unread jump 3->6 credits +3 to stored=6");

                // 未知未读数（observed == 0，如 Toast 通道）仍 fallback +1
                ImRawEvent toast1;
                toast1.platform = ImPlatform::QQ;
                toast1.appId = L"QQ.exe";
                toast1.sender = L"群友";
                toast1.toastBody = L"第一条Toast";
                toast1.timestampMs = 1766211000000LL;
                auto ti1 = agg.ingest(toast1);
                ImRawEvent toast2 = toast1;
                toast2.toastBody = L"第二条Toast";
                toast2.timestampMs = 1766211002000LL;
                auto ti2 = agg.ingest(toast2);
                auto qqConv = agg.findConversation(ti1.conversationId);
                CHECK(ti1.accepted && ti2.accepted && qqConv.has_value() && qqConv->unreadCount == 2,
                      "dedup7-2 unknown observed=0 channel still falls back to +1 per message");

                agg.stopWorker();
            }

            // 9n-3: 已有 poll 基线旧未读（2条）后，flash 跳升到 5 条（净增 +3）-> stored=3, lastObs=5，随后 poll 跳到 7 -> stored=5
            {
                WeChatBaselineCache cache;
                std::mutex cacheMu;
                std::atomic<int64_t> fakeNowMs{80000};
                std::mutex snapMu;
                WeChatSessionSnapshot currentSnap;
                currentSnap.available = true;
                currentSnap.sessions = {makeDigest(L"基线好友\n2条未读\n15:00\n旧基线", L"session_item_wxid_base3")};

                ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                    return evaluateWeChatUiaProbe(
                        req,
                        cache,
                        cacheMu,
                        [&](uintptr_t, int) -> WeChatSessionSnapshot {
                            std::lock_guard<std::mutex> lk(snapMu);
                            return currentSnap;
                        },
                        [&]() -> int64_t { return fakeNowMs.load(); },
                        [](int) {},
                        60000);
                });
                agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                    return {ActiveImWindow{ImPlatform::WeChat, 0x7932, L"微信"}};
                });

                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 200;
                agg.configure(cfg);

                // Seed 基线（已有 2 条旧未读）
                agg.pollActiveWindows(80000);
                for (int i = 0; i < 40; ++i) {
                    (void)agg.pollUiaUpdates();
                    {
                        std::lock_guard<std::mutex> lk(cacheMu);
                        if (cache.size() == 1) break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }

                // Flash 看到同一好友未读从基线 2 跳升到 5 (+3 净增)
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions[0] = makeDigest(L"基线好友\n5条未读\n15:02\n连发三条新消息", L"session_item_wxid_base3");
                }
                fakeNowMs.store(82000);
                ImRawEvent fl;
                fl.platform = ImPlatform::WeChat;
                fl.appId = L"Weixin.exe";
                fl.windowTitle = L"微信";
                fl.timestampMs = 1766212000000LL;
                fl.windowHandle = 0x7932;
                auto ing = agg.ingest(fl);
                CHECK(agg.requestUiaProbeAsync(ing.conversationId, 82000), "dedup7-3 baseline flash queued");
                std::vector<std::wstring> flUpd;
                for (int i = 0; i < 60; ++i) {
                    flUpd = agg.pollUiaUpdates();
                    if (!flUpd.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                auto sb1 = agg.snapshot();
                CHECK(flUpd.size() == 1 && sb1.conversations.size() == 1 && sb1.totalUnread == 3 &&
                          sb1.conversations[0].unreadCount == 3 && sb1.conversations[0].lastObservedUiaUnread == 5,
                      "dedup7-3 flash delta from seeded baseline 2->5 credits +3 (stored=3, lastObs=5)");

                // 随后 poll 看到 5 -> 跳过；再跳到 7 (+2) -> stored=5, lastObs=7
                fakeNowMs.store(84000);
                agg.pollActiveWindows(84000);
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                CHECK(agg.pollUiaUpdates().empty() && agg.snapshot().totalUnread == 3,
                      "dedup7-3 poll at 5 skips without altering stored=3");

                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions[0] = makeDigest(L"基线好友\n7条未读\n15:03\n再发两条", L"session_item_wxid_base3");
                }
                fakeNowMs.store(86000);
                agg.pollActiveWindows(86000);
                std::vector<std::wstring> pUpd;
                for (int i = 0; i < 60; ++i) {
                    pUpd = agg.pollUiaUpdates();
                    if (!pUpd.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                auto sb2 = agg.snapshot();
                CHECK(pUpd.size() == 1 && sb2.conversations.size() == 1 && sb2.totalUnread == 5 &&
                          sb2.conversations[0].unreadCount == 5 && sb2.conversations[0].lastObservedUiaUnread == 7,
                      "dedup7-3 subsequent poll 5->7 adds +2 to stored=5, lastObs=7");

                agg.stopWorker();
            }
        }

        // 9o. 跨通道会话合并与多会话隔离（probe_poll_flash8 复审回归）：
        // 覆盖：先 poll 后 flash 同 key（未读增加 / 仅正文变化 / 完全相同 / 同文未读增加）、
        //       先 flash 后 poll 与多次交替刷新、多会话隔离及 markRead / 空 poll 已读清零回归。
        {
            // 9o-1: probe_poll_flash8 生产路径复现：
            // poll 甲(wxid_a) 2 条未读 -> flash 同 key 权威 unread=3 新正文 -> poll 同 key 4 条未读
            {
                WeChatBaselineCache cache;
                std::mutex cacheMu;
                std::atomic<int64_t> fakeNowMs{90000};
                std::mutex snapMu;
                WeChatSessionSnapshot currentSnap;
                currentSnap.available = true;

                ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                    return evaluateWeChatUiaProbe(
                        req,
                        cache,
                        cacheMu,
                        [&](uintptr_t, int) -> WeChatSessionSnapshot {
                            std::lock_guard<std::mutex> lk(snapMu);
                            return currentSnap;
                        },
                        [&]() -> int64_t { return fakeNowMs.load(); },
                        [](int) {},
                        60000);
                });
                agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                    return {ActiveImWindow{ImPlatform::WeChat, 0x7940, L"微信"}};
                });

                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 200;
                agg.configure(cfg);

                // 空基线 seed
                agg.pollActiveWindows(90000);
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                CHECK(agg.pollUiaUpdates().empty(), "poll_flash8-1 initial empty seed");

                // 1) poll 甲(wxid_a) 2 条未读 -> updates=1, conv=1, total=2
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"好友甲\n2条未读\n16:00\n第一批两条", L"session_item_wxid_a")};
                }
                fakeNowMs.store(92000);
                agg.pollActiveWindows(92000);
                std::vector<std::wstring> u1;
                for (int i = 0; i < 60; ++i) {
                    u1 = agg.pollUiaUpdates();
                    if (!u1.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                auto s1 = agg.snapshot();
                CHECK(u1.size() == 1 && s1.conversations.size() == 1 && s1.totalUnread == 2 &&
                          s1.conversations[0].sessionKey == L"wxid_a" &&
                          s1.conversations[0].unreadCount == 2 &&
                          s1.conversations[0].lastObservedUiaUnread == 2,
                      "poll_flash8-1 step1 poll creates single conv wxid_a with unread=2");

                // 2) 紧接 flash 同 key 权威 unread=3 新正文 -> 复用同一会话，conv=1, total=3, stored=3
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"好友甲\n3条未读\n16:01\n闪烁送达第三条", L"session_item_wxid_a")};
                }
                const int64_t realNowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::system_clock::now().time_since_epoch())
                                              .count();
                ImRawEvent fl;
                fl.platform = ImPlatform::WeChat;
                fl.appId = L"Weixin.exe";
                fl.windowTitle = L"微信";
                fl.timestampMs = realNowMs - 5000LL;
                fl.windowHandle = 0x7940;
                auto ingFl = agg.ingest(fl);
                CHECK(ingFl.accepted && !ingFl.shouldPopup && ingFl.shouldProbeUia, "poll_flash8-1 step2 flash ingested");
                fakeNowMs.store(94000);
                CHECK(agg.requestUiaProbeAsync(ingFl.conversationId, 94000), "poll_flash8-1 step2 flash probe queued");
                std::vector<std::wstring> u2;
                for (int i = 0; i < 60; ++i) {
                    u2 = agg.pollUiaUpdates();
                    if (!u2.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                auto s2 = agg.snapshot();
                CHECK(u2.size() == 1 && u2[0] == L"wechat:wxid_a" &&
                          s2.conversations.size() == 1 && s2.totalUnread == 3 &&
                          s2.conversations[0].id == L"wechat:wxid_a" &&
                          s2.conversations[0].sessionKey == L"wxid_a" &&
                          s2.conversations[0].unreadCount == 3 &&
                          s2.conversations[0].lastObservedUiaUnread == 3 &&
                          s2.conversations[0].body == L"闪烁送达第三条",
                      "poll_flash8-1 step2 flash merges into existing poll conv wxid_a without duplicate card");

                // 3) 再 poll 同 key 4 条未读 -> 仍仅 1 张卡片，total=4, stored=4
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"好友甲\n4条未读\n16:02\n轮询第四条", L"session_item_wxid_a")};
                }
                fakeNowMs.store(96000);
                agg.pollActiveWindows(96000);
                std::vector<std::wstring> u3;
                for (int i = 0; i < 60; ++i) {
                    u3 = agg.pollUiaUpdates();
                    if (!u3.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                auto s3 = agg.snapshot();
                CHECK(u3.size() == 1 && u3[0] == L"wechat:wxid_a" &&
                          s3.conversations.size() == 1 && s3.totalUnread == 4 &&
                          s3.conversations[0].unreadCount == 4 &&
                          s3.conversations[0].lastObservedUiaUnread == 4 &&
                          s3.conversations[0].body == L"轮询第四条",
                      "poll_flash8-1 step3 subsequent poll updates the same single conv to unread=4");

                agg.stopWorker();
            }

            // 9o-2: 先 poll 后 flash 同 key（仅正文变化 / 完全相同 / 同文未读上升）
            {
                WeChatBaselineCache cache;
                std::mutex cacheMu;
                std::atomic<int64_t> fakeNowMs{100000};
                std::mutex snapMu;
                WeChatSessionSnapshot currentSnap;
                currentSnap.available = true;

                ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                    return evaluateWeChatUiaProbe(
                        req,
                        cache,
                        cacheMu,
                        [&](uintptr_t, int) -> WeChatSessionSnapshot {
                            std::lock_guard<std::mutex> lk(snapMu);
                            return currentSnap;
                        },
                        [&]() -> int64_t { return fakeNowMs.load(); },
                        [](int) {},
                        60000);
                });
                agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                    return {ActiveImWindow{ImPlatform::WeChat, 0x7941, L"微信"}};
                });

                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 200;
                agg.configure(cfg);

                agg.pollActiveWindows(100000);
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                (void)agg.pollUiaUpdates();

                // poll 建立 wxid_b (unread=2, body="旧正文")
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"好友乙\n2条未读\n16:10\n旧正文", L"session_item_wxid_b")};
                }
                fakeNowMs.store(102000);
                agg.pollActiveWindows(102000);
                std::vector<std::wstring> p1;
                for (int i = 0; i < 60; ++i) {
                    p1 = agg.pollUiaUpdates();
                    if (!p1.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                CHECK(p1.size() == 1 && agg.snapshot().conversations.size() == 1 && agg.snapshot().totalUnread == 2,
                      "poll_flash8-2 poll creates wxid_b with unread=2");

                const int64_t realNowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::system_clock::now().time_since_epoch())
                                              .count();
                // 1) flash 同 key 同 unread=2 仅正文变化 -> 合并更新正文，conv=1, stored=2, total=2
                ImRawEvent fl1;
                fl1.platform = ImPlatform::WeChat;
                fl1.appId = L"Weixin.exe";
                fl1.windowTitle = L"微信";
                fl1.timestampMs = realNowMs - 6000LL;
                fl1.windowHandle = 0x7941;
                auto i1 = agg.ingest(fl1);
                UiaProbeResult rBodyOnly;
                rBodyOnly.status = UiaStatus::Ok;
                rBodyOnly.hasVerifiedBody = true;
                rBodyOnly.sender = L"好友乙";
                rBodyOnly.body = L"仅正文刷新";
                rBodyOnly.sessionKey = L"wxid_b";
                rBodyOnly.unreadCount = 2;
                CHECK(agg.applyUiaResult(i1.conversationId, i1.generation, rBodyOnly),
                      "poll_flash8-2 body-only flash merges and returns true");
                auto s1 = agg.snapshot();
                CHECK(s1.conversations.size() == 1 && s1.totalUnread == 2 &&
                          s1.conversations[0].id == L"wechat:wxid_b" &&
                          s1.conversations[0].unreadCount == 2 &&
                          s1.conversations[0].body == L"仅正文刷新",
                      "poll_flash8-2 body-only flash updates body without duplicating card or incrementing unread");

                // 2) flash 同 key 完全相同 (unread=2, body="仅正文刷新") -> 判重并清理占位，conv=1, stored=2
                ImRawEvent fl2 = fl1;
                fl2.timestampMs = realNowMs - 4000LL;
                auto i2 = agg.ingest(fl2);
                CHECK(!agg.applyUiaResult(i2.conversationId, i2.generation, rBodyOnly),
                      "poll_flash8-2 identical flash suppressed by cross-channel dedup");
                auto s2 = agg.snapshot();
                CHECK(s2.conversations.size() == 1 && s2.totalUnread == 2 &&
                          s2.conversations[0].unreadCount == 2,
                      "poll_flash8-2 identical flash cleans placeholder and keeps single conv with unread=2");

                // 3) flash 同 key 同文但未读上升 (2 -> 3) -> 合并净增 +1，conv=1, stored=3
                ImRawEvent fl3 = fl1;
                fl3.timestampMs = realNowMs - 2000LL;
                auto i3 = agg.ingest(fl3);
                UiaProbeResult rSameBodyInc = rBodyOnly;
                rSameBodyInc.unreadCount = 3;
                CHECK(agg.applyUiaResult(i3.conversationId, i3.generation, rSameBodyInc),
                      "poll_flash8-2 same-body unread-increase flash merges and returns true");
                auto s3 = agg.snapshot();
                CHECK(s3.conversations.size() == 1 && s3.totalUnread == 3 &&
                          s3.conversations[0].unreadCount == 3 &&
                          s3.conversations[0].lastObservedUiaUnread == 3,
                      "poll_flash8-2 same-body unread-increase merges into single conv with unread=3");

                agg.stopWorker();
            }

            // 9o-3: 先 flash 后 poll + 多次交替刷新（flash -> poll -> flash -> poll）
            {
                WeChatBaselineCache cache;
                std::mutex cacheMu;
                std::atomic<int64_t> fakeNowMs{110000};
                std::mutex snapMu;
                WeChatSessionSnapshot currentSnap;
                currentSnap.available = true;

                ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                    return evaluateWeChatUiaProbe(
                        req,
                        cache,
                        cacheMu,
                        [&](uintptr_t, int) -> WeChatSessionSnapshot {
                            std::lock_guard<std::mutex> lk(snapMu);
                            return currentSnap;
                        },
                        [&]() -> int64_t { return fakeNowMs.load(); },
                        [](int) {},
                        60000);
                });
                agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                    return {ActiveImWindow{ImPlatform::WeChat, 0x7942, L"微信"}};
                });

                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 200;
                agg.configure(cfg);

                // 启动空基线 seed（模拟生产后台轮询已启动，尚未有任何会话）
                agg.pollActiveWindows(108000);
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                CHECK(agg.pollUiaUpdates().empty(), "poll_flash8-3 startup empty seed");

                const int64_t realNowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::system_clock::now().time_since_epoch())
                                              .count();
                auto runFlash = [&](int64_t evTs, int64_t probeNow) {
                    ImRawEvent fl;
                    fl.platform = ImPlatform::WeChat;
                    fl.appId = L"Weixin.exe";
                    fl.windowTitle = L"微信";
                    fl.timestampMs = evTs;
                    fl.windowHandle = 0x7942;
                    auto ing = agg.ingest(fl);
                    CHECK(ing.accepted && !ing.deduplicated, "poll_flash8-3 flash ingested");
                    fakeNowMs.store(probeNow);
                    CHECK(agg.requestUiaProbeAsync(ing.conversationId, probeNow), "poll_flash8-3 flash queued");
                    std::vector<std::wstring> upd;
                    for (int i = 0; i < 60; ++i) {
                        upd = agg.pollUiaUpdates();
                        if (!upd.empty()) break;
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    }
                    return upd;
                };
                auto runPoll = [&](int64_t pollNow) {
                    fakeNowMs.store(pollNow);
                    agg.pollActiveWindows(pollNow);
                    std::vector<std::wstring> upd;
                    for (int i = 0; i < 60; ++i) {
                        upd = agg.pollUiaUpdates();
                        if (!upd.empty()) break;
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    }
                    return upd;
                };

                // 1) 先 flash (unread=2)
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"交替好友\n2条未读\n16:20\n首条闪烁", L"session_item_wxid_alt")};
                }
                auto u1 = runFlash(realNowMs - 10000LL, 110000);
                auto s1 = agg.snapshot();
                CHECK(u1.size() == 1 && s1.conversations.size() == 1 && s1.totalUnread == 2 &&
                          s1.conversations[0].unreadCount == 2 &&
                          s1.conversations[0].lastObservedUiaUnread == 2,
                      "poll_flash8-3 step1 flash sets unread=2 on single conv");

                // 2) 再 poll (unread=3)
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"交替好友\n3条未读\n16:21\n第二次轮询", L"session_item_wxid_alt")};
                }
                auto u2 = runPoll(112000);
                auto s2 = agg.snapshot();
                CHECK(u2.size() == 1 && s2.conversations.size() == 1 && s2.totalUnread == 3 &&
                          s2.conversations[0].unreadCount == 3 &&
                          s2.conversations[0].lastObservedUiaUnread == 3 &&
                          s2.conversations[0].body == L"第二次轮询",
                      "poll_flash8-3 step2 poll updates single conv to unread=3");

                // 3) 再 flash (unread=5)
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"交替好友\n5条未读\n16:23\n第五条闪烁", L"session_item_wxid_alt")};
                }
                const int64_t flash3Ts = std::chrono::duration_cast<std::chrono::milliseconds>(
                                             std::chrono::system_clock::now().time_since_epoch())
                                             .count();
                auto u3 = runFlash(flash3Ts, 116000);
                auto s3 = agg.snapshot();
                CHECK(u3.size() == 1 && s3.conversations.size() == 1 && s3.totalUnread == 5 &&
                          s3.conversations[0].unreadCount == 5 &&
                          s3.conversations[0].lastObservedUiaUnread == 5 &&
                          s3.conversations[0].body == L"第五条闪烁",
                      "poll_flash8-3 step3 flash updates single conv to unread=5");

                // 4) 再 poll (unread=7)
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"交替好友\n7条未读\n16:24\n第七条轮询", L"session_item_wxid_alt")};
                }
                auto u4 = runPoll(118000);
                auto s4 = agg.snapshot();
                CHECK(u4.size() == 1 && s4.conversations.size() == 1 && s4.totalUnread == 7 &&
                          s4.conversations[0].unreadCount == 7 &&
                          s4.conversations[0].lastObservedUiaUnread == 7 &&
                          s4.conversations[0].body == L"第七条轮询",
                      "poll_flash8-3 step4 poll updates single conv to unread=7");

                agg.stopWorker();
            }

            // 9o-4: 多会话隔离（A/B/C 互不串台）与已读清零回归（markRead + 全空 poll）
            {
                WeChatBaselineCache cache;
                std::mutex cacheMu;
                std::atomic<int64_t> fakeNowMs{120000};
                std::mutex snapMu;
                WeChatSessionSnapshot currentSnap;
                currentSnap.available = true;

                ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                    return evaluateWeChatUiaProbe(
                        req,
                        cache,
                        cacheMu,
                        [&](uintptr_t, int) -> WeChatSessionSnapshot {
                            std::lock_guard<std::mutex> lk(snapMu);
                            return currentSnap;
                        },
                        [&]() -> int64_t { return fakeNowMs.load(); },
                        [](int) {},
                        60000);
                });
                agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                    return {ActiveImWindow{ImPlatform::WeChat, 0x7943, L"微信"}};
                });

                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 200;
                agg.configure(cfg);

                auto findUnread = [](const ImSnapshot& snap, std::wstring_view key) -> int {
                    for (const auto& c : snap.conversations) {
                        if (c.sessionKey == key) return c.unreadCount;
                    }
                    return -1;
                };

                // 空基线 seed
                agg.pollActiveWindows(120000);
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                (void)agg.pollUiaUpdates();

                // poll 同时建立 A(2) 与 B(1)
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {
                        makeDigest(L"隔离甲\n2条未读\n16:30\n甲消息1", L"session_item_wxid_iso_a"),
                        makeDigest(L"隔离乙\n1条未读\n16:30\n乙消息1", L"session_item_wxid_iso_b"),
                    };
                }
                fakeNowMs.store(122000);
                agg.pollActiveWindows(122000);
                std::vector<std::wstring> uInit;
                for (int i = 0; i < 60; ++i) {
                    uInit = agg.pollUiaUpdates();
                    if (!uInit.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                auto sInit = agg.snapshot();
                CHECK(uInit.size() == 2 && sInit.conversations.size() == 2 && sInit.totalUnread == 3 &&
                          findUnread(sInit, L"wxid_iso_a") == 2 && findUnread(sInit, L"wxid_iso_b") == 1,
                      "poll_flash8-4 poll establishes isolated A=2 and B=1");

                const int64_t realNowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::system_clock::now().time_since_epoch())
                                              .count();
                auto triggerFlashAndWait = [&](int64_t evTs, int64_t probeNow) {
                    ImRawEvent fl;
                    fl.platform = ImPlatform::WeChat;
                    fl.appId = L"Weixin.exe";
                    fl.windowTitle = L"微信";
                    fl.timestampMs = evTs;
                    fl.windowHandle = 0x7943;
                    auto ing = agg.ingest(fl);
                    CHECK(ing.accepted && !ing.deduplicated, "poll_flash8-4 flash ingested");
                    fakeNowMs.store(probeNow);
                    CHECK(agg.requestUiaProbeAsync(ing.conversationId, probeNow), "poll_flash8-4 flash queued");
                    std::vector<std::wstring> upd;
                    for (int i = 0; i < 60; ++i) {
                        upd = agg.pollUiaUpdates();
                        if (!upd.empty()) break;
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    }
                    return upd;
                };

                // flash 仅 A 涨到 3 -> conv 仍 2，A=3, B=1, total=4
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions[0] = makeDigest(L"隔离甲\n3条未读\n16:31\n甲消息2", L"session_item_wxid_iso_a");
                }
                auto uFa = triggerFlashAndWait(realNowMs - 14000LL, 124000);
                auto sFa = agg.snapshot();
                CHECK(uFa.size() == 1 && uFa[0] == L"wechat:wxid_iso_a" &&
                          sFa.conversations.size() == 2 && sFa.totalUnread == 4 &&
                          findUnread(sFa, L"wxid_iso_a") == 3 && findUnread(sFa, L"wxid_iso_b") == 1,
                      "poll_flash8-4 flash for A merges into A=3 without affecting B=1");

                // flash 仅 B 涨到 2 -> conv 仍 2，A=3, B=2, total=5
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions[1] = makeDigest(L"隔离乙\n2条未读\n16:32\n乙消息2", L"session_item_wxid_iso_b");
                }
                auto uFb = triggerFlashAndWait(realNowMs - 11000LL, 126000);
                auto sFb = agg.snapshot();
                CHECK(uFb.size() == 1 && uFb[0] == L"wechat:wxid_iso_b" &&
                          sFb.conversations.size() == 2 && sFb.totalUnread == 5 &&
                          findUnread(sFb, L"wxid_iso_a") == 3 && findUnread(sFb, L"wxid_iso_b") == 2,
                      "poll_flash8-4 flash for B merges into B=2 without affecting A=3");

                // flash 新好友 C(2) -> 独立建卡，conv=3, A=3, B=2, C=2, total=7
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions.push_back(
                        makeDigest(L"隔离丙\n2条未读\n16:33\n丙消息1", L"session_item_wxid_iso_c"));
                }
                auto uFc = triggerFlashAndWait(realNowMs - 8000LL, 128000);
                auto sFc = agg.snapshot();
                CHECK(uFc.size() == 1 && sFc.conversations.size() == 3 && sFc.totalUnread == 7 &&
                          findUnread(sFc, L"wxid_iso_a") == 3 &&
                          findUnread(sFc, L"wxid_iso_b") == 2 &&
                          findUnread(sFc, L"wxid_iso_c") == 2,
                      "poll_flash8-4 flash for new friend C creates 3rd conv without disturbing A or B");

                // markRead A 清零后，flash A 来同文新消息 unread=1 -> 复用 A，conv 仍 3，A=1, B=2, C=2, total=5
                CHECK(agg.markRead(L"wechat:wxid_iso_a"), "poll_flash8-4 markRead A succeeds");
                CHECK(agg.snapshot().totalUnread == 4 && findUnread(agg.snapshot(), L"wxid_iso_a") == 0,
                      "poll_flash8-4 markRead A zeroes A unread only");
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions[0] = makeDigest(L"隔离甲\n1条未读\n16:34\n甲消息2", L"session_item_wxid_iso_a");
                }
                // 更新基线模拟 A 已读后再来 1 条新未读
                ImRawEvent flAfterRead;
                flAfterRead.platform = ImPlatform::WeChat;
                flAfterRead.appId = L"Weixin.exe";
                flAfterRead.windowTitle = L"微信";
                flAfterRead.timestampMs = realNowMs - 5000LL;
                flAfterRead.windowHandle = 0x7943;
                auto iAr = agg.ingest(flAfterRead);
                UiaProbeResult rAr;
                rAr.status = UiaStatus::Ok;
                rAr.hasVerifiedBody = true;
                rAr.sender = L"隔离甲";
                rAr.body = L"甲消息2";
                rAr.sessionKey = L"wxid_iso_a";
                rAr.unreadCount = 1;
                CHECK(agg.applyUiaResult(iAr.conversationId, iAr.generation, rAr),
                      "poll_flash8-4 flash A after markRead re-notifies and merges into A");
                auto sAr = agg.snapshot();
                CHECK(sAr.conversations.size() == 3 && sAr.totalUnread == 5 &&
                          findUnread(sAr, L"wxid_iso_a") == 1 &&
                          findUnread(sAr, L"wxid_iso_b") == 2 &&
                          findUnread(sAr, L"wxid_iso_c") == 2,
                      "poll_flash8-4 after markRead+flash A=1, B=2, C=2, total=5, conv=3");

                // 全空 poll 清零所有会话后，flash A 来 2 条未读 -> 复用 A，conv 仍 3，A=2, B=0, C=0, total=2
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions.clear();
                }
                fakeNowMs.store(130000);
                agg.pollActiveWindows(130000);
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                CHECK(agg.pollUiaUpdates().empty() && agg.snapshot().totalUnread == 0,
                      "poll_flash8-4 empty poll clears all conversations to totalUnread=0");

                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"隔离甲\n2条未读\n16:35\n全清后再来两条", L"session_item_wxid_iso_a")};
                }
                auto uAfterEmpty = triggerFlashAndWait(realNowMs - 2000LL, 132000);
                auto sAfterEmpty = agg.snapshot();
                CHECK(uAfterEmpty.size() == 1 && uAfterEmpty[0] == L"wechat:wxid_iso_a" &&
                          sAfterEmpty.conversations.size() == 3 && sAfterEmpty.totalUnread == 2 &&
                          findUnread(sAfterEmpty, L"wxid_iso_a") == 2 &&
                          findUnread(sAfterEmpty, L"wxid_iso_b") == 0 &&
                          findUnread(sAfterEmpty, L"wxid_iso_c") == 0,
                      "poll_flash8-4 flash A after empty poll merges into A=2 with B=0, C=0, total=2");

                agg.stopWorker();
            }
        }

        // 9p. probe_flash_dec9 回归：同正文 flash 权威未读回落（跨会话/同会话）、多步回落回升、不同正文回落与跨通道基线同步
        {
            // 9p-1: probe_flash_dec9 生产路径：poll(3, "好") -> flash(2, "好") 回落不弹窗 -> flash(3, "好") 正常通知并合并为单会话
            {
                WeChatBaselineCache cache;
                std::mutex cacheMu;
                std::atomic<int64_t> fakeNowMs{140000};
                std::mutex snapMu;
                WeChatSessionSnapshot currentSnap;
                currentSnap.available = true;

                ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                    return evaluateWeChatUiaProbe(
                        req,
                        cache,
                        cacheMu,
                        [&](uintptr_t, int) -> WeChatSessionSnapshot {
                            std::lock_guard<std::mutex> lk(snapMu);
                            return currentSnap;
                        },
                        [&]() -> int64_t { return fakeNowMs.load(); },
                        [](int) {},
                        60000);
                });
                agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                    return {ActiveImWindow{ImPlatform::WeChat, 0x7950, L"微信"}};
                });

                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 200;
                agg.configure(cfg);

                // 0) 空基线 seed
                agg.pollActiveWindows(140000);
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                CHECK(agg.pollUiaUpdates().empty(), "probe_flash_dec9-1 empty seed");

                // 1) poll 建立目标会话 unread=3, lastObs=3, body="好"
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"好友甲\n3条未读\n17:00\n好", L"session_item_wxid_dec9")};
                }
                fakeNowMs.store(142000);
                agg.pollActiveWindows(142000);
                std::vector<std::wstring> uPoll1;
                for (int i = 0; i < 60; ++i) {
                    uPoll1 = agg.pollUiaUpdates();
                    if (!uPoll1.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                auto s1 = agg.snapshot();
                CHECK(uPoll1.size() == 1 && uPoll1[0] == L"wechat:wxid_dec9" &&
                          s1.conversations.size() == 1 && s1.totalUnread == 3 &&
                          s1.conversations[0].unreadCount == 3 &&
                          s1.conversations[0].lastObservedUiaUnread == 3 &&
                          s1.conversations[0].body == L"好",
                      "probe_flash_dec9-1 poll establishes unread=3, lastObs=3, body=好");

                const int64_t realNowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::system_clock::now().time_since_epoch())
                                              .count();

                // 2) flash 同 key 同文权威未读回落为 2 -> applyUiaResult 返回 false，回落至 2 且清理占位
                ImRawEvent flDrop;
                flDrop.platform = ImPlatform::WeChat;
                flDrop.appId = L"Weixin.exe";
                flDrop.windowTitle = L"微信";
                flDrop.timestampMs = realNowMs - 8000LL;
                flDrop.windowHandle = 0x7950;
                auto iDrop = agg.ingest(flDrop);
                CHECK(iDrop.accepted && !iDrop.deduplicated, "probe_flash_dec9-1 drop flash ingested");
                UiaProbeResult rDrop;
                rDrop.status = UiaStatus::Ok;
                rDrop.hasVerifiedBody = true;
                rDrop.sender = L"好友甲";
                rDrop.body = L"好";
                rDrop.sessionKey = L"wxid_dec9";
                rDrop.unreadCount = 2;
                CHECK(!agg.applyUiaResult(iDrop.conversationId, iDrop.generation, rDrop),
                      "probe_flash_dec9-1 same-body authoritative unread drop 3->2 returns false (no popup)");
                auto s2 = agg.snapshot();
                CHECK(s2.conversations.size() == 1 && s2.conversations[0].id == L"wechat:wxid_dec9" &&
                          s2.totalUnread == 2 && s2.conversations[0].unreadCount == 2 &&
                          s2.conversations[0].lastObservedUiaUnread == 2,
                      "probe_flash_dec9-1 drop reconciles conv=1, total=2, unread=2, lastObs=2");

                // 2b) 未知未读数 (unreadCount==0) 同文重复 flash 仍判重返回 false 且不改 2
                ImRawEvent flZero = flDrop;
                flZero.timestampMs = realNowMs - 6000LL;
                auto iZero = agg.ingest(flZero);
                UiaProbeResult rZero = rDrop;
                rZero.unreadCount = 0;
                CHECK(!agg.applyUiaResult(iZero.conversationId, iZero.generation, rZero),
                      "probe_flash_dec9-1 unknown unreadCount=0 same-body duplicate still returns false");
                auto sZero = agg.snapshot();
                CHECK(sZero.conversations.size() == 1 && sZero.totalUnread == 2 &&
                          sZero.conversations[0].unreadCount == 2 &&
                          sZero.conversations[0].lastObservedUiaUnread == 2,
                      "probe_flash_dec9-1 unreadCount=0 duplicate keeps conv=1, total=2, lastObs=2");

                // 3) 随后同文新消息到达，flash 权威未读回升至 3 -> 通过异步生产路径返回 wechat:wxid_dec9 并通知
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"好友甲\n2条未读\n17:01\n好", L"session_item_wxid_dec9")};
                }
                {
                    std::lock_guard<std::mutex> lk(cacheMu);
                    WeChatSessionSnapshot loweredSnap;
                    loweredSnap.available = true;
                    loweredSnap.sessions = {makeDigest(L"好友甲\n2条未读\n17:01\n好", L"session_item_wxid_dec9")};
                    cache.seed(0x7950, loweredSnap, 143000);
                }
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"好友甲\n3条未读\n17:02\n好", L"session_item_wxid_dec9")};
                }
                ImRawEvent flRise = flDrop;
                flRise.timestampMs = realNowMs - 3000LL;
                auto iRise = agg.ingest(flRise);
                CHECK(iRise.accepted && !iRise.deduplicated, "probe_flash_dec9-1 rise flash ingested");
                fakeNowMs.store(144000);
                CHECK(agg.requestUiaProbeAsync(iRise.conversationId, 144000), "probe_flash_dec9-1 rise flash queued");
                std::vector<std::wstring> uRise;
                for (int i = 0; i < 60; ++i) {
                    uRise = agg.pollUiaUpdates();
                    if (!uRise.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                auto s3 = agg.snapshot();
                CHECK(uRise.size() == 1 && uRise[0] == L"wechat:wxid_dec9" &&
                          s3.conversations.size() == 1 && s3.totalUnread == 3 &&
                          s3.conversations[0].unreadCount == 3 &&
                          s3.conversations[0].lastObservedUiaUnread == 3,
                      "probe_flash_dec9-1 subsequent same-body flash 2->3 notifies with resolved ID wechat:wxid_dec9");

                agg.stopWorker();
            }

            // 9p-2: 多步回落与回升（5 -> 3 -> 1 -> 2 -> 4）：单次/并发多次 flash 与 poll 交错
            {
                WeChatBaselineCache cache;
                std::mutex cacheMu;
                std::atomic<int64_t> fakeNowMs{150000};
                std::mutex snapMu;
                WeChatSessionSnapshot currentSnap;
                currentSnap.available = true;

                ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                    return evaluateWeChatUiaProbe(
                        req,
                        cache,
                        cacheMu,
                        [&](uintptr_t, int) -> WeChatSessionSnapshot {
                            std::lock_guard<std::mutex> lk(snapMu);
                            return currentSnap;
                        },
                        [&]() -> int64_t { return fakeNowMs.load(); },
                        [](int) {},
                        60000);
                });
                agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                    return {ActiveImWindow{ImPlatform::WeChat, 0x7951, L"微信"}};
                });

                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 200;
                agg.configure(cfg);

                // seed 空基线
                agg.pollActiveWindows(150000);
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                (void)agg.pollUiaUpdates();

                // poll 建立 unread=5, body="好"
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"多步好友\n5条未读\n17:10\n好", L"session_item_wxid_step")};
                }
                fakeNowMs.store(152000);
                agg.pollActiveWindows(152000);
                std::vector<std::wstring> u5;
                for (int i = 0; i < 60; ++i) {
                    u5 = agg.pollUiaUpdates();
                    if (!u5.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                CHECK(u5.size() == 1 && agg.snapshot().totalUnread == 5, "probe_flash_dec9-2 poll establishes unread=5");

                const int64_t realNowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::system_clock::now().time_since_epoch())
                                              .count();
                auto makeFlashEvent = [&](int64_t ts) {
                    ImRawEvent ev;
                    ev.platform = ImPlatform::WeChat;
                    ev.appId = L"Weixin.exe";
                    ev.windowTitle = L"微信";
                    ev.timestampMs = ts;
                    ev.windowHandle = 0x7951;
                    return ev;
                };
                auto makeResult = [&](uint32_t unread, std::wstring_view body = L"好") {
                    UiaProbeResult r;
                    r.status = UiaStatus::Ok;
                    r.hasVerifiedBody = true;
                    r.sender = L"多步好友";
                    r.body = std::wstring(body);
                    r.sessionKey = L"wxid_step";
                    r.unreadCount = unread;
                    return r;
                };

                // 连续排队 2 次 flash 占位：先回落 5 -> 3，再回落 3 -> 1
                auto iA = agg.ingest(makeFlashEvent(realNowMs - 14000LL));
                auto iB = agg.ingest(makeFlashEvent(realNowMs - 12000LL));
                CHECK(iA.accepted && iB.accepted && !iB.deduplicated, "probe_flash_dec9-2 two flashes queued");
                CHECK(!agg.applyUiaResult(iA.conversationId, iA.generation, makeResult(3)),
                      "probe_flash_dec9-2 drop 5->3 returns false");
                CHECK(!agg.applyUiaResult(iB.conversationId, iB.generation, makeResult(1)),
                      "probe_flash_dec9-2 drop 3->1 returns false");
                auto s1 = agg.snapshot();
                CHECK(s1.conversations.size() == 1 && s1.totalUnread == 1 &&
                          s1.conversations[0].unreadCount == 1 &&
                          s1.conversations[0].lastObservedUiaUnread == 1,
                      "probe_flash_dec9-2 after 5->3->1 conv=1, total=1, unread=1, lastObs=1");

                // 单次 flash 回升 1 -> 2 -> 返回 true 并计 2
                auto iC = agg.ingest(makeFlashEvent(realNowMs - 9000LL));
                CHECK(agg.applyUiaResult(iC.conversationId, iC.generation, makeResult(2)),
                      "probe_flash_dec9-2 rise 1->2 via flash returns true");
                auto s2 = agg.snapshot();
                CHECK(s2.conversations.size() == 1 && s2.totalUnread == 2 &&
                          s2.conversations[0].unreadCount == 2 &&
                          s2.conversations[0].lastObservedUiaUnread == 2,
                      "probe_flash_dec9-2 after 1->2 conv=1, total=2, unread=2, lastObs=2");

                // 随后 poll 回升 2 -> 4 -> 返回 1 条更新并计 4
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"多步好友\n4条未读\n17:12\n好", L"session_item_wxid_step")};
                }
                fakeNowMs.store(154000);
                agg.pollActiveWindows(154000);
                std::vector<std::wstring> u4;
                for (int i = 0; i < 60; ++i) {
                    u4 = agg.pollUiaUpdates();
                    if (!u4.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                auto s4 = agg.snapshot();
                CHECK(u4.size() == 1 && u4[0] == L"wechat:wxid_step" &&
                          s4.conversations.size() == 1 && s4.totalUnread == 4 &&
                          s4.conversations[0].unreadCount == 4 &&
                          s4.conversations[0].lastObservedUiaUnread == 4,
                      "probe_flash_dec9-2 poll rise 2->4 notifies and reaches unread=4");

                agg.stopWorker();
            }

            // 9p-3: 同会话（flash -> flash）权威回落与回升，以及不同正文权威回落仍弹出新预览
            {
                ImAggregator agg;
                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                agg.configure(cfg);

                auto makeFlash = [](int64_t ts) {
                    ImRawEvent ev;
                    ev.platform = ImPlatform::WeChat;
                    ev.appId = L"Weixin.exe";
                    ev.windowTitle = L"微信";
                    ev.timestampMs = ts;
                    ev.windowHandle = 0x7952;
                    return ev;
                };
                auto makeRes = [](uint32_t unread, std::wstring_view body) {
                    UiaProbeResult r;
                    r.status = UiaStatus::Ok;
                    r.hasVerifiedBody = true;
                    r.sender = L"同会话好友";
                    r.body = std::wstring(body);
                    r.sessionKey = L"wxid_same_conv";
                    r.unreadCount = unread;
                    return r;
                };

                // flash(3, "好") -> 建卡并通知
                auto i1 = agg.ingest(makeFlash(200000));
                CHECK(agg.applyUiaResult(i1.conversationId, i1.generation, makeRes(3, L"好")),
                      "probe_flash_dec9-3 initial flash(3, 好) returns true");
                auto s1 = agg.snapshot();
                CHECK(s1.conversations.size() == 1 && s1.totalUnread == 3 &&
                          s1.conversations[0].unreadCount == 3 &&
                          s1.conversations[0].lastObservedUiaUnread == 3,
                      "probe_flash_dec9-3 initial flash sets unread=3");

                // flash(2, "好") -> 同会话权威回落：返回 false，不删已确认会话，未读回落至 2
                auto i2 = agg.ingest(makeFlash(203000));
                CHECK(i2.accepted && !i2.deduplicated, "probe_flash_dec9-3 second flash ingested");
                CHECK(!agg.applyUiaResult(i2.conversationId, i2.generation, makeRes(2, L"好")),
                      "probe_flash_dec9-3 same-conv drop 3->2 same body returns false");
                auto s2 = agg.snapshot();
                CHECK(s2.conversations.size() == 1 && s2.totalUnread == 2 &&
                          s2.conversations[0].unreadCount == 2 &&
                          s2.conversations[0].lastObservedUiaUnread == 2,
                      "probe_flash_dec9-3 same-conv drop reconciles to unread=2 without deleting conv");

                // flash(3, "好") -> 同文新消息回升 2 -> 3：返回 true，未读升至 3
                auto i3 = agg.ingest(makeFlash(206000));
                CHECK(agg.applyUiaResult(i3.conversationId, i3.generation, makeRes(3, L"好")),
                      "probe_flash_dec9-3 same-conv rise 2->3 same body returns true");
                auto s3 = agg.snapshot();
                CHECK(s3.conversations.size() == 1 && s3.totalUnread == 3 &&
                          s3.conversations[0].unreadCount == 3 &&
                          s3.conversations[0].lastObservedUiaUnread == 3,
                      "probe_flash_dec9-3 same-conv rise reaches unread=3");

                // flash(1, "新预览") -> 不同正文权威回落 3 -> 1：返回 true 显示新预览且未读校正为 1
                auto i4 = agg.ingest(makeFlash(209000));
                CHECK(agg.applyUiaResult(i4.conversationId, i4.generation, makeRes(1, L"新预览")),
                      "probe_flash_dec9-3 same-conv drop 3->1 with different body returns true");
                auto s4 = agg.snapshot();
                CHECK(s4.conversations.size() == 1 && s4.totalUnread == 1 &&
                          s4.conversations[0].unreadCount == 1 &&
                          s4.conversations[0].lastObservedUiaUnread == 1 &&
                          s4.conversations[0].body == L"新预览",
                      "probe_flash_dec9-3 different-body drop reconciles unread=1 and updates body");

                // 跨会话不同正文权威回落（poll 建立 3 条 -> flash 回落至 1 条且正文变化）-> 返回 true
                ImRawEvent pollOther;
                pollOther.platform = ImPlatform::WeChat;
                pollOther.appId = L"Weixin.exe";
                pollOther.sender = L"跨会话好友";
                pollOther.sessionKey = L"wxid_diff_drop";
                pollOther.toastBody = L"旧预览";
                pollOther.observedUnread = 3;
                pollOther.observedUnreadDelta = 3;
                pollOther.timestampMs = 210000;
                pollOther.windowHandle = 0x7952;
                auto ip = agg.ingest(pollOther);
                CHECK(ip.accepted && ip.shouldPopup, "probe_flash_dec9-3 cross-conv target created");

                auto i5 = agg.ingest(makeFlash(212000));
                UiaProbeResult rDiffDrop;
                rDiffDrop.status = UiaStatus::Ok;
                rDiffDrop.hasVerifiedBody = true;
                rDiffDrop.sender = L"跨会话好友";
                rDiffDrop.body = L"新回落预览";
                rDiffDrop.sessionKey = L"wxid_diff_drop";
                rDiffDrop.unreadCount = 1;
                CHECK(agg.applyUiaResult(i5.conversationId, i5.generation, rDiffDrop),
                      "probe_flash_dec9-3 cross-conv drop 3->1 with different body returns true");
                auto s5 = agg.snapshot();
                bool foundDiffDrop = false;
                for (const auto& c : s5.conversations) {
                    if (c.sessionKey == L"wxid_diff_drop") {
                        foundDiffDrop = true;
                        CHECK(c.unreadCount == 1 && c.lastObservedUiaUnread == 1 && c.body == L"新回落预览",
                              "probe_flash_dec9-3 cross-conv different-body drop reconciles to unread=1 and new body");
                    }
                }
                CHECK(foundDiffDrop && s5.conversations.size() == 2 && s5.totalUnread == 2,
                      "probe_flash_dec9-3 cross-conv different-body drop leaves 2 isolated convs with total=2");

                agg.stopWorker();
            }

            // 9p-4: flash 回落 -> poll 回升，以及 poll 回落 -> flash 回升，验证 activePolls_ 与 dedupeHistory_ 同步
            {
                WeChatBaselineCache cache;
                std::mutex cacheMu;
                std::atomic<int64_t> fakeNowMs{160000};
                std::mutex snapMu;
                WeChatSessionSnapshot currentSnap;
                currentSnap.available = true;

                ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                    return evaluateWeChatUiaProbe(
                        req,
                        cache,
                        cacheMu,
                        [&](uintptr_t, int) -> WeChatSessionSnapshot {
                            std::lock_guard<std::mutex> lk(snapMu);
                            return currentSnap;
                        },
                        [&]() -> int64_t { return fakeNowMs.load(); },
                        [](int) {},
                        60000);
                });
                agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                    return {ActiveImWindow{ImPlatform::WeChat, 0x7953, L"微信"}};
                });

                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 200;
                agg.configure(cfg);

                // 空基线 seed
                agg.pollActiveWindows(160000);
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                (void)agg.pollUiaUpdates();

                // 1) poll(3, "好")
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"同步好友\n3条未读\n17:20\n好", L"session_item_wxid_sync9p")};
                }
                fakeNowMs.store(162000);
                agg.pollActiveWindows(162000);
                std::vector<std::wstring> u1;
                for (int i = 0; i < 60; ++i) {
                    u1 = agg.pollUiaUpdates();
                    if (!u1.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                CHECK(u1.size() == 1 && agg.snapshot().totalUnread == 3, "probe_flash_dec9-4 poll(3, 好) established");

                const int64_t realNowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::system_clock::now().time_since_epoch())
                                              .count();

                // 2) flash(2, "好") 回落 -> 同步下调 activePolls_ 与 dedupeHistory_ 至 2
                ImRawEvent fl1;
                fl1.platform = ImPlatform::WeChat;
                fl1.appId = L"Weixin.exe";
                fl1.windowTitle = L"微信";
                fl1.timestampMs = realNowMs - 10000LL;
                fl1.windowHandle = 0x7953;
                auto i1 = agg.ingest(fl1);
                UiaProbeResult rDrop2;
                rDrop2.status = UiaStatus::Ok;
                rDrop2.hasVerifiedBody = true;
                rDrop2.sender = L"同步好友";
                rDrop2.body = L"好";
                rDrop2.sessionKey = L"wxid_sync9p";
                rDrop2.unreadCount = 2;
                CHECK(!agg.applyUiaResult(i1.conversationId, i1.generation, rDrop2),
                      "probe_flash_dec9-4 flash drop 3->2 returns false");
                CHECK(agg.snapshot().totalUnread == 2 && agg.snapshot().conversations.size() == 1,
                      "probe_flash_dec9-4 flash drop reconciles to 2");

                // 3) 紧接 poll(3, "好") -> 因 activePolls_ 与 dedupeHistory_ 已降到 2，同文 3 能正常触发通知！
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"同步好友\n3条未读\n17:21\n好", L"session_item_wxid_sync9p")};
                }
                fakeNowMs.store(164000);
                agg.pollActiveWindows(164000);
                std::vector<std::wstring> u2;
                for (int i = 0; i < 60; ++i) {
                    u2 = agg.pollUiaUpdates();
                    if (!u2.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                auto s2 = agg.snapshot();
                CHECK(u2.size() == 1 && u2[0] == L"wechat:wxid_sync9p" &&
                          s2.conversations.size() == 1 && s2.totalUnread == 3 &&
                          s2.conversations[0].unreadCount == 3 &&
                          s2.conversations[0].lastObservedUiaUnread == 3,
                      "probe_flash_dec9-4 poll rise 2->3 after flash drop notifies cleanly");

                // 4) poll(1, "好") 回落 3 -> 1（0 更新，total=1）
                {
                    std::lock_guard<std::mutex> lk(snapMu);
                    currentSnap.sessions = {makeDigest(L"同步好友\n1条未读\n17:22\n好", L"session_item_wxid_sync9p")};
                }
                fakeNowMs.store(166000);
                agg.pollActiveWindows(166000);
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
                CHECK(agg.pollUiaUpdates().empty() && agg.snapshot().totalUnread == 1 &&
                          agg.snapshot().conversations[0].lastObservedUiaUnread == 1,
                      "probe_flash_dec9-4 poll drop 3->1 lowers unread and lastObs to 1 without popup");

                // 5) 紧接 flash(2, "好") 回升 1 -> 2 -> 返回 true，conv=1, total=2, unread=2, lastObs=2
                ImRawEvent fl2 = fl1;
                fl2.timestampMs = realNowMs - 4000LL;
                auto i2 = agg.ingest(fl2);
                UiaProbeResult rRise2 = rDrop2;
                rRise2.unreadCount = 2;
                CHECK(agg.applyUiaResult(i2.conversationId, i2.generation, rRise2),
                      "probe_flash_dec9-4 flash rise 1->2 after poll drop returns true");
                auto s3 = agg.snapshot();
                CHECK(s3.conversations.size() == 1 && s3.totalUnread == 2 &&
                          s3.conversations[0].unreadCount == 2 &&
                          s3.conversations[0].lastObservedUiaUnread == 2,
                      "probe_flash_dec9-4 flash rise 1->2 reaches conv=1, total=2, unread=2, lastObs=2");

                agg.stopWorker();
            }
        }

        // 9q. 无 sessionKey 的 Toast 与带 wxid 的 UIA poll/闪烁交叉合并，以及重叠闪烁回退后的权威计数对账
        {
            const int64_t wallNowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::system_clock::now().time_since_epoch())
                                          .count();

            // 9q-1: Toast 先到 -> poll 确认同一条消息不得拆出第二张卡/重复弹窗；
            // 随后同文未读 1 -> 2 必须复用原卡并只补 +1。
            {
                std::mutex pollMu;
                UiaProbeResult pollResult;
                pollResult.status = UiaStatus::Empty;
                pollResult.hasSessionSnapshot = true;
                std::atomic<int> pollCalls{0};
                ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                    if (req.conversationId.starts_with(L"poll:")) {
                        ++pollCalls;
                        std::lock_guard<std::mutex> lk(pollMu);
                        return pollResult;
                    }
                    UiaProbeResult r;
                    r.status = UiaStatus::Unavailable;
                    return r;
                });
                agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                    return {ActiveImWindow{ImPlatform::WeChat, 0x9a01, L"微信"}};
                });
                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 100;
                cfg.dedupeWindowSeconds = 60;
                agg.configure(cfg);

                agg.pollActiveWindows(1000);
                for (int i = 0; i < 200 && pollCalls.load() < 1; ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(30));
                CHECK(pollCalls.load() == 1 && agg.pollUiaUpdates().empty(),
                      "toast-poll 9q-1 empty snapshot seeds baseline");

                ImRawEvent toast;
                toast.platform = ImPlatform::WeChat;
                toast.appId = L"Weixin.exe";
                toast.windowTitle = L"微信";
                toast.sender = L"好友A";
                toast.toastBody = L"好";
                toast.timestampMs = wallNowMs;
                toast.windowHandle = 0x9a01;
                auto toastIng = agg.ingest(toast);
                CHECK(toastIng.accepted && !toastIng.deduplicated && toastIng.shouldPopup,
                      "toast-poll 9q-1 keyless Toast accepted and popped once");
                CHECK(agg.snapshot().totalUnread == 1 && agg.snapshot().conversations.size() == 1,
                      "toast-poll 9q-1 Toast alone creates one card/unread");

                {
                    std::lock_guard<std::mutex> lk(pollMu);
                    pollResult = UiaProbeResult{};
                    pollResult.status = UiaStatus::Ok;
                    pollResult.hasVerifiedBody = true;
                    pollResult.hasSessionSnapshot = true;
                    pollResult.sender = L"好友A";
                    pollResult.body = L"好";
                    pollResult.sessionKey = L"wxid_a";
                    pollResult.unreadCount = 1;
                    pollResult.observedSessions = {{L"wxid_a", L"好友A", L"好", 1}};
                }
                agg.pollActiveWindows(5000);
                for (int i = 0; i < 200 && pollCalls.load() < 2; ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                std::vector<std::wstring> firstPollUpdates;
                for (int i = 0; i < 200; ++i) {
                    auto got = agg.pollUiaUpdates();
                    firstPollUpdates.insert(firstPollUpdates.end(), got.begin(), got.end());
                    auto snapNow = agg.snapshot();
                    if (snapNow.conversations.size() == 1 &&
                        snapNow.conversations[0].lastObservedUiaUnread == 1) {
                        break;
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                auto s1 = agg.snapshot();
                CHECK(pollCalls.load() == 2 && firstPollUpdates.empty() && s1.conversations.size() == 1 &&
                          s1.totalUnread == 1 && s1.conversations[0].id == toastIng.conversationId &&
                          s1.conversations[0].sessionKey == L"wxid_a" && s1.conversations[0].unreadCount == 1 &&
                          s1.conversations[0].lastObservedUiaUnread == 1,
                      "toast-poll 9q-1 poll of same message merges into existing Toast card without duplicate popup");

                {
                    std::lock_guard<std::mutex> lk(pollMu);
                    pollResult.unreadCount = 2;
                    pollResult.observedSessions = {{L"wxid_a", L"好友A", L"好", 2}};
                }
                agg.pollActiveWindows(8000);
                for (int i = 0; i < 200 && pollCalls.load() < 3; ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                std::vector<std::wstring> secondPollUpdates;
                for (int i = 0; i < 200; ++i) {
                    secondPollUpdates = agg.pollUiaUpdates();
                    if (!secondPollUpdates.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                auto s2 = agg.snapshot();
                CHECK(pollCalls.load() == 3 && secondPollUpdates.size() == 1 &&
                          secondPollUpdates[0] == toastIng.conversationId && s2.conversations.size() == 1 &&
                          s2.totalUnread == 2 && s2.conversations[0].unreadCount == 2 &&
                          s2.conversations[0].lastObservedUiaUnread == 2 &&
                          s2.conversations[0].bodySource == BodySource::Uia,
                      "toast-poll 9q-1 same-body poll 1->2 reuses card and credits exactly +1");
                agg.stopWorker();
            }

            // 9q-2: poll 先到（稳定 key）-> 同一 Toast 与后续新 Toast 均复用该卡，不另建 sender-only 重复卡。
            {
                std::mutex pollMu;
                UiaProbeResult pollResult;
                pollResult.status = UiaStatus::Empty;
                pollResult.hasSessionSnapshot = true;
                std::atomic<int> pollCalls{0};
                ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                    if (req.conversationId.starts_with(L"poll:")) {
                        ++pollCalls;
                        std::lock_guard<std::mutex> lk(pollMu);
                        return pollResult;
                    }
                    UiaProbeResult r;
                    r.status = UiaStatus::Unavailable;
                    return r;
                });
                agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                    return {ActiveImWindow{ImPlatform::WeChat, 0x9a02, L"微信"}};
                });
                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 100;
                cfg.dedupeWindowSeconds = 60;
                agg.configure(cfg);
                agg.pollActiveWindows(1000);
                for (int i = 0; i < 200 && pollCalls.load() < 1; ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(30));
                CHECK(pollCalls.load() == 1 && agg.pollUiaUpdates().empty(),
                      "toast-poll 9q-2 empty snapshot seeds baseline");

                {
                    std::lock_guard<std::mutex> lk(pollMu);
                    pollResult = UiaProbeResult{};
                    pollResult.status = UiaStatus::Ok;
                    pollResult.hasVerifiedBody = true;
                    pollResult.hasSessionSnapshot = true;
                    pollResult.sender = L"好友B";
                    pollResult.body = L"收到";
                    pollResult.sessionKey = L"wxid_b";
                    pollResult.unreadCount = 1;
                    pollResult.observedSessions = {{L"wxid_b", L"好友B", L"收到", 1}};
                }
                agg.pollActiveWindows(5000);
                for (int i = 0; i < 200 && pollCalls.load() < 2; ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                std::vector<std::wstring> pollUpdates;
                for (int i = 0; i < 200; ++i) {
                    pollUpdates = agg.pollUiaUpdates();
                    if (!pollUpdates.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                auto s0 = agg.snapshot();
                CHECK(pollCalls.load() == 2 && pollUpdates.size() == 1 && pollUpdates[0] == L"wechat:wxid_b" &&
                          s0.conversations.size() == 1 && s0.totalUnread == 1,
                      "toast-poll 9q-2 poll first creates keyed card");

                ImRawEvent toast;
                toast.platform = ImPlatform::WeChat;
                toast.appId = L"Weixin.exe";
                toast.windowTitle = L"微信";
                toast.sender = L"好友B";
                toast.toastBody = L"收到";
                toast.timestampMs = wallNowMs;
                toast.windowHandle = 0x9a02;
                auto sameToast = agg.ingest(toast);
                CHECK(sameToast.accepted && sameToast.deduplicated && !sameToast.shouldPopup &&
                          sameToast.conversationId == L"wechat:wxid_b",
                      "toast-poll 9q-2 Toast for already-notified poll message is deduplicated onto keyed card");
                auto s1 = agg.snapshot();
                CHECK(s1.conversations.size() == 1 && s1.totalUnread == 1 &&
                          s1.conversations[0].id == L"wechat:wxid_b",
                      "toast-poll 9q-2 same Toast keeps single keyed card/unread");

                toast.toastBody = L"新消息";
                toast.timestampMs = wallNowMs + 5000;
                auto nextToast = agg.ingest(toast);
                auto s2 = agg.snapshot();
                CHECK(nextToast.accepted && !nextToast.deduplicated && nextToast.shouldPopup &&
                          nextToast.conversationId == L"wechat:wxid_b" && s2.conversations.size() == 1 &&
                          s2.totalUnread == 2 && s2.conversations[0].body == L"新消息",
                      "toast-poll 9q-2 subsequent Toast reuses keyed card and adds one unread");
                agg.stopWorker();
            }

            // 9q-3: 首探在途 + 第二次闪烁入队被节流触发通用回退；随后首探权威结果 unread=2 到达时，
            // 回退占位必须并入权威观测值，不能累加成 3。
            {
                std::mutex gateMu;
                std::condition_variable gateCv;
                bool entered = false;
                bool release = false;
                ImAggregator agg([&](const UiaProbeRequest&) -> UiaProbeResult {
                    {
                        std::unique_lock<std::mutex> lk(gateMu);
                        entered = true;
                        gateCv.notify_all();
                        gateCv.wait(lk, [&]() { return release; });
                    }
                    UiaProbeResult r;
                    r.status = UiaStatus::Ok;
                    r.hasVerifiedBody = true;
                    r.sender = L"好友C";
                    r.body = L"好";
                    r.sessionKey = L"wxid_c";
                    r.unreadCount = 2;
                    return r;
                });
                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 5000;
                cfg.dedupeWindowSeconds = 8;
                agg.configure(cfg);

                ImRawEvent firstFlash;
                firstFlash.platform = ImPlatform::WeChat;
                firstFlash.appId = L"Weixin.exe";
                firstFlash.windowTitle = L"微信";
                firstFlash.windowHandle = 0x9a03;
                firstFlash.timestampMs = wallNowMs;
                auto firstIng = agg.ingest(firstFlash);
                CHECK(firstIng.accepted && !firstIng.shouldPopup &&
                          agg.requestUiaProbeAsync(firstIng.conversationId, 50000),
                      "overlap-fallback 9q-3 first flash probe queued");
                {
                    std::unique_lock<std::mutex> lk(gateMu);
                    gateCv.wait_for(lk, std::chrono::seconds(2), [&]() { return entered; });
                }

                ImRawEvent secondFlash = firstFlash;
                secondFlash.timestampMs = wallNowMs + 2200;
                auto secondIng = agg.ingest(secondFlash);
                CHECK(secondIng.accepted && !secondIng.shouldPopup &&
                          !agg.requestUiaProbeAsync(secondIng.conversationId, 52200),
                      "overlap-fallback 9q-3 second flash is throttled and uses honest fallback");
                auto fallbackUpdates = agg.pollUiaUpdates();
                auto sFallback = agg.snapshot();
                CHECK(fallbackUpdates.size() == 1 && fallbackUpdates[0] == secondIng.conversationId &&
                          sFallback.conversations.size() == 1 && sFallback.totalUnread == 2 &&
                          sFallback.conversations[0].pendingFlashCount == 1,
                      "overlap-fallback 9q-3 fallback notifies and keeps pending/fallback unread");

                {
                    std::lock_guard<std::mutex> lk(gateMu);
                    release = true;
                }
                gateCv.notify_all();
                std::vector<std::wstring> verifiedUpdates;
                for (int i = 0; i < 200; ++i) {
                    verifiedUpdates = agg.pollUiaUpdates();
                    if (!verifiedUpdates.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                auto sVerified = agg.snapshot();
                CHECK(verifiedUpdates.size() == 1 && verifiedUpdates[0] == firstIng.conversationId &&
                          sVerified.conversations.size() == 1 && sVerified.totalUnread == 2 &&
                          sVerified.conversations[0].unreadCount == 2 &&
                          sVerified.conversations[0].lastObservedUiaUnread == 2 &&
                          sVerified.conversations[0].pendingFlashCount == 0 &&
                          sVerified.conversations[0].body == L"好",
                      "overlap-fallback 9q-3 verified unread=2 absorbs fallback placeholder instead of counting 3");
                agg.stopWorker();
            }

            // 9q-4: 重叠回退后的首探权威值尚未追平回退消息（unread=1）时保留已通知的回退占位，
            // 后续观测 1（同一回退）不得重复累加，升到 2 时才补 +1。
            {
                std::mutex gateMu;
                std::condition_variable gateCv;
                bool entered = false;
                bool release = false;
                ImAggregator agg([&](const UiaProbeRequest&) -> UiaProbeResult {
                    {
                        std::unique_lock<std::mutex> lk(gateMu);
                        entered = true;
                        gateCv.notify_all();
                        gateCv.wait(lk, [&]() { return release; });
                    }
                    UiaProbeResult r;
                    r.status = UiaStatus::Ok;
                    r.hasVerifiedBody = true;
                    r.sender = L"好友D";
                    r.body = L"好";
                    r.sessionKey = L"wxid_d";
                    r.unreadCount = 1;
                    return r;
                });
                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.uiaThrottleMs = 5000;
                cfg.dedupeWindowSeconds = 60;
                agg.configure(cfg);

                ImRawEvent firstFlash;
                firstFlash.platform = ImPlatform::WeChat;
                firstFlash.appId = L"Weixin.exe";
                firstFlash.windowTitle = L"微信";
                firstFlash.windowHandle = 0x9a04;
                firstFlash.timestampMs = wallNowMs;
                auto firstIng = agg.ingest(firstFlash);
                CHECK(agg.requestUiaProbeAsync(firstIng.conversationId, 50000),
                      "overlap-fallback 9q-4 first flash probe queued");
                {
                    std::unique_lock<std::mutex> lk(gateMu);
                    gateCv.wait_for(lk, std::chrono::seconds(2), [&]() { return entered; });
                }
                ImRawEvent secondFlash = firstFlash;
                secondFlash.timestampMs = wallNowMs + 2200;
                auto secondIng = agg.ingest(secondFlash);
                CHECK(!agg.requestUiaProbeAsync(secondIng.conversationId, 52200) &&
                          agg.pollUiaUpdates().size() == 1,
                      "overlap-fallback 9q-4 second flash triggers generic fallback");
                {
                    std::lock_guard<std::mutex> lk(gateMu);
                    release = true;
                }
                gateCv.notify_all();
                std::vector<std::wstring> verifiedUpdates;
                for (int i = 0; i < 200; ++i) {
                    verifiedUpdates = agg.pollUiaUpdates();
                    if (!verifiedUpdates.empty()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                auto s1 = agg.snapshot();
                CHECK(verifiedUpdates.size() == 1 && s1.conversations.size() == 1 && s1.totalUnread == 2 &&
                          s1.conversations[0].unreadCount == 2 &&
                          s1.conversations[0].lastObservedUiaUnread == 1 &&
                          s1.conversations[0].fallbackFlashCount == 1,
                      "overlap-fallback 9q-4 stale authoritative unread=1 keeps already-notified fallback count=2");

                ImRawEvent sameCountPoll;
                sameCountPoll.platform = ImPlatform::WeChat;
                sameCountPoll.appId = L"Weixin.exe";
                sameCountPoll.windowTitle = L"微信";
                sameCountPoll.sender = L"好友D";
                sameCountPoll.toastBody = L"好";
                sameCountPoll.sessionKey = L"wxid_d";
                sameCountPoll.observedUnread = 2;
                sameCountPoll.timestampMs = wallNowMs + 5000;
                sameCountPoll.windowHandle = 0x9a04;
                auto sameIng = agg.ingest(sameCountPoll);
                CHECK(sameIng.accepted && !sameIng.shouldPopup && agg.snapshot().totalUnread == 2,
                      "overlap-fallback 9q-4 subsequent observed=2 does not double-count the fallback message");

                sameCountPoll.observedUnread = 3;
                sameCountPoll.timestampMs = wallNowMs + 6000;
                auto nextIng = agg.ingest(sameCountPoll);
                CHECK(nextIng.accepted && nextIng.shouldPopup && agg.snapshot().totalUnread == 3,
                      "overlap-fallback 9q-4 next real increment 2->3 adds exactly one unread");
                agg.stopWorker();
            }

            // 9q-5: 两个同名但不同 wxid 的已确认联系人存在时，无 key 的 Toast 不得被猜测性并入任一会话。
            {
                ImAggregator agg;
                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.dedupeWindowSeconds = 60;
                agg.configure(cfg);
                ImRawEvent first;
                first.platform = ImPlatform::WeChat;
                first.appId = L"Weixin.exe";
                first.windowTitle = L"微信";
                first.sender = L"小明";
                first.sessionKey = L"wxid_same_name_a";
                first.toastBody = L"甲消息";
                first.observedUnread = 1;
                first.timestampMs = wallNowMs;
                auto a = agg.ingest(first);
                ImRawEvent second = first;
                second.sessionKey = L"wxid_same_name_b";
                second.toastBody = L"乙消息";
                second.timestampMs = wallNowMs + 1000;
                auto b = agg.ingest(second);
                ImRawEvent keyless = first;
                keyless.sessionKey.clear();
                keyless.observedUnread = 0;
                keyless.toastBody = L"新Toast";
                keyless.timestampMs = wallNowMs + 2000;
                auto c = agg.ingest(keyless);
                auto snap = agg.snapshot();
                auto ca = agg.findConversation(a.conversationId);
                auto cb = agg.findConversation(b.conversationId);
                CHECK(c.accepted && c.conversationId != a.conversationId && c.conversationId != b.conversationId &&
                          ca.has_value() && ca->body == L"甲消息" && ca->unreadCount == 1 && ca->sessionKey == L"wxid_same_name_a" &&
                          cb.has_value() && cb->body == L"乙消息" && cb->unreadCount == 1 && cb->sessionKey == L"wxid_same_name_b" &&
                          snap.conversations.size() == 3 && snap.totalUnread == 3,
                      "ambiguous keyless Toast is not merged into either same-name keyed contact");
            }

            // 9q-6: 唯一无 key Toast 与闪烁验证结果对齐：同一条消息不重复弹窗，随后同文未读上升并入原 Toast 卡。
            {
                ImAggregator agg;
                ImConfig cfg;
                cfg.enabled = true;
                cfg.wechat = true;
                cfg.uiaReadBody = true;
                cfg.dedupeWindowSeconds = 8;
                agg.configure(cfg);
                ImRawEvent toast;
                toast.platform = ImPlatform::WeChat;
                toast.appId = L"Weixin.exe";
                toast.windowTitle = L"微信";
                toast.sender = L"好友E";
                toast.toastBody = L"好";
                toast.timestampMs = wallNowMs;
                toast.windowHandle = 0x9a06;
                auto ti = agg.ingest(toast);

                ImRawEvent flash = toast;
                flash.sender.clear();
                flash.toastBody.clear();
                flash.timestampMs = wallNowMs + 3000;
                auto fi1 = agg.ingest(flash);
                UiaProbeResult r1;
                r1.status = UiaStatus::Ok;
                r1.hasVerifiedBody = true;
                r1.sender = L"好友E";
                r1.body = L"好";
                r1.sessionKey = L"wxid_e";
                r1.unreadCount = 1;
                CHECK(ti.accepted && ti.shouldPopup && fi1.accepted && !fi1.shouldPopup &&
                          !agg.applyUiaResult(fi1.conversationId, fi1.generation, r1),
                      "unique keyless Toast deduplicates matching flash verification");
                auto s1 = agg.snapshot();
                CHECK(s1.conversations.size() == 1 && s1.totalUnread == 1 &&
                          s1.conversations[0].id == ti.conversationId,
                      "Toast + matching flash keeps one card and one unread");

                flash.timestampMs = wallNowMs + 6000;
                auto fi2 = agg.ingest(flash);
                UiaProbeResult r2 = r1;
                r2.unreadCount = 2;
                CHECK(fi2.accepted && agg.applyUiaResult(fi2.conversationId, fi2.generation, r2),
                      "subsequent same-body flash unread 1->2 notifies through Toast card");
                auto s2 = agg.snapshot();
                CHECK(s2.conversations.size() == 1 && s2.totalUnread == 2 &&
                          s2.conversations[0].id == ti.conversationId &&
                          s2.conversations[0].unreadCount == 2 &&
                          s2.conversations[0].sessionKey == L"wxid_e" &&
                          s2.conversations[0].body == L"好",
                      "same-body flash merges into unique Toast target and credits exactly +1");
            }

            // 9r. 复核追加：poll 已确认后新 Toast 的本地增量与下一次 poll 对账；重叠闪烁回退与 keyed 卡合并。
            {
                auto makeOk = [](const wchar_t* sender, const wchar_t* body, const wchar_t* key, uint32_t unread) {
                    UiaProbeResult r;
                    r.status = UiaStatus::Ok;
                    r.hasVerifiedBody = true;
                    r.sender = sender;
                    r.body = body;
                    r.sessionKey = key;
                    r.unreadCount = unread;
                    return r;
                };

                // 9r-1: poll 已确认 收到/1 → 无 key Toast 新消息（本地 unread=2, lastObs=1）
                // → poll 确认 新消息/2：不得重复弹窗或累加到 3；真正新增到 3 时仍须通知。
                {
                    std::mutex pollMu;
                    UiaProbeResult pollResult;
                    pollResult.status = UiaStatus::Empty;
                    pollResult.hasSessionSnapshot = true;
                    std::atomic<int> pollCalls{0};
                    ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                        if (req.conversationId.starts_with(L"poll:")) {
                            ++pollCalls;
                            std::lock_guard<std::mutex> lk(pollMu);
                            return pollResult;
                        }
                        UiaProbeResult r;
                        r.status = UiaStatus::Unavailable;
                        return r;
                    });
                    agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                        return {ActiveImWindow{ImPlatform::WeChat, 0x9b01, L"微信"}};
                    });
                    ImConfig cfg;
                    cfg.enabled = true;
                    cfg.wechat = true;
                    cfg.uiaReadBody = true;
                    cfg.uiaThrottleMs = 100;
                    cfg.dedupeWindowSeconds = 60;
                    agg.configure(cfg);
                    auto waitPoll = [&](int target) {
                        for (int i = 0; i < 300 && pollCalls.load() < target; ++i) {
                            std::this_thread::sleep_for(std::chrono::milliseconds(5));
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(30));
                    };
                    agg.pollActiveWindows(1000);
                    waitPoll(1);
                    CHECK(agg.pollUiaUpdates().empty(), "poll-toast-poll 9r-1 empty baseline seeded");

                    {
                        std::lock_guard<std::mutex> lk(pollMu);
                        pollResult = UiaProbeResult{};
                        pollResult.status = UiaStatus::Ok;
                        pollResult.hasVerifiedBody = true;
                        pollResult.hasSessionSnapshot = true;
                        pollResult.observedSessions = {{L"wxid_b", L"好友B", L"收到", 1}};
                    }
                    agg.pollActiveWindows(5000);
                    waitPoll(2);
                    std::vector<std::wstring> firstUpdates;
                    for (int i = 0; i < 200; ++i) {
                        firstUpdates = agg.pollUiaUpdates();
                        if (!firstUpdates.empty()) break;
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    }
                    CHECK(firstUpdates.size() == 1 && firstUpdates[0] == L"wechat:wxid_b" &&
                              agg.snapshot().totalUnread == 1,
                          "poll-toast-poll 9r-1 initial poll confirms unread=1");

                    ImRawEvent toast;
                    toast.platform = ImPlatform::WeChat;
                    toast.appId = L"Weixin.exe";
                    toast.windowTitle = L"微信";
                    toast.sender = L"好友B";
                    toast.toastBody = L"新消息";
                    toast.timestampMs = wallNowMs + 1000;
                    toast.windowHandle = 0x9b01;
                    auto ti = agg.ingest(toast);
                    auto sToast = agg.snapshot();
                    CHECK(ti.accepted && !ti.deduplicated && ti.shouldPopup && ti.conversationId == L"wechat:wxid_b" &&
                              sToast.conversations.size() == 1 && sToast.totalUnread == 2 &&
                              sToast.conversations[0].lastObservedUiaUnread == 1 &&
                              sToast.conversations[0].pendingLocalUnread == 1,
                          "poll-toast-poll 9r-1 new Toast adds one local pending unread to keyed card");

                    {
                        std::lock_guard<std::mutex> lk(pollMu);
                        pollResult.observedSessions = {{L"wxid_b", L"好友B", L"新消息", 2}};
                    }
                    agg.pollActiveWindows(9000);
                    waitPoll(3);
                    std::vector<std::wstring> confirmUpdates;
                    for (int i = 0; i < 200; ++i) {
                        auto got = agg.pollUiaUpdates();
                        confirmUpdates.insert(confirmUpdates.end(), got.begin(), got.end());
                        auto snapNow = agg.snapshot();
                        if (snapNow.conversations.size() == 1 &&
                            snapNow.conversations[0].lastObservedUiaUnread == 2) {
                            break;
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    }
                    auto sConfirmed = agg.snapshot();
                    CHECK(confirmUpdates.empty() && sConfirmed.conversations.size() == 1 &&
                              sConfirmed.totalUnread == 2 && sConfirmed.conversations[0].unreadCount == 2 &&
                              sConfirmed.conversations[0].lastObservedUiaUnread == 2 &&
                              sConfirmed.conversations[0].pendingLocalUnread == 0,
                          "poll-toast-poll 9r-1 poll confirming Toast batch does not popup or add unread again");

                    {
                        std::lock_guard<std::mutex> lk(pollMu);
                        pollResult.observedSessions = {{L"wxid_b", L"好友B", L"新消息", 3}};
                    }
                    agg.pollActiveWindows(13000);
                    waitPoll(4);
                    std::vector<std::wstring> newUpdates;
                    for (int i = 0; i < 200; ++i) {
                        newUpdates = agg.pollUiaUpdates();
                        if (!newUpdates.empty()) break;
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    }
                    auto sNew = agg.snapshot();
                    CHECK(newUpdates.size() == 1 && newUpdates[0] == L"wechat:wxid_b" &&
                              sNew.conversations.size() == 1 && sNew.totalUnread == 3 &&
                              sNew.conversations[0].unreadCount == 3 &&
                              sNew.conversations[0].lastObservedUiaUnread == 3,
                          "poll-toast-poll 9r-1 genuine next unread=3 still notifies and reaches total=3");
                    agg.stopWorker();
                }

                // 9r-2: poll 已有 keyed 卡 unread=1，三个真实新消息闪烁；gen1/gen2 验证 unread=3，gen3 节流回退。
                // 合并后必须只留 keyed 单卡 unread=3，不能残留 fallback 幽灵占位。
                {
                    std::mutex pollMu;
                    UiaProbeResult pollResult;
                    pollResult.status = UiaStatus::Empty;
                    pollResult.hasSessionSnapshot = true;
                    std::atomic<int> pollCalls{0};
                    std::atomic<int> flashCalls{0};
                    std::mutex gateMu;
                    std::condition_variable gateCv;
                    bool entered = false;
                    bool release = false;
                    ImAggregator agg([&](const UiaProbeRequest& req) -> UiaProbeResult {
                        if (req.conversationId.starts_with(L"poll:")) {
                            ++pollCalls;
                            std::lock_guard<std::mutex> lk(pollMu);
                            return pollResult;
                        }
                        ++flashCalls;
                        {
                            std::unique_lock<std::mutex> lk(gateMu);
                            entered = true;
                            gateCv.notify_all();
                            gateCv.wait(lk, [&]() { return release; });
                        }
                        return makeOk(L"好友P", L"新消息", L"wxid_p", 3);
                    });
                    agg.setActiveWindowScannerFn([](const ImConfig&) -> std::vector<ActiveImWindow> {
                        return {ActiveImWindow{ImPlatform::WeChat, 0x9b02, L"微信"}};
                    });
                    ImConfig cfg;
                    cfg.enabled = true;
                    cfg.wechat = true;
                    cfg.uiaReadBody = true;
                    cfg.uiaThrottleMs = 200;
                    cfg.dedupeWindowSeconds = 60;
                    agg.configure(cfg);
                    agg.pollActiveWindows(1000);
                    for (int i = 0; i < 300 && pollCalls.load() < 1; ++i) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    }
                    std::this_thread::sleep_for(std::chrono::milliseconds(30));
                    (void)agg.pollUiaUpdates();
                    {
                        std::lock_guard<std::mutex> lk(pollMu);
                        pollResult = UiaProbeResult{};
                        pollResult.status = UiaStatus::Ok;
                        pollResult.hasVerifiedBody = true;
                        pollResult.hasSessionSnapshot = true;
                        pollResult.observedSessions = {{L"wxid_p", L"好友P", L"旧消息", 1}};
                    }
                    agg.pollActiveWindows(5000);
                    for (int i = 0; i < 300 && pollCalls.load() < 2; ++i) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    }
                    std::vector<std::wstring> pu;
                    for (int i = 0; i < 200; ++i) {
                        pu = agg.pollUiaUpdates();
                        if (!pu.empty()) break;
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    }
                    CHECK(pu.size() == 1 && agg.snapshot().conversations.size() == 1 &&
                              agg.snapshot().totalUnread == 1,
                          "merge-fallback 9r-2 poll seeds keyed card unread=1");

                    ImRawEvent flash;
                    flash.platform = ImPlatform::WeChat;
                    flash.appId = L"Weixin.exe";
                    flash.windowTitle = L"微信";
                    flash.windowHandle = 0x9b02;
                    flash.timestampMs = wallNowMs;
                    auto f1 = agg.ingest(flash);
                    CHECK(agg.requestUiaProbeAsync(f1.conversationId, 10000),
                          "merge-fallback 9r-2 gen1 queued");
                    {
                        std::unique_lock<std::mutex> lk(gateMu);
                        gateCv.wait_for(lk, std::chrono::seconds(2), [&]() { return entered; });
                    }
                    flash.timestampMs = wallNowMs + 2000;
                    auto f2 = agg.ingest(flash);
                    CHECK(agg.requestUiaProbeAsync(f2.conversationId, 10500),
                          "merge-fallback 9r-2 gen2 queued");
                    flash.timestampMs = wallNowMs + 4000;
                    auto f3 = agg.ingest(flash);
                    CHECK(!agg.requestUiaProbeAsync(f3.conversationId, 10600),
                          "merge-fallback 9r-2 gen3 throttled to honest fallback");
                    auto fallbackUpdates = agg.pollUiaUpdates();
                    auto sFallback = agg.snapshot();
                    CHECK(fallbackUpdates.size() == 1 && sFallback.conversations.size() == 2 &&
                              sFallback.totalUnread == 4,
                          "merge-fallback 9r-2 fallback notifies while keyed target and placeholder coexist");
                    {
                        std::lock_guard<std::mutex> lk(gateMu);
                        release = true;
                    }
                    gateCv.notify_all();
                    std::vector<std::wstring> drained;
                    for (int i = 0; i < 400; ++i) {
                        auto got = agg.pollUiaUpdates();
                        drained.insert(drained.end(), got.begin(), got.end());
                        auto snapNow = agg.snapshot();
                        bool anyPending = std::any_of(snapNow.conversations.begin(), snapNow.conversations.end(),
                                                      [](const ImConversation& c) { return c.pendingFlashCount > 0; });
                        if (flashCalls.load() >= 2 && !anyPending) {
                            std::this_thread::sleep_for(std::chrono::milliseconds(30));
                            auto tail = agg.pollUiaUpdates();
                            drained.insert(drained.end(), tail.begin(), tail.end());
                            break;
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    }
                    auto sFinal = agg.snapshot();
                    CHECK(flashCalls.load() == 2 && sFinal.conversations.size() == 1 &&
                              sFinal.conversations[0].id == L"wechat:wxid_p" &&
                              sFinal.conversations[0].body == L"新消息" &&
                              sFinal.conversations[0].pendingFlashCount == 0 &&
                              sFinal.conversations[0].fallbackFlashCount == 0 &&
                              sFinal.conversations[0].unreadCount == 3 && sFinal.totalUnread == 3 &&
                              sFinal.conversations[0].lastObservedUiaUnread == 3,
                          "merge-fallback 9r-2 keyed target absorbs fallback placeholder and ends as one card unread=3");
                    agg.stopWorker();
                }

                // 9r-3: 无 keyed 目标的三重叠闪烁：gen3 回退后 gen1/gen2 权威依次为 1、2，
                // 在权威追平 3 前必须保留已通知的回退未读（unread=3, lastObs=2, fallback=1）。
                {
                    std::atomic<int> calls{0};
                    std::mutex gateMu;
                    std::condition_variable gateCv;
                    bool entered = false;
                    bool release = false;
                    ImAggregator agg([&](const UiaProbeRequest&) -> UiaProbeResult {
                        const int n = ++calls;
                        {
                            std::unique_lock<std::mutex> lk(gateMu);
                            entered = true;
                            gateCv.notify_all();
                            gateCv.wait(lk, [&]() { return release; });
                        }
                        return makeOk(L"好友F", L"同文", L"wxid_f", n == 1 ? 1u : 2u);
                    });
                    ImConfig cfg;
                    cfg.enabled = true;
                    cfg.wechat = true;
                    cfg.uiaReadBody = true;
                    cfg.uiaThrottleMs = 200;
                    cfg.dedupeWindowSeconds = 60;
                    agg.configure(cfg);
                    ImRawEvent flash;
                    flash.platform = ImPlatform::WeChat;
                    flash.appId = L"Weixin.exe";
                    flash.windowTitle = L"微信";
                    flash.windowHandle = 0x9b03;
                    flash.timestampMs = wallNowMs;
                    auto f1 = agg.ingest(flash);
                    CHECK(agg.requestUiaProbeAsync(f1.conversationId, 10000),
                          "fallback-residual 9r-3 gen1 queued");
                    {
                        std::unique_lock<std::mutex> lk(gateMu);
                        gateCv.wait_for(lk, std::chrono::seconds(2), [&]() { return entered; });
                    }
                    flash.timestampMs = wallNowMs + 2000;
                    auto f2 = agg.ingest(flash);
                    CHECK(agg.requestUiaProbeAsync(f2.conversationId, 10500),
                          "fallback-residual 9r-3 gen2 queued");
                    flash.timestampMs = wallNowMs + 4000;
                    auto f3 = agg.ingest(flash);
                    CHECK(!agg.requestUiaProbeAsync(f3.conversationId, 10600),
                          "fallback-residual 9r-3 gen3 throttled to honest fallback");
                    CHECK(agg.pollUiaUpdates().size() == 1, "fallback-residual 9r-3 fallback update emitted");
                    {
                        std::lock_guard<std::mutex> lk(gateMu);
                        release = true;
                    }
                    gateCv.notify_all();
                    std::vector<std::wstring> drained;
                    for (int i = 0; i < 400; ++i) {
                        auto got = agg.pollUiaUpdates();
                        drained.insert(drained.end(), got.begin(), got.end());
                        auto snapNow = agg.snapshot();
                        if (calls.load() >= 2 && !snapNow.conversations.empty() &&
                            snapNow.conversations[0].pendingFlashCount == 0) {
                            std::this_thread::sleep_for(std::chrono::milliseconds(30));
                            auto tail = agg.pollUiaUpdates();
                            drained.insert(drained.end(), tail.begin(), tail.end());
                            break;
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    }
                    auto sFinal = agg.snapshot();
                    CHECK(calls.load() == 2 && sFinal.conversations.size() == 1 &&
                              sFinal.totalUnread == 3 && sFinal.conversations[0].unreadCount == 3 &&
                              sFinal.conversations[0].lastObservedUiaUnread == 2 &&
                              sFinal.conversations[0].pendingFlashCount == 0 &&
                              sFinal.conversations[0].fallbackFlashCount == 1,
                          "fallback-residual 9r-3 unread=1,2 results retain already-notified fallback until authority reaches 3");
                    agg.stopWorker();
                }
            }
        }
    }

    // 10. 安全微信窗口唤起（注册表 weixin:// 协议校验 + 唤起策略）与 UIA session_item_* 跳转策略
    {
        using namespace island::im::wechat4;

        // 10a. weixin:// 协议命令合法用例（系统盘受保护白名单 + D:/E: 合法自定义安装路径 + 无 TOCTOU 直接拉起命令行）
        {
            auto v1 = validateWeixinProtocolCommand(L"\"C:\\Program Files\\Tencent\\Weixin\\Weixin.exe\" \"%1\"");
            CHECK(v1.valid && v1.executablePath == L"C:\\Program Files\\Tencent\\Weixin\\Weixin.exe",
                  "valid quoted Weixin.exe under Program Files\\Tencent\\Weixin");

            auto v2 = validateWeixinProtocolCommand(L"\"C:\\Program Files\\Tencent\\Weixin\\4.0.3.22\\Weixin.exe\" \"%1\"");
            CHECK(v2.valid && v2.executablePath == L"C:\\Program Files\\Tencent\\Weixin\\4.0.3.22\\Weixin.exe",
                  "valid versioned Weixin.exe under Program Files\\Tencent\\Weixin");

            auto v3 = validateWeixinProtocolCommand(L"\"C:\\Program Files (x86)\\Tencent\\WeChat\\WeChat.exe\" \"%1\"");
            CHECK(v3.valid && v3.executablePath == L"C:\\Program Files (x86)\\Tencent\\WeChat\\WeChat.exe",
                  "valid quoted WeChat.exe under Program Files (x86)\\Tencent\\WeChat");

            auto v4 = validateWeixinProtocolCommand(L"\"C:\\Program Files (x86)\\Tencent\\WeChat\\3.9.10.27\\WeChat.exe\" \"%1\"");
            CHECK(v4.valid && v4.executablePath == L"C:\\Program Files (x86)\\Tencent\\WeChat\\3.9.10.27\\WeChat.exe",
                  "valid versioned WeChat.exe under Program Files (x86)\\Tencent\\WeChat");

            // D:/E: 合法自定义安装路径放行
            auto v5 = validateWeixinProtocolCommand(L"\"D:\\Program Files\\Tencent\\Weixin\\Weixin.exe\" \"%1\"");
            CHECK(v5.valid && v5.executablePath == L"D:\\Program Files\\Tencent\\Weixin\\Weixin.exe",
                  "valid D: Program Files custom Weixin.exe path accepted");
            auto v6 = validateWeixinProtocolCommand(L"\"D:\\Software\\Weixin\\Weixin.exe\" \"%1\"");
            CHECK(v6.valid && v6.executablePath == L"D:\\Software\\Weixin\\Weixin.exe",
                  "valid D:\\Software\\Weixin custom path accepted");
            auto v7 = validateWeixinProtocolCommand(L"\"E:\\Tencent\\WeChat\\3.9.10.27\\WeChat.exe\" \"%1\"");
            CHECK(v7.valid && v7.executablePath == L"E:\\Tencent\\WeChat\\3.9.10.27\\WeChat.exe",
                  "valid E: versioned WeChat custom path accepted");

            CHECK(isTrustedWeChatInstallPath(L"\\\\?\\C:\\Program Files\\Tencent\\Weixin\\Weixin.exe"),
                  "GetFinalPathNameByHandleW \\\\?\\C:\\... canonical path accepted");
            CHECK(isTrustedWeChatInstallPath(L"\\\\?\\D:\\Tencent\\Weixin\\Weixin.exe"),
                  "GetFinalPathNameByHandleW \\\\?\\D:\\... custom canonical path accepted");

            const std::wstring directCmd =
                buildDirectWeixinProtocolCommandLine(L"C:\\Program Files\\Tencent\\Weixin\\Weixin.exe");
            CHECK(directCmd == L"\"C:\\Program Files\\Tencent\\Weixin\\Weixin.exe\" \"weixin://\"",
                  "direct CreateProcessW command line passes weixin:// without ShellExecuteW re-resolution");
            CHECK(buildDirectWeixinProtocolCommandLine(L"D:\\Software\\Weixin\\Weixin.exe") ==
                      L"\"D:\\Software\\Weixin\\Weixin.exe\" \"weixin://\"",
                  "direct command line builder accepts legitimate D: custom Weixin path");
            CHECK(buildDirectWeixinProtocolCommandLine(L"C:\\Lab\\Tencent\\Weixin\\weixin.exe").empty(),
                  "direct command line builder rejects untrusted system-drive path");
        }

        // 10b. weixin:// 协议命令对抗/劫持负向用例（尾点别名 Users. / 可写目录 / 非微信腾讯产品 / EKU / 生产证书 pin）
        {
            const wchar_t* badCommands[] = {
                L"",
                L"   ",
                L"\"C:\\Windows\\System32\\cmd.exe\" /c calc.exe",
                L"\"C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe\" -enc AAAA",
                L"\"C:\\Program Files\\Tencent\\Weixin\\Weixin.exe\" \"%1\" & calc.exe",
                L"\"C:\\Program Files\\Tencent\\Weixin\\Weixin.exe\" | whoami",
                L"\"C:\\Program Files\\Tencent\\..\\Weixin\\Weixin.exe\" \"%1\"",
                L"Weixin.exe \"%1\"",
                L"\"C:\\Program Files\\Tencent\\Weixin\\Weixin.exe",
                L"\"C:\\Program Files\\Tencent\\Weixin\\Weixin.exe\"\n\"%1\"",
                L"\"C:\\Temp\\weixin.exe\" \"%1\"",
                L"\"C:\\Evil\\weixin.exe\" \"%1\"",
                L"\"C:\\Lab\\Tencent\\Weixin\\weixin.exe\" \"%1\"",
                L"\"C:\\Tencent\\Weixin\\weixin.exe\" \"%1\"",
                L"\"C:\\Users\\Public\\Downloads\\Weixin.exe\" \"%1\"",
                L"\"C:\\Users\\Alice\\AppData\\Local\\Tencent\\Weixin\\weixin.exe\" \"%1\"",
                L"\"C:\\Users.\\Alice\\AppData\\Local\\Tencent\\Weixin\\weixin.exe\" \"%1\"",
                L"\"C:\\Program Files.\\Tencent\\Weixin\\Weixin.exe\" \"%1\"",
                L"\"C:\\PROGRA~1\\Tencent\\Weixin\\Weixin.exe\" \"%1\"",
                L"\"C:\\Program Files\\Tencent\\QQ\\weixin.exe\" \"%1\"",
                L"\"C:\\Program Files\\Tencent\\WeMeet\\weixin.exe\" \"%1\"",
                L"\"C:\\ProgramData\\Tencent\\Weixin\\Weixin.exe\" \"%1\"",
                L"\"C:\\Windows\\Weixin\\Weixin.exe\" \"%1\"",
                L"\"C:\\Program Files\\Tencent\\Weixin\\Weixin.exe:stream\" \"%1\"",
                L"\"D:\\Temp\\Weixin\\weixin.exe\" \"%1\"",
                L"\"D:\\Users\\Alice\\Weixin\\weixin.exe\" \"%1\"",
                L"\"D:\\Downloads\\Weixin\\weixin.exe\" \"%1\"",
                L"\"D:\\Work\\Weixin\\Weixin.exe\" \"%1\"",
                L"\"D:\\Games\\wechat\\WeChat.exe\" \"%1\"",
                L"\"D:\\Evil\\weixin.exe\" \"%1\"",
                L"\"D:\\Program Files\\Tencent\\QQ\\weixin.exe\" \"%1\"",
                L"\"D:\\Weixin\\Weixin.exe:stream\" \"%1\"",
                L"\"\\\\?\\UNC\\evil\\share\\Tencent\\Weixin\\Weixin.exe\" \"%1\"",
            };
            for (const wchar_t* cmd : badCommands) {
                auto v = validateWeixinProtocolCommand(cmd);
                CHECK(!v.valid && !v.reason.empty(), "malicious, writable-dir, trailing-dot, or non-WeChat path rejected");
            }
            std::wstring overlong(1200, L'A');
            CHECK(!validateWeixinProtocolCommand(overlong).valid, "overlong weixin:// command rejected");

            // Authenticode 签名实体 + EKU + SHA-256 指纹 + PE VersionInfo 综合策略对抗测试
            CHECK(isTrustedTencentSignerName(L"Tencent Technology (Shenzhen) Company Limited", L""),
                  "official Tencent English CN accepted");
            CHECK(isTrustedTencentSignerName(L"Tencent Technology(Shenzhen) Company Limited", L""),
                  "official Tencent English CN without space accepted");
            CHECK(isTrustedTencentSignerName(L"", L"Shenzhen Tencent Computer Systems Company Limited"),
                  "official Tencent Systems Org accepted");
            CHECK(isTrustedTencentSignerName(L"深圳市腾讯计算机系统有限公司", L""),
                  "official Tencent Chinese CN accepted");
            CHECK(isTrustedTencentSignerName(L"腾讯科技（深圳）有限公司", L""),
                  "official Tencent fullwidth Chinese CN accepted");

            CHECK(!isTrustedTencentSignerName(L"Git for Windows", L"Git for Windows"),
                  "renamed Git executable signer rejected");
            CHECK(!isTrustedTencentSignerName(L"Johannes Schindelin", L"Git for Windows"),
                  "third-party signed binary rejected");
            CHECK(!isTrustedTencentSignerName(L"Microsoft Corporation", L"Microsoft Corporation"),
                  "Microsoft signer rejected for WeChat executable");
            CHECK(!isTrustedTencentSignerName(L"Evil Tencent Spoof Corp", L""),
                  "substring spoofed Tencent signer rejected");
            CHECK(!isTrustedTencentSignerName(L"Tencent", L""),
                  "bare ambiguous Tencent string rejected");
            CHECK(!isTrustedTencentSignerName(L"", L""),
                  "empty signer rejected");

            const std::wstring validThumb = L"A1B2C3D4E5F60718293A4B5C6D7E8F90A1B2C3D4E5F60718293A4B5C6D7E8F90";
            const std::wstring wrongThumb = L"FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF";
            // 内置真实 DigiCert Trusted Root G4 指纹（对应腾讯官方微信 4.x 代码签名信任链）
            const std::wstring digiCertG4Root = L"552f7bdcf1a7af9e6ce672017f4f12abf77240c78e761ac203d1d9d20ac89988";
            const std::wstring rogueCaRoot = L"1111111111111111111111111111111111111111111111111111111111111111";

            // 生产冷启动默认策略必须启用 pin 且内置非空可信指纹名单（fail-closed）
            const auto defaultPolicy = getProductionWeChatCertPinPolicy();
            CHECK(defaultPolicy.requirePin && !defaultPolicy.pinnedSha256Thumbprints.empty(),
                  "production cert pin policy is enabled by default with built-in pins (fail-closed)");

            // 真实官方安装包样本：OriginalFilename 为空、ProductName=Weixin、CompanyName=Tencent
            WeChatSignerPolicyInput genuineWeixin4;
            genuineWeixin4.subjectName = L"Tencent Technology (Shenzhen) Company Limited";
            genuineWeixin4.organizationName = L"Tencent Technology (Shenzhen) Company Limited";
            genuineWeixin4.sha256Thumbprint = validThumb;
            genuineWeixin4.hasCodeSigningEku = true;
            genuineWeixin4.versionInfo = {L"", L"Weixin", L"Tencent", L"", L"Weixin"};
            CHECK(isTrustedWeChatVersionInfo(genuineWeixin4.versionInfo),
                  "genuine official Weixin.exe with empty OriginalFilename, ProductName=Weixin, CompanyName=Tencent accepted");

            // 冷启动默认 fail-closed：未命中内置证书链 pin 的任意合法格式 leaf/thumb 必须被拒绝
            CHECK(!isTrustedWeChatSignerPolicy(genuineWeixin4),
                  "default fail-closed production policy rejects arbitrary synthetic leaf thumbprint without pinned chain");

            // 未知/自签/企业私签 CA 链变体 -> 默认策略拒绝
            WeChatSignerPolicyInput rogueChain = genuineWeixin4;
            rogueChain.chainSha256Thumbprints = {validThumb, rogueCaRoot};
            CHECK(!isTrustedWeChatSignerPolicy(rogueChain),
                  "default production policy rejects untrusted/rogue CA chain variant");

            // 命中内置真实 DigiCert Trusted Root G4 链指纹 -> 默认冷启动策略放行
            genuineWeixin4.chainSha256Thumbprints = {validThumb, digiCertG4Root};
            CHECK(isTrustedWeChatSignerPolicy(genuineWeixin4),
                  "genuine official Weixin.exe with pinned DigiCert Trusted Root G4 chain passes default production policy");

            // 运行中微信进程绑定模式（matchLeafOnly=true）：即使根 CA 相同，不同叶子指纹也必须拒绝
            WeChatCertPinPolicy leafBoundPolicy;
            leafBoundPolicy.pinnedSha256Thumbprints = {wrongThumb};
            leafBoundPolicy.requirePin = true;
            leafBoundPolicy.matchLeafOnly = true;
            CHECK(!isTrustedWeChatSignerPolicy(genuineWeixin4, leafBoundPolicy),
                  "leaf-bound pin policy rejects different leaf even when root CA is pinned");

            // 生产受控证书指纹 pin 名单接线与 fail-closed 验证
            configureWeChatCertPinPolicy(WeChatCertPinPolicy{{validThumb}, true, true});
            CHECK(isTrustedWeChatSignerPolicy(genuineWeixin4, getProductionWeChatCertPinPolicy()),
                  "production cert pin policy accepts matching genuine Weixin thumbprint");
            configureWeChatCertPinPolicy(WeChatCertPinPolicy{{wrongThumb}, true, true});
            CHECK(!isTrustedWeChatSignerPolicy(genuineWeixin4, getProductionWeChatCertPinPolicy()),
                  "production cert pin policy rejects mismatched thumbprint");
            configureWeChatCertPinPolicy(WeChatCertPinPolicy{{}, true, true});
            CHECK(!isTrustedWeChatSignerPolicy(genuineWeixin4, getProductionWeChatCertPinPolicy()),
                  "production cert pin policy fails closed when requirePin=true and pin list is empty");
            resetWeChatCertPinPolicy();
            CHECK(getProductionWeChatCertPinPolicy().requirePin &&
                      !getProductionWeChatCertPinPolicy().pinnedSha256Thumbprints.empty(),
                  "resetWeChatCertPinPolicy restores default fail-closed built-in pin policy");

            // 腾讯签名的 QQ.exe / WeMeetApp.exe 改名为 weixin.exe -> PE VersionInfo 拦截（即使命中 pin 也拒绝）
            WeChatSignerPolicyInput renamedQQ = genuineWeixin4;
            renamedQQ.versionInfo = {L"QQ.exe", L"QQ", L"Tencent", L"QQ", L"Tencent QQ"};
            CHECK(!isTrustedWeChatSignerPolicy(renamedQQ, {validThumb}),
                  "renamed Tencent-signed QQ.exe rejected by VersionInfo even with matching pin");
            CHECK(!isTrustedWeChatSignerPolicy(renamedQQ),
                  "renamed Tencent-signed QQ.exe rejected under default production pin policy");

            WeChatSignerPolicyInput renamedWeMeet = genuineWeixin4;
            renamedWeMeet.versionInfo = {L"", L"WeMeet", L"Tencent", L"", L"腾讯会议"};
            CHECK(!isTrustedWeChatSignerPolicy(renamedWeMeet, {validThumb}),
                  "renamed Tencent-signed WeMeet with empty OriginalFilename rejected by ProductName/FileDescription");
            CHECK(!isTrustedWeChatSignerPolicy(renamedWeMeet),
                  "renamed Tencent-signed WeMeet rejected under default production pin policy");

            // 缺少 Code Signing EKU 或非法/全零指纹 -> 拦截
            WeChatSignerPolicyInput noEku = genuineWeixin4;
            noEku.hasCodeSigningEku = false;
            CHECK(!isTrustedWeChatSignerPolicy(noEku), "certificate without Code Signing EKU rejected");

            WeChatSignerPolicyInput zeroThumb = genuineWeixin4;
            zeroThumb.sha256Thumbprint = std::wstring(64, L'0');
            CHECK(!isTrustedWeChatSignerPolicy(zeroThumb), "all-zero SHA-256 thumbprint rejected");

            // 目录/文件受保护性策略（属主 + DACL + 重解析点）
            CHECK(isProtectedInstallDirectorySecurity({false, true, true, false}),
                  "protected directory (privileged owner, explicit DACL, no user write, no reparse point) accepted");
            CHECK(!isProtectedInstallDirectorySecurity({true, true, true, false}),
                  "directory with reparse point (junction/symlink) rejected");
            CHECK(!isProtectedInstallDirectorySecurity({false, false, true, false}),
                  "directory owned by non-privileged user rejected");
            CHECK(!isProtectedInstallDirectorySecurity({false, true, false, false}),
                  "directory with NULL DACL rejected");
            CHECK(!isProtectedInstallDirectorySecurity({false, true, true, true}),
                  "user-writable directory (DLL sideload risk) rejected");
        }

        // 10c. 微信主窗口安全唤起策略
        {
            CHECK(planWeChatWindowActivation({true, true, false, false, false}) ==
                      WeChatActivationAction::ForegroundOnly,
                  "visible non-minimized window -> ForegroundOnly");
            CHECK(planWeChatWindowActivation({true, true, true, false, false}) ==
                      WeChatActivationAction::RestoreAndForeground,
                  "visible minimized window -> RestoreAndForeground");
            CHECK(planWeChatWindowActivation({true, false, false, false, true}) ==
                      WeChatActivationAction::InvokeWeixinProtocol,
                  "hidden Qt window + valid protocol -> InvokeWeixinProtocol (never ShowWindow)");
            CHECK(planWeChatWindowActivation({true, false, false, false, false}) ==
                      WeChatActivationAction::CannotActivate,
                  "hidden Qt window + invalid/missing protocol -> CannotActivate (never spawn Weixin.exe)");
            CHECK(planWeChatWindowActivation({false, false, false, false, true}) ==
                      WeChatActivationAction::InvokeWeixinProtocol,
                  "no visible window + valid protocol -> InvokeWeixinProtocol");
            CHECK(planWeChatWindowActivation({true, true, false, true, true}) ==
                      WeChatActivationAction::CannotActivate,
                  "hung window -> CannotActivate");
        }

        // 10d. UIA session_item_* 跳转与已选中行不重复切换判定
        {
            CHECK(planSessionRowJump({false, false, true, true, true}) == SessionJumpAction::NotFound,
                  "missing session row -> NotFound");
            CHECK(planSessionRowJump({true, true, true, true, true}) == SessionJumpAction::ScrollOnlyAlreadySelected,
                  "already selected session row -> ScrollOnlyAlreadySelected (avoid re-click)");
            CHECK(planSessionRowJump({true, false, true, true, true}) == SessionJumpAction::ScrollAndSelect,
                  "unselected row with SelectionItem -> ScrollAndSelect");
            CHECK(planSessionRowJump({true, false, true, false, true}) == SessionJumpAction::ScrollAndInvoke,
                  "unselected row with Invoke fallback -> ScrollAndInvoke");
            CHECK(planSessionRowJump({true, false, true, false, false}) == SessionJumpAction::NoSupportedPattern,
                  "unselected row with no pattern -> NoSupportedPattern");
        }
    }

    // =========================================================================
    // 11. 通知通道分流、任务栏闪烁主窗口过滤与切回自动清除未读
    // =========================================================================
    {
        CHECK(platformUsesTaskbarFlash(ImPlatform::WeChat), "WeChat uses taskbar flash");
        CHECK(platformUsesTaskbarFlash(ImPlatform::DingTalk), "DingTalk uses taskbar flash");
        CHECK(platformUsesTaskbarFlash(ImPlatform::Feishu), "Feishu uses taskbar flash");
        CHECK(platformUsesTaskbarFlash(ImPlatform::WeCom), "WeCom uses taskbar flash");
        CHECK(!platformUsesTaskbarFlash(ImPlatform::QQ), "QQ must NOT use taskbar flash (system toast only)");
        CHECK(!platformUsesTaskbarFlash(ImPlatform::Telegram), "Telegram must NOT use taskbar flash");
        CHECK(!platformUsesTaskbarFlash(ImPlatform::Discord), "Discord must NOT use taskbar flash");
        CHECK(!platformUsesTaskbarFlash(ImPlatform::Unknown), "Unknown must NOT use taskbar flash");

        constexpr uint32_t kFrame = 0x00C00000u | 0x00080000u | 0x00040000u | 0x00020000u;
        constexpr uint32_t kPopup = 0x80000000u;
        constexpr uint32_t kChild = 0x40000000u;
        constexpr uint32_t kTool = 0x00000080u;
        constexpr uint32_t kNoAct = 0x08000000u;

        CHECK(isFlashMainFrameWindow(ImPlatform::WeCom, L"WeWorkWindow", kPopup, 0, false), "WeCom main window accepted");
        CHECK(isFlashMainFrameWindow(ImPlatform::Feishu, L"Chrome_WidgetWin_1", kFrame, 0, false), "Feishu main window accepted");
        CHECK(isFlashMainFrameWindow(ImPlatform::DingTalk, L"StandardFrame_DingTalk", kFrame, 0, false), "DingTalk StandardFrame accepted");
        CHECK(isFlashMainFrameWindow(ImPlatform::DingTalk, L"Qt51511QWindowIcon", kFrame, 0, false), "DingTalk Qt main window accepted");
        CHECK(isFlashMainFrameWindow(ImPlatform::WeChat, L"WeChatMainWndForPC", kFrame, 0, false), "WeChat 3.x main window accepted");
        CHECK(isFlashMainFrameWindow(ImPlatform::WeChat, L"Qt51514QWindowIcon", kFrame, 0, false), "WeChat 4.x main window accepted");

        CHECK(!isFlashMainFrameWindow(ImPlatform::Feishu, L"Chrome_WidgetWin_1", kPopup, 0, false), "Feishu unframed popup rejected");
        CHECK(!isFlashMainFrameWindow(ImPlatform::DingTalk, L"StandardFrame_DingTalk", kFrame, kTool, false), "ToolWindow rejected");
        CHECK(!isFlashMainFrameWindow(ImPlatform::DingTalk, L"StandardFrame_DingTalk", kFrame, kNoAct, false), "NoActivate window rejected");
        CHECK(!isFlashMainFrameWindow(ImPlatform::DingTalk, L"StandardFrame_DingTalk", kFrame | kChild, 0, false), "Child window rejected");
        CHECK(!isFlashMainFrameWindow(ImPlatform::WeChat, L"Qt51514QWindowIcon", kFrame, 0, true), "Owned floating window rejected");
        CHECK(!isFlashMainFrameWindow(ImPlatform::QQ, L"Chrome_WidgetWin_1", kFrame, 0, false), "QQ never accepted for flash");

        ImAggregator agg([](const UiaProbeRequest&) { return UiaProbeResult{}; },
                         [](uintptr_t, std::wstring_view, ImPlatform) { return FocusResult{}; });
        ImConfig cfg;
        cfg.enabled = true;
        cfg.feishu = true;
        cfg.dingtalk = true;
        cfg.uiaReadBody = false;
        agg.configure(cfg);

        ImRawEvent evFeishu;
        evFeishu.platform = ImPlatform::Feishu;
        evFeishu.appId = L"Feishu";
        evFeishu.appName = L"飞书";
        evFeishu.timestampMs = 10000;
        CHECK(agg.ingest(evFeishu).accepted, "Feishu flash ingested");

        ImRawEvent evDing;
        evDing.platform = ImPlatform::DingTalk;
        evDing.appId = L"DingTalk";
        evDing.appName = L"钉钉";
        evDing.timestampMs = 10000;
        CHECK(agg.ingest(evDing).accepted, "DingTalk flash ingested");

        CHECK(agg.markPlatformRead(ImPlatform::Feishu) == 1, "markPlatformRead clears Feishu unread");
        auto snap = agg.snapshot();
        for (const auto& c : snap.conversations) {
            if (c.platform == ImPlatform::Feishu) CHECK(c.unreadCount == 0, "Feishu unread cleared to 0");
            if (c.platform == ImPlatform::DingTalk) CHECK(c.unreadCount == 1, "DingTalk unread remains 1");
        }
    }

    // 11. 零功耗闲置与锁屏/全屏门控：默认 wechat=false 或禁用态零桌面扫描；锁屏/全屏暂停扫描与 UIA 入队，解除后立即恢复
    {
        std::atomic<int> scanCalls{0};
        std::atomic<int> probeCalls{0};
        ImAggregator agg(
            [&](const UiaProbeRequest&) -> UiaProbeResult {
                probeCalls.fetch_add(1);
                UiaProbeResult r;
                r.status = UiaStatus::Empty;
                return r;
            },
            [](uintptr_t, std::wstring_view, ImPlatform) { return FocusResult{}; });
        agg.setActiveWindowScannerFn([&](const ImConfig&) -> std::vector<ActiveImWindow> {
            scanCalls.fetch_add(1);
            return {ActiveImWindow{ImPlatform::WeChat, 0x9001, L"微信"}};
        });

        // 11a. 默认配置（enabled=true, uiaReadBody=true, wechat=false）必须零扫描
        ImConfig defaultCfg;
        CHECK(!defaultCfg.needsActiveWindowPolling(), "default ImConfig with wechat=false must not need active polling");
        agg.configure(defaultCfg);
        agg.pollActiveWindows(10000);
        agg.pollActiveWindows(15000);
        agg.pollActiveWindows(20000);
        CHECK(scanCalls.load() == 0, "zero desktop scans when wechat is disabled by default");

        // 11b. 总开关关闭或 UIA 关闭时，即便 wechat=true 亦必须零扫描
        ImConfig disabledMaster = defaultCfg;
        disabledMaster.enabled = false;
        disabledMaster.wechat = true;
        CHECK(!disabledMaster.needsActiveWindowPolling(), "enabled=false disables active polling");
        agg.configure(disabledMaster);
        agg.pollActiveWindows(25000);
        CHECK(scanCalls.load() == 0, "zero desktop scans when enabled=false");

        ImConfig disabledUia = defaultCfg;
        disabledUia.enabled = true;
        disabledUia.uiaReadBody = false;
        disabledUia.wechat = true;
        CHECK(!disabledUia.needsActiveWindowPolling(), "uiaReadBody=false disables active polling");
        agg.configure(disabledUia);
        agg.pollActiveWindows(30000);
        CHECK(scanCalls.load() == 0, "zero desktop scans when uiaReadBody=false");

        // 11c. 启用微信 + UIA 后，锁屏与全屏状态下门控暂停扫描与异步 UIA 探测
        ImConfig activeCfg = defaultCfg;
        activeCfg.enabled = true;
        activeCfg.uiaReadBody = true;
        activeCfg.wechat = true;
        CHECK(activeCfg.needsActiveWindowPolling(), "enabled+uia+wechat requires active polling");
        agg.configure(activeCfg);

        ImRawEvent wxFlash;
        wxFlash.platform = ImPlatform::WeChat;
        wxFlash.appId = L"Weixin.exe";
        wxFlash.windowTitle = L"微信";
        wxFlash.windowHandle = 0x9001;
        wxFlash.timestampMs = 1766220000000LL;
        auto ing = agg.ingest(wxFlash);
        CHECK(ing.accepted && ing.shouldProbeUia, "WeChat flash ingested");

        agg.setDisplaySuppressed(true, false);
        CHECK(agg.isDisplaySuppressed(), "locked state sets display suppressed");
        agg.pollActiveWindows(35000);
        CHECK(scanCalls.load() == 0, "locked state gates out active window scan");
        CHECK(!agg.requestUiaProbeAsync(ing.conversationId, 35000), "locked state gates out async UIA probe");

        agg.setDisplaySuppressed(false, true);
        CHECK(agg.isDisplaySuppressed(), "fullscreen state sets display suppressed");
        agg.pollActiveWindows(40000);
        CHECK(scanCalls.load() == 0, "fullscreen state gates out active window scan");
        CHECK(!agg.requestUiaProbeAsync(ing.conversationId, 40000), "fullscreen state gates out async UIA probe");
        CHECK(probeCalls.load() == 0, "zero UIA probes executed while locked or fullscreen");

        // 11d. 解除锁屏/全屏后立即恢复扫描
        agg.setDisplaySuppressed(false, false);
        CHECK(!agg.isDisplaySuppressed(), "suppression cleared");
        agg.pollActiveWindows(40500);
        CHECK(scanCalls.load() == 1, "active window scan resumes immediately once suppression clears");
        agg.stopWorker();
    }

    // 12. AccessibilityGate 生产等待控制器（GateWaitController）：可取消快速唤醒与无锁休眠
    {
        wechat4::GateWaitController ctrl;
        std::mutex externalStateMu;
        std::atomic<bool> enteredWait{false};
        std::atomic<bool> waitResult{true};
        const uint64_t epoch = ctrl.beginWait();

        const auto t0 = std::chrono::steady_clock::now();
        std::thread waiter([&]() {
            waitResult.store(ctrl.waitUntil(
                epoch,
                std::chrono::milliseconds(10000),
                std::chrono::milliseconds(120),
                [&]() {
                    enteredWait.store(true);
                    return false;
                }));
        });

        while (!enteredWait.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));

        // 确认等待期间可无阻塞获取外部状态锁并立刻触发取消唤醒
        {
            std::unique_lock<std::mutex> lk(externalStateMu, std::try_to_lock);
            CHECK(lk.owns_lock(), "external state mutex is not held during GateWaitController sleep");
        }
        ctrl.cancel();
        waiter.join();
        const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                   std::chrono::steady_clock::now() - t0)
                                   .count();
        CHECK(!waitResult.load(), "GateWaitController::waitUntil returns false when cancelled");
        CHECK(elapsedMs < 800, "GateWaitController wakes promptly on cancel instead of blocking up to 10s");

        // 正常轮询成功路径：第 2 次回调返回 true -> waitUntil 返回 true
        const uint64_t epoch2 = ctrl.beginWait();
        int polls = 0;
        const bool ok = ctrl.waitUntil(
            epoch2,
            std::chrono::milliseconds(1000),
            std::chrono::milliseconds(15),
            [&]() { return ++polls >= 2; });
        CHECK(ok && polls == 2, "GateWaitController succeeds cleanly when pollFn becomes true");

        // 竞态边界：pollFn 执行期间被取消 -> 必须返回 false
        const uint64_t epoch3 = ctrl.beginWait();
        const bool raceRes = ctrl.waitUntil(
            epoch3,
            std::chrono::milliseconds(1000),
            std::chrono::milliseconds(15),
            [&]() {
                ctrl.cancel();
                return true;
            });
        CHECK(!raceRes, "GateWaitController respects cancellation racing with pollFn returning true");
    }

    // 13. 周期持久化检查点不拆毁 IM Worker 且不丢待处理探测任务，仅显式 stopWorker 才回收
    {
        std::mutex gateMu;
        std::condition_variable gateCv;
        bool releaseFirst = false;
        std::atomic<bool> firstStarted{false};
        std::atomic<int> completedProbes{0};

        ImAggregator agg(
            [&](const UiaProbeRequest& req) -> UiaProbeResult {
                if (req.windowHandle == 0xA101) {
                    firstStarted.store(true);
                    std::unique_lock<std::mutex> lk(gateMu);
                    gateCv.wait_for(lk, std::chrono::seconds(3), [&]() { return releaseFirst; });
                }
                completedProbes.fetch_add(1);
                UiaProbeResult r;
                r.status = UiaStatus::Ok;
                r.hasVerifiedBody = true;
                r.sender = (req.windowHandle == 0xA101) ? L"好友一" : L"好友二";
                r.body = (req.windowHandle == 0xA101) ? L"第一条正文" : L"第二条正文";
                return r;
            },
            [](uintptr_t, std::wstring_view, ImPlatform) { return FocusResult{}; });

        ImConfig cfg;
        cfg.enabled = true;
        cfg.uiaReadBody = true;
        cfg.feishu = true;
        cfg.dingtalk = true;
        cfg.uiaThrottleMs = 200;
        agg.configure(cfg);

        ImRawEvent ev1;
        ev1.platform = ImPlatform::Feishu;
        ev1.appId = L"Feishu.exe";
        ev1.sender = L"好友一";
        ev1.windowHandle = 0xA101;
        ev1.timestampMs = 1766230001000LL;
        auto i1 = agg.ingest(ev1);

        ImRawEvent ev2;
        ev2.platform = ImPlatform::DingTalk;
        ev2.appId = L"DingTalk.exe";
        ev2.sender = L"好友二";
        ev2.windowHandle = 0xA102;
        ev2.timestampMs = 1766230002000LL;
        auto i2 = agg.ingest(ev2);

        CHECK(agg.requestUiaProbeAsync(i1.conversationId, 1000), "enqueue probe 1");
        for (int i = 0; i < 100 && !firstStarted.load(); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(firstStarted.load(), "worker picked up probe 1");
        CHECK(agg.requestUiaProbeAsync(i2.conversationId, 1000), "enqueue probe 2 while probe 1 in flight");
        CHECK(agg.isWorkerRunning(), "worker running before periodic checkpoint");
        CHECK(agg.pendingProbeCount() == 1, "probe 2 remains queued in worker");

        // 模拟周期持久化检查点（隔离临时路径写盘，不调用 stopWorker）
        const auto tmpDir = std::filesystem::temp_directory_path() / "dotisle_im_flush_worker_test";
        std::error_code ec;
        std::filesystem::remove_all(tmpDir, ec);
        std::filesystem::create_directories(tmpDir, ec);
        const auto checkpointSettings = tmpDir / "settings.json";
        CHECK(saveImConfigToSettingsFile(checkpointSettings, cfg), "periodic settings checkpoint save succeeds");
        CHECK(agg.isWorkerRunning(), "worker remains alive across periodic persistence");
        CHECK(agg.pendingProbeCount() == 1, "queued probe 2 is not dropped across periodic persistence");

        // 释放阻塞探测，验证两条在途与排队任务全部完成
        {
            std::lock_guard<std::mutex> lk(gateMu);
            releaseFirst = true;
        }
        gateCv.notify_all();
        for (int i = 0; i < 100 && completedProbes.load() < 2; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        CHECK(completedProbes.load() == 2, "both in-flight and queued probes complete cleanly");
        (void)agg.pollUiaUpdates();
        auto c1 = agg.findConversation(i1.conversationId);
        auto c2 = agg.findConversation(i2.conversationId);
        CHECK(c1.has_value() && c1->body == L"第一条正文", "probe 1 result applied");
        CHECK(c2.has_value() && c2->body == L"第二条正文", "probe 2 result applied without loss");

        // 显式 shutdown / stopWorker 后回收线程
        agg.stopWorker();
        CHECK(!agg.isWorkerRunning() && agg.pendingProbeCount() == 0, "stopWorker cleanly shuts down worker");
        std::filesystem::remove_all(tmpDir, ec);
    }

    // 14. 扁平与嵌套 IM 开关双向同步与重启后不回退（使用隔离临时目录）
    {
        const auto tmpDir = std::filesystem::temp_directory_path() / "dotisle_im_flat_sync_test";
        std::error_code ec;
        std::filesystem::remove_all(tmpDir, ec);
        std::filesystem::create_directories(tmpDir, ec);
        const auto settingsPath = tmpDir / "settings.json";

        ImConfig initial;
        CHECK(initial.enabled && initial.uiaReadBody && !initial.wechat &&
                  initial.feishu && initial.dingtalk && initial.wecom &&
                  initial.uiaThrottleMs == 1200 && initial.maxConversations == 24,
              "C++ ImConfig canonical defaults verified");
        CHECK(saveImConfigToSettingsFile(settingsPath, initial), "save initial settings");

        ImConfig afterFeishu;
        CHECK(applyFlatImToggleToSettingsFile(settingsPath, L"FeishuMessageHintsEnabled", false, &afterFeishu) &&
                  !afterFeishu.feishu,
              "flat Feishu toggle syncs nested ImAggregator.feishu=false");
        ImConfig afterDing;
        CHECK(applyFlatImToggleToSettingsFile(settingsPath, L"DingTalkMessageHintsEnabled", false, &afterDing) &&
                  !afterDing.dingtalk,
              "flat DingTalk toggle syncs nested ImAggregator.dingtalk=false");
        ImConfig afterWeCom;
        CHECK(applyFlatImToggleToSettingsFile(settingsPath, L"WeComMessageHintsEnabled", false, &afterWeCom) &&
                  !afterWeCom.wecom,
              "flat WeCom toggle syncs nested ImAggregator.wecom=false");
        ImConfig afterWeChat;
        CHECK(applyFlatImToggleToSettingsFile(settingsPath, L"WeChatMessageHintsEnabled", true, &afterWeChat) &&
                  afterWeChat.wechat,
              "flat WeChat toggle syncs nested ImAggregator.wechat=true");

        // 模拟重启重新加载 settings.json：所有扁平切换必须保留，不得回退
        auto reloaded = loadImConfigFromSettingsFile(settingsPath);
        CHECK(reloaded.ok && !reloaded.corrupted, "reloaded settings valid");
        CHECK(!reloaded.config.feishu && !reloaded.config.dingtalk && !reloaded.config.wecom &&
                  reloaded.config.wechat && reloaded.config.enabled && reloaded.config.uiaReadBody &&
                  reloaded.config.uiaThrottleMs == 1200 && reloaded.config.maxConversations == 24,
              "reloaded settings preserve flat-to-nested IM toggles without reverting on restart");

        // 负向验证：未知扁平键拒绝；损坏 JSON 拒绝覆盖并逐字节保留
        CHECK(!applyFlatImToggleToSettingsFile(settingsPath, L"UnknownToggleKey", false),
              "unknown flat toggle key rejected");
        const auto corruptPath = tmpDir / "corrupt_settings.json";
        const std::string corruptPayload = "{\"ImAggregator\": BROKEN_JSON";
        {
            std::ofstream ofs(corruptPath, std::ios::binary | std::ios::trunc);
            ofs << corruptPayload;
        }
        CHECK(!applyFlatImToggleToSettingsFile(corruptPath, L"FeishuMessageHintsEnabled", false),
              "corrupted settings.json rejects flat toggle write");
        CHECK(readAllBytes(corruptPath) == corruptPayload,
              "corrupted settings.json preserved byte-for-byte");

        std::filesystem::remove_all(tmpDir, ec);
    }

    // UiaWorker 并发 stop() + 析构竞态屏障、停机期 enqueue 拒绝与停机后安全重启
    {
        for (int round = 0; round < 4; ++round) {
            std::mutex barrierMu;
            std::condition_variable barrierCv;
            bool inProbe = false;
            bool releaseProbe = false;
            std::atomic<bool> probeFinished{false};
            std::atomic<int> returnedEarly{0};

            auto worker = std::make_unique<UiaWorker>([&](const UiaProbeRequest&) -> UiaProbeResult {
                {
                    std::lock_guard<std::mutex> lk(barrierMu);
                    inProbe = true;
                }
                barrierCv.notify_all();
                {
                    std::unique_lock<std::mutex> lk(barrierMu);
                    barrierCv.wait(lk, [&]() { return releaseProbe; });
                }
                probeFinished.store(true, std::memory_order_release);
                UiaProbeResult r;
                r.status = UiaStatus::Ok;
                r.hasVerifiedBody = true;
                r.body = L"verified";
                return r;
            });

            worker->start();
            CHECK(worker->isRunning(), "UiaWorker must be running after start()");

            UiaProbeRequest req;
            req.conversationId = L"conv-race-1";
            req.generation = 1;
            CHECK(worker->enqueue(req, 1000, 0), "UiaWorker enqueue must succeed before stop");

            {
                std::unique_lock<std::mutex> lk(barrierMu);
                barrierCv.wait(lk, [&]() { return inProbe; });
            }

            std::thread s1([&]() {
                worker->stop();
                if (!probeFinished.load(std::memory_order_acquire)) {
                    returnedEarly.fetch_add(1, std::memory_order_release);
                }
            });
            std::thread s2([&]() {
                worker->stop();
                if (!probeFinished.load(std::memory_order_acquire)) {
                    returnedEarly.fetch_add(1, std::memory_order_release);
                }
            });

            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            // 停机期间 enqueue 必须被拒绝
            UiaStatus rejStatus = UiaStatus::Ok;
            UiaProbeRequest reqDuringStop;
            reqDuringStop.conversationId = L"conv-during-stop";
            reqDuringStop.generation = 2;
            const bool enqDuringStop = worker->enqueue(reqDuringStop, 2000, 0, &rejStatus);
            CHECK(!enqDuringStop && rejStatus == UiaStatus::Unavailable,
                  "UiaWorker enqueue during Stopping must be rejected");

            {
                std::lock_guard<std::mutex> lk(barrierMu);
                releaseProbe = true;
            }
            barrierCv.notify_all();

            s1.join();
            s2.join();
            CHECK(returnedEarly.load(std::memory_order_acquire) == 0,
                  "all concurrent UiaWorker::stop() callers must block until probe join completes");
            CHECK(!worker->isRunning(), "UiaWorker must be idle after stop()");

            // 停机后允许再次安全 start() 并优雅析构
            worker->start();
            CHECK(worker->isRunning(), "UiaWorker can safely restart after stop()");
            worker.reset();
        }
    }

    if (g_failures > 0) {
        std::fprintf(stderr, "im_aggregator_test FAILED with %d failure(s).\n", g_failures);
        return 1;
    }
    std::printf("im_aggregator_test PASSED (all assertions passed).\n");
    return 0;
}
