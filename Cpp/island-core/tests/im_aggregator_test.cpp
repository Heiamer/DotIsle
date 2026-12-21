// DotIsle IM 消息聚合引擎与 Windows UIA 正文读取单元测试
#include "im_aggregator.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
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

    if (g_failures > 0) {
        std::fprintf(stderr, "im_aggregator_test FAILED with %d failure(s).\n", g_failures);
        return 1;
    }
    std::printf("im_aggregator_test PASSED (all assertions passed).\n");
    return 0;
}
