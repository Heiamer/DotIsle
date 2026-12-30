#include "renderer.h"
#include "activity.h"
#include "music.h"
#include <objbase.h>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>

using namespace island;

namespace {

void expect(bool cond, const char* msg) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        throw std::runtime_error(msg);
    }
}

void verifyPreviewPng(Renderer& renderer, const Frame& frame, const char* label) {
    const std::wstring png = renderer.preview(frame, std::nullopt);
    const bool validPng = png.starts_with(L"data:image/png;base64,") || png.starts_with(L"iVBORw0KGgo");
    if (!(validPng && png.size() > 500)) {
        std::fprintf(stderr, "DEBUG preview[%s]: len=%zu prefix='%.*ls'\n",
                     label, png.size(), static_cast<int>(std::min<size_t>(24, png.size())), png.c_str());
    }
    expect(validPng && png.size() > 500, label);
}

Frame makeFrame(std::shared_ptr<Activity> act, bool expanded) {
    Frame f;
    f.activity = std::move(act);
    f.width = expanded ? ActivityLayout::width : 268.f;
    f.height = expanded ? ActivityLayout::height : 42.f;
    f.radius = expanded ? 30.f : 21.f;
    f.age = 1.25f;
    f.layoutPreview = true;
    return f;
}

} // namespace

int main() {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    expect(SUCCEEDED(hr), "CoInitializeEx");
    {
        Renderer renderer;

        // 1. Timer 卡片：运行态、暂停态、完成态（紧凑 + 展开）
        {
            auto act = std::make_shared<Activity>();
            act->card = Card::timer;
            act->title = L"深度专注";
            act->value = L"18:42";
            act->detail = L"番茄钟 · 第 1 轮";
            act->progress = 0.65f;
            act->running = true;
            act->primary = L"pause";
            act->auxiliary = L"extend5";
            verifyPreviewPng(renderer, makeFrame(act, false), "timer running compact");
            verifyPreviewPng(renderer, makeFrame(act, true), "timer running expanded");

            act->running = false;
            act->primary = L"resume";
            verifyPreviewPng(renderer, makeFrame(act, false), "timer paused compact");
            verifyPreviewPng(renderer, makeFrame(act, true), "timer paused expanded");

            act->primary = L"restart";
            act->progress = 1.f;
            verifyPreviewPng(renderer, makeFrame(act, true), "timer completed expanded");

            // 命中区一致性检查
            auto btns = ActivityLayout::timerButtons(ActivityLayout::height);
            expect(ActivityLayout::hit(*act, ActivityLayout::width, ActivityLayout::height,
                btns[0].second.left + 8.f, btns[0].second.top + 8.f) == Control::primary, "timer primary hit");
            expect(ActivityLayout::hit(*act, ActivityLayout::width, ActivityLayout::height,
                btns[1].second.left + 8.f, btns[1].second.top + 8.f) == Control::auxiliary, "timer aux hit");
            expect(ActivityLayout::hit(*act, ActivityLayout::width, ActivityLayout::height,
                btns[2].second.left + 8.f, btns[2].second.top + 8.f) == Control::settings, "timer settings hit");
        }

        // 2. Notice 卡片：设备电量 BatteryGlyph、系统状态、OTP 验证码、标准应用通知
        {
            auto dev = std::make_shared<Activity>();
            dev->card = Card::notice;
            dev->device = DeviceKind::headphones;
            dev->title = L"AirPods Pro · 充电中";
            dev->detail = L"已连接蓝牙音频";
            dev->value = L"78%";
            dev->running = true;
            Frame df = makeFrame(dev, false);
            df.width = 292.f;
            df.height = 52.f;
            verifyPreviewPng(renderer, df, "notice device battery");

            auto otp = std::make_shared<Activity>();
            otp->card = Card::notice;
            otp->title = L"登录验证 · QQ 邮箱";
            otp->value = L"482910";
            Frame of = makeFrame(otp, true);
            of.width = 404.f;
            of.height = 94.f;
            verifyPreviewPng(renderer, of, "notice otp");

            auto msg = std::make_shared<Activity>();
            msg->card = Card::notice;
            msg->title = L"微信 · 产品群";
            msg->detail = L"新版 islandcn 灵动岛已发版";
            msg->value = L"刚刚";
            Frame mf = makeFrame(msg, true);
            mf.width = 404.f;
            mf.height = 94.f;
            verifyPreviewPng(renderer, mf, "notice standard app");
        }

        // 3. Todo 卡片（紧凑 + 展开 + 悬停）
        {
            auto todo = std::make_shared<Activity>();
            todo->card = Card::todo;
            todo->title = L"完成 UI 重构";
            todo->todoDoneCount = 2;
            todo->todoTotalCount = 5;
            todo->todoRows = {
                {L"t1", L"完成 islandcn 非音乐卡片重塑", L"14:00"},
                {L"t2", L"补充 C++ 与 E2E 自动化测试", L"16:30"},
                {L"t3", L"打包发布 v13 便携测试版", L"19:00"},
                {L"t4", L"代码评审与归档", L"21:00"},
            };
            verifyPreviewPng(renderer, makeFrame(todo, false), "todo compact");
            Frame tf = makeFrame(todo, true);
            tf.todoHoverRow = 1;
            verifyPreviewPng(renderer, tf, "todo expanded");

            auto nb = ActivityLayout::todoNewBox(ActivityLayout::width);
            expect(ActivityLayout::hit(*todo, ActivityLayout::width, ActivityLayout::height,
                nb.left + 4.f, nb.top + 4.f) == Control::todoNew, "todo new hit");
        }

        // 4. Clock 常驻卡片（时钟 + 硬件监控 + 主机充电 BatteryGlyph + 无线设备页）
        {
            auto clk = std::make_shared<Activity>();
            clk->card = Card::clock;
            clk->residentClock = L"19:45";
            clk->residentDate = L"12月21日 周一";
            clk->residentCpu = 28;
            clk->residentMem = 61;
            clk->residentGpu = 44;
            clk->residentHostBattery = 86;
            clk->residentHostCharging = true;
            clk->residentPage = 0;
            verifyPreviewPng(renderer, makeFrame(clk, false), "clock page0 compact");
            verifyPreviewPng(renderer, makeFrame(clk, true), "clock expanded");

            clk->residentPage = 1;
            verifyPreviewPng(renderer, makeFrame(clk, false), "clock page1 cpu/mem compact");

            clk->residentPage = 2;
            clk->residentDeviceName = L"MX Master 3S";
            clk->residentDeviceBattery = 18;
            verifyPreviewPng(renderer, makeFrame(clk, false), "clock page2 low battery compact");
        }

        // 5. Quota AI 额度卡片（2 源 + 4 源）
        {
            auto quota = std::make_shared<Activity>();
            quota->card = Card::quota;
            quota->title = L"AI 剩余额度";
            quota->quotaRows = {
                {L"antigravity", L"Antigravity", L"", L"正常", L"剩余 67%", 67.f, 82.f, 67.f, {}},
                {L"claude", L"Claude Code", L"", L"正常", L"剩余 54%", 54.f, 70.f, 54.f, {}},
            };
            verifyPreviewPng(renderer, makeFrame(quota, false), "quota 2-row compact");
            verifyPreviewPng(renderer, makeFrame(quota, true), "quota 2-row expanded");

            quota->quotaRows.push_back({L"codex", L"Codex CLI", L"", L"正常", L"剩余 90%", 90.f, 95.f, 90.f, {}});
            quota->quotaRows.push_back({L"cursor", L"Cursor", L"", L"正常", L"剩余 40%", 40.f, 60.f, 40.f, {}});
            verifyPreviewPng(renderer, makeFrame(quota, true), "quota 4-row expanded");
        }

        // 6. Calendar 日程倒计时卡片（即将开始 + 正在进行）
        {
            auto cal = std::make_shared<Activity>();
            cal->card = Card::calendar;
            cal->title = L"架构评审周会";
            cal->value = L"8 分钟后";
            cal->calendarRange = L"20:00 – 21:00";
            cal->detail = L"20:00 – 21:00 · 腾讯会议";
            cal->displayLink = L"https://meeting.tencent.com/dm/abc123456";
            cal->calendarOngoing = false;
            verifyPreviewPng(renderer, makeFrame(cal, false), "calendar upcoming compact");
            verifyPreviewPng(renderer, makeFrame(cal, true), "calendar upcoming expanded");

            cal->calendarOngoing = true;
            cal->value = L"进行中";
            verifyPreviewPng(renderer, makeFrame(cal, true), "calendar ongoing expanded");
        }

        // 7. Extension 扩展卡片（AI 会话 / 暂存架 / 剪贴板 / 通知收件箱）
        for (const wchar_t* id : {L"ai_session:s1", L"shelf:main", L"clipboard:main", L"inbox:main"}) {
            auto ext = std::make_shared<Activity>();
            ext->card = Card::extension;
            ext->id = id;
            ext->title = L"效率扩展卡片";
            ext->value = L"2 未读";
            ext->displayProgress = 0.62f;
            ext->blocks = {
                {L"text", L"等待用户确认执行构建", L"Claude Code", 0.f},
                {L"progress", L"", L"执行进度", 0.62f},
            };
            ext->buttons = {
                {L"approve", L"允许", true},
                {L"deny", L"拒绝", true},
            };
            verifyPreviewPng(renderer, makeFrame(ext, false), "extension compact");
            verifyPreviewPng(renderer, makeFrame(ext, true), "extension expanded");
            auto b0 = extensionButtonBox(ActivityLayout::width, ActivityLayout::height, 0, 2);
            expect(ActivityLayout::hit(*ext, ActivityLayout::width, ActivityLayout::height,
                b0.left + 8.f, b0.top + 8.f) == Control::extensionFirst, "extension btn0 hit");
        }

        // 7.1 横向文件中转站专属视图（空拖放悬停态 + 5 文件横向卡片 + 右上角 × 悬停 + 滚动）
        {
            auto shelfEmpty = std::make_shared<Activity>();
            shelfEmpty->card = Card::extension;
            shelfEmpty->id = L"shelf:main";
            shelfEmpty->title = L"文件中转站";
            shelfEmpty->value = L"松手放入";
            Frame df = makeFrame(shelfEmpty, true);
            df.shelfDragHover = true;
            verifyPreviewPng(renderer, df, "file shelf empty drag hover");

            auto shelfFull = std::make_shared<Activity>();
            shelfFull->card = Card::extension;
            shelfFull->id = L"shelf:main";
            shelfFull->title = L"文件中转站";
            shelfFull->value = L"5 个文件";
            for (int i = 0; i < 5; ++i) {
                shelfFull->shelfTiles.push_back({
                    L"f" + std::to_wstring(i),
                    L"C:\\Windows\\notepad.exe",
                    L"演示文件_" + std::to_wstring(i) + L".pdf",
                    L"1.2 MB", false, false
                });
            }
            Frame sf = makeFrame(shelfFull, true);
            sf.shelfScrollX = 46.f;
            sf.shelfHoverItem = 1;
            sf.shelfHoverDelete = 1;
            verifyPreviewPng(renderer, makeFrame(shelfFull, false), "file shelf compact");
            verifyPreviewPng(renderer, sf, "file shelf horizontal 5-card expanded");
            expect(ActivityLayout::ShelfGrid::maxScroll(ActivityLayout::width, 5) > 0.f, "shelf maxScroll > 0 for 5 files");
            auto cb = ActivityLayout::ShelfGrid::cardBox(0, 0.f);
            auto db = ActivityLayout::ShelfGrid::deleteBox(cb);
            expect(db.left > cb.left && db.left + db.width <= cb.left + cb.width, "delete box inside top-right of card");
        }

        // 8. 音乐卡片回归基线：确保未受非音乐卡片重构影响
        {
            auto mus = std::make_shared<Activity>();
            mus->card = Card::music;
            mus->title = L"Demo Track";
            mus->detail = L"Demo Artist";
            auto pb = std::make_shared<Playback>();
            pb->title = L"Demo Track";
            pb->artist = L"Demo Artist";
            pb->line = L"Hello Dynamic Island";
            pb->playing = true;
            pb->duration = 216.0;
            pb->position = 45.0;
            Frame mf = makeFrame(mus, true);
            mf.live = pb;
            verifyPreviewPng(renderer, mf, "music baseline expanded");
        }
    }
    CoUninitialize();
    std::printf("islandcn_cards_test: ALL PASS\n");
    return 0;
}
