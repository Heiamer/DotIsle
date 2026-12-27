#include "drag_hotzone.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#ifdef _WIN32
#include "file_shelf.h"
#include <shellapi.h>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#endif

using namespace island;

namespace {

int g_checksPassed = 0;

void expect(bool condition, const char* label) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
    ++g_checksPassed;
}

void runDragHotzoneUnitTests() {
    using namespace island::drag_hotzone;

    // 1. Rapid hover transitions & morph frames: union HRGN never collapses (zero DragEnter/DragLeave oscillation)
    {
        DragHoverStateMachine sm{};
        sm.topDragReady = true;
        expect(shouldKeepExpandedDragRegion(sm.topDragReady, sm.shelfDragHover),
               "expanded drag region stays active when topDragReady is true");

        auto enter1 = sm.onDropTargetHover(true, true, true);
        expect(enter1.stateChanged && enter1.emitIpc && enter1.ipcHoverValue && enter1.shouldExpandTier2,
               "first DragEnter transitions shelfDragHover to true and emits shelfDragHover=1 once");
        expect(sm.shelfDragHover, "shelfDragHover is true after DragEnter");

        // Duplicate DragEnter must not re-emit IPC
        auto enterDup = sm.onDropTargetHover(true, true, true);
        expect(!enterDup.stateChanged && !enterDup.emitIpc,
               "duplicate DragEnter does not emit redundant shelfDragHover=1 IPC");

        // Simulate rapid morph frames from hidden strip (56x5) -> compact pill (220x42) -> mid-morph -> expanded card (404x168)
        const float widths[] = {56.f, 160.f, 220.f, 310.f, 404.f};
        const float heights[] = {5.f, 28.f, 42.f, 108.f, 168.f};
        const float posYs[] = {12.f, 14.f, 14.f, 14.f, 14.f};
        for (size_t i = 0; i < 5; ++i) {
            // Even if cursor moves below y=88 DIP so topDragReady becomes false, shelfDragHover keeps union HRGN active
            const bool curTopReady = (i < 2);
            expect(shouldKeepExpandedDragRegion(curTopReady, sm.shelfDragHover),
                   "union drag region remains active across morph frames while shelfDragHover is true");

            DragRegionInput in{};
            in.canvasWidthDip = 840.f;
            in.currentFrameWidthDip = widths[i];
            in.currentFrameHeightDip = heights[i];
            in.currentFramePosYDip = posYs[i];
            in.currentFrameRadiusDip = heights[i] * 0.5f;
            in.dpi = 96;
            in.guardPx = 2;
            const auto uni = computeDragActiveUnionRegion(in);

            // Points in top catch zone (440x120 at x=[200..640], y=[0..120]) must always be inside union HRGN
            expect(uni.contains({420, 6}), "top edge center y=6 stays inside union HRGN");
            expect(uni.contains({220, 60}), "left catch zone x=220,y=60 stays inside union HRGN");
            expect(uni.contains({620, 110}), "right catch zone x=620,y=110 stays inside union HRGN");
            // Points in target expanded File Shelf card (404x168 at x=[218..622], y=[14..182]) must also be inside union HRGN
            expect(uni.contains({420, 155}), "expanded shelf card lower area y=155 stays inside union HRGN");
            expect(uni.contains({420, 175}), "expanded shelf card bottom y=175 stays inside union HRGN");
        }

        // Single-fire DragLeave & clean collapse
        auto leave1 = sm.onDropTargetHover(false, true, true);
        expect(leave1.stateChanged && leave1.emitIpc && !leave1.ipcHoverValue && leave1.shouldCollapseTier0,
               "DragLeave emits shelfDragHover=0 once and requests tier=0 collapse when shelf is empty");
        auto leaveDup = sm.onDropTargetHover(false, true, true);
        expect(!leaveDup.stateChanged && !leaveDup.emitIpc,
               "duplicate DragLeave does not emit redundant shelfDragHover=0 IPC");

        sm.topDragReady = false;
        expect(!shouldKeepExpandedDragRegion(sm.topDragReady, sm.shelfDragHover),
               "expanded drag region cleanly deactivates after DragLeave and topDragReady=false");
        expect(needsInputRegionUpdate(false, false, false, false, false, false, false, false, false,
                                      sm.topDragReady, true, sm.shelfDragHover, true, true, true, false),
               "render loop detects topDragReady/shelfDragHover transition to refresh HRGN");
    }

    // 2. Drop completion after hover(false) does not double-emit shelfDragHover=0
    {
        DragHoverStateMachine sm{};
        sm.topDragReady = true;
        sm.sysDragActive = true;
        auto e = sm.onDropTargetHover(true, true, true);
        expect(e.emitIpc && e.ipcHoverValue, "enter before drop emits shelfDragHover=1");
        auto l = sm.onDropTargetHover(false, true, false);
        expect(l.emitIpc && !l.ipcHoverValue && !l.shouldCollapseTier0,
               "Drop hover(false) emits shelfDragHover=0 once and keeps card open when items present");
        auto d = sm.onDropCompleted();
        expect(!d.emitIpc && !sm.shelfDragHover && !sm.topDragReady && !sm.sysDragActive,
               "onDropCompleted after hover(false) does not double-emit IPC and clears drag flags");
    }

    // 3. Disabled fileShelf blocks hover enter and emits zero IPC
    {
        DragHoverStateMachine sm{};
        auto disabledEnter = sm.onDropTargetHover(true, false, true);
        expect(!disabledEnter.stateChanged && !disabledEnter.emitIpc && !sm.shelfDragHover,
               "disabled fileShelfEnabled blocks DragEnter hover activation");
    }

    // 4. High-DPI scaling (100%, 150%, 200%, 250%) for both externalTopDrag and union HRGN
    {
        const unsigned dpis[] = {96, 144, 192, 240};
        for (unsigned d : dpis) {
            const float sc = dpiScale(d);
            const int monW = static_cast<int>(std::lround(1920.f * sc));
            const int monH = static_cast<int>(std::lround(1080.f * sc));
            const int centerX = monW / 2;
            const int winW = static_cast<int>(std::lround(840.f * sc));
            const int winH = static_cast<int>(std::lround(260.f * sc));
            const int halfW = static_cast<int>(std::lround(220.f * sc));
            const int zoneH = static_cast<int>(std::lround(88.f * sc));

            ExternalTopDragInput base{};
            base.fileShelfEnabled = true;
            base.lbuttonDown = true;
            base.hasCursor = true;
            base.hostMonitorId = 1001;
            base.cursorMonitorId = 1001;
            base.hasHostMonitorRect = true;
            base.hostMonitorRect = {0, 0, monW, monH};
            base.hostWorkArea = {0, 0, monW, monH - 40};
            base.hasWindowRect = true;
            base.windowRect = {centerX - winW / 2, 0, centerX + winW / 2, winH};
            base.hostMonitorDpi = d;
            base.sysDragImageWindowPresent = true;

            // Inside boundary
            base.cursor = {centerX + halfW - 1, zoneH - 1};
            auto inside = evaluateExternalTopDrag(base);
            expect(inside.externalTopDrag && inside.hotzoneCenterX == centerX,
                   "externalTopDrag triggers inside DPI-scaled 440x88 DIP hotzone");

            // Outside horizontally
            base.cursor = {centerX + halfW + 2, zoneH / 2};
            auto outX = evaluateExternalTopDrag(base);
            expect(!outX.externalTopDrag, "externalTopDrag rejects cursor outside DPI-scaled horizontal hotzone");

            // Outside vertically
            base.cursor = {centerX, zoneH + 2};
            auto outY = evaluateExternalTopDrag(base);
            expect(!outY.externalTopDrag, "externalTopDrag rejects cursor below DPI-scaled 88 DIP hotzone");

            // Union HRGN scaling check
            DragRegionInput rin{};
            rin.dpi = d;
            rin.guardPx = 2;
            const auto uni = computeDragActiveUnionRegion(rin);
            expect(uni.primary.bottom == static_cast<int>(std::ceil(120.f * sc)),
                   "union HRGN catch zone height scales with DPI");
            expect(uni.secondary.bottom == static_cast<int>(std::ceil((14.f + 168.f) * sc)) + 2,
                   "union HRGN expanded shelf bottom scales with DPI");
        }
    }

    // 5. Custom card.center horizontal offset (left-aligned 0.25 and right-aligned 0.78)
    {
        // Case 5a: Actual windowRect placed off-center at x=480 (center=0.25 of 1920)
        ExternalTopDragInput in{};
        in.fileShelfEnabled = true;
        in.lbuttonDown = true;
        in.hasCursor = true;
        in.hostMonitorId = 2001;
        in.cursorMonitorId = 2001;
        in.hasHostMonitorRect = true;
        in.hostMonitorRect = {0, 0, 1920, 1080};
        in.hostWorkArea = {0, 0, 1920, 1040};
        in.hasWindowRect = true;
        in.windowRect = {480 - 420, 0, 480 + 420, 260};
        in.cardCenter = 0.25;
        in.useCustomCenter = true;
        in.hostMonitorDpi = 96;
        in.sysDragImageWindowPresent = true;

        in.cursor = {480, 30};
        auto hitActual = evaluateExternalTopDrag(in);
        expect(hitActual.externalTopDrag && hitActual.hotzoneCenterX == 480,
               "externalTopDrag aligns with actual off-center host.window horizontal center");

        // Hardcoded screen midpoint (960) is outside [260..700] and must NOT trigger
        in.cursor = {960, 30};
        auto missMidpoint = evaluateExternalTopDrag(in);
        expect(!missMidpoint.externalTopDrag,
               "externalTopDrag rejects screen midpoint when island is positioned off-center");

        // Case 5b: Fallback computation from card.center=0.78 at 150% DPI (2880px wide) without windowRect
        ExternalTopDragInput fb = in;
        fb.hasWindowRect = false;
        fb.hostMonitorRect = {0, 0, 2880, 1620};
        fb.hostWorkArea = {0, 0, 2880, 1560};
        fb.cardCenter = 0.78;
        fb.useCustomCenter = true;
        fb.hostMonitorDpi = 144;
        const int expectedCenter = computeIslandCenterX(fb.hostWorkArea, {}, false, 0.78, true, 144, true);
        fb.cursor = {expectedCenter, 40};
        auto hitFb = evaluateExternalTopDrag(fb);
        expect(hitFb.externalTopDrag && hitFb.hotzoneCenterX == expectedCenter,
               "externalTopDrag fallback aligns with card.center at 150% DPI");
    }

    // 6. Multi-monitor secondary cursor rejection (both right-side positive X and left-side negative X monitors)
    {
        ExternalTopDragInput in{};
        in.fileShelfEnabled = true;
        in.lbuttonDown = true;
        in.hasCursor = true;
        in.hostMonitorId = 3001;
        in.cursorMonitorId = 3002; // Secondary monitor!
        in.hasHostMonitorRect = true;
        in.hostMonitorRect = {0, 0, 1920, 1080};
        in.hostWorkArea = {0, 0, 1920, 1040};
        in.hasWindowRect = true;
        in.windowRect = {540, 0, 1380, 260};
        in.hostMonitorDpi = 96;
        in.sysDragImageWindowPresent = true;

        // Cursor at top-center of right secondary monitor [1920..3840)
        in.cursor = {2880, 20};
        auto secRight = evaluateExternalTopDrag(in);
        expect(!secRight.externalTopDrag, "secondary right monitor top-edge drag is strictly rejected");

        // Cursor at top-center of left secondary monitor [-1920..0)
        in.cursorMonitorId = 3003;
        in.cursor = {-960, 20};
        auto secLeft = evaluateExternalTopDrag(in);
        expect(!secLeft.externalTopDrag, "secondary left monitor top-edge drag is strictly rejected");

        // Cursor with null monitor handle (outside all monitors)
        in.cursorMonitorId = 0;
        in.cursor = {960, -10};
        auto secNull = evaluateExternalTopDrag(in);
        expect(!secNull.externalTopDrag, "null cursor monitor is strictly rejected");
    }

    // 7. Non-file drag rejection (sysDragRejected) and clean reset on mouse button release
    {
        DragHoverStateMachine sm{};
        sm.sysDragActive = true;
        sm.topDragReady = true;
        sm.onDropTargetRejectNonFile();
        expect(sm.sysDragRejected && !sm.topDragReady,
               "non-file drag rejection sets sysDragRejected and clears topDragReady");

        ExternalTopDragInput in{};
        in.fileShelfEnabled = true;
        in.lbuttonDown = true;
        in.hasCursor = true;
        in.cursor = {960, 25};
        in.hostMonitorId = 4001;
        in.cursorMonitorId = 4001;
        in.hasHostMonitorRect = true;
        in.hostMonitorRect = {0, 0, 1920, 1080};
        in.hostWorkArea = {0, 0, 1920, 1040};
        in.hasWindowRect = true;
        in.windowRect = {540, 0, 1380, 260};
        in.hostMonitorDpi = 96;
        in.sysDragActive = true;
        in.sysDragRejected = sm.sysDragRejected;
        in.sysDragImageWindowPresent = true;

        auto rejected = evaluateExternalTopDrag(in);
        expect(!rejected.externalTopDrag && rejected.nextSysDragRejected,
               "sysDragRejected suppresses externalTopDrag while mouse button remains held");

        // Simulate SysDragImage DESTROY/HIDE -> CREATE/SHOW cycles within the same drag:
        // the pure main-loop evaluation keeps sysDragRejected as long as lbuttonDown stays true.
        in.sysDragActive = false;
        auto afterDestroy = evaluateExternalTopDrag(in);
        expect(!afterDestroy.externalTopDrag && afterDestroy.nextSysDragRejected && !afterDestroy.nextSysDragActive,
               "sysDragRejected survives SysDragImage destroy/hide while left button is held");
        in.sysDragActive = true; // CREATE/SHOW re-arms sysDragActive, but rejected flag must persist
        in.sysDragImageWindowPresent = true;
        auto afterRecreate = evaluateExternalTopDrag(in);
        expect(!afterRecreate.externalTopDrag && afterRecreate.nextSysDragRejected,
               "sysDragRejected survives SysDragImage recreate/show without re-arming top hotzone");
        in.sysDragActive = true;

        // Release mouse button -> resets sysDragRejected and sysDragActive cleanly
        in.lbuttonDown = false;
        auto released = evaluateExternalTopDrag(in);
        expect(!released.externalTopDrag && !released.nextSysDragRejected && !released.nextSysDragActive,
               "releasing mouse button resets sysDragRejected and sysDragActive");
    }

    // 8. Top taskbar: hotzone Y band must anchor to the island window top, not monitor top
    {
        ExternalTopDragInput in{};
        in.fileShelfEnabled = true;
        in.lbuttonDown = true;
        in.hasCursor = true;
        in.hostMonitorId = 4001;
        in.cursorMonitorId = 4001;
        in.hasHostMonitorRect = true;
        in.hostMonitorRect = {0, 0, 1920, 1080};
        in.hostWorkArea = {0, 40, 1920, 1040}; // 40px taskbar on top
        in.hasWindowRect = true;
        in.windowRect = {540, 29, 1380, 289};   // island sits above work area top
        in.hostMonitorDpi = 96;
        in.sysDragImageWindowPresent = true;

        // Cursor above the island window top (between monitor top and window top):
        // the old monitor-anchored band wrongly armed the hotzone here.
        in.cursor = {960, 10};
        auto aboveWindow = evaluateExternalTopDrag(in);
        expect(!aboveWindow.externalTopDrag,
               "cursor above island window top must not arm the top hotzone");

        // Cursor just below the window top still arms the hotzone.
        in.cursor = {960, 35};
        auto insideBand = evaluateExternalTopDrag(in);
        expect(insideBand.externalTopDrag,
               "cursor below island window top arms the top hotzone");

        // Vertically offset non-floating main window (Side / Top): Host::position() places
        // non-floating Side windows near the top of the work area; the hotzone band follows
        // min(workArea.top, windowRect.top) rather than a window's hypothetical offset top.
        in.hostWorkArea = {0, 0, 1920, 1040}; // taskbar back at the bottom
        in.windowRect = {540, 400, 1380, 660};
        in.floating = false;
        in.cursor = {960, 10};
        auto offsetIsland = evaluateExternalTopDrag(in);
        expect(offsetIsland.externalTopDrag,
               "non-floating island with offset windowRect still arms the top hotzone at the work-area top");

        // Non-floating window dragged above the monitor top must stay clamped to monitor top.
        in.hostMonitorRect = {0, 20, 1920, 1100};
        in.hostWorkArea = {0, 20, 1920, 1060};
        in.windowRect = {540, -80, 1380, 180};
        in.cursor = {960, 30}; // inside hostMonitorRect (top=20)
        const auto clampedNonFloating = computeTopHotzone(in);
        expect(clampedNonFloating.valid && clampedNonFloating.rect.top >= in.hostMonitorRect.top &&
               clampedNonFloating.rect.top == 20,
               "non-floating bandTop is clamped to hostMonitorRect.top when windowRect.top is negative");
    }

    // 8b. Floating card (floating=true): hotzone must anchor to the floating window's actual top
    // and overlap the expanded primary capture HRGN, not jump to the monitor/work-area top.
    {
        ExternalTopDragInput in{};
        in.fileShelfEnabled = true;
        in.floating = true;
        in.lbuttonDown = true;
        in.hasCursor = true;
        in.sysDragActive = true;
        in.hostMonitorId = 4501;
        in.cursorMonitorId = 4501;
        in.hasHostMonitorRect = true;
        in.hostMonitorRect = {0, 0, 1920, 1080};
        in.hostWorkArea = {0, 0, 1920, 1040}; // workArea.top=0, floating window vertically centered at top=476
        in.hasWindowRect = true;
        in.windowRect = {540, 476, 1380, 736};
        in.hostMonitorDpi = 96;
        in.sysDragImageWindowPresent = true;

        const auto zone = computeTopHotzone(in);
        expect(zone.valid && zone.rect.top == 476 && zone.centerX == 960,
               "floating card hotzone bandTop equals windowRect.top (476)");

        DragRegionInput rin{};
        rin.dpi = in.hostMonitorDpi;
        const auto uni = computeDragActiveUnionRegion(rin);
        const PixelRect captureRect{
            in.windowRect.left + uni.primary.left,
            in.windowRect.top + uni.primary.top,
            in.windowRect.left + uni.primary.right,
            in.windowRect.top + uni.primary.bottom
        };
        expect(captureRect.left == 960 - 220 && captureRect.right == 960 + 220 &&
               captureRect.top == 476 && captureRect.bottom == 476 + static_cast<int>(std::ceil(120.f)),
               "expanded primary capture HRGN screen rect matches window top [centerX+-220, top..top+120]");
        const int interL = std::max(zone.rect.left, captureRect.left);
        const int interR = std::min(zone.rect.right, captureRect.right);
        const int interT = std::max(zone.rect.top, captureRect.top);
        const int interB = std::min(zone.rect.bottom, captureRect.bottom);
        expect(interR > interL && interB > interT && zone.rect.bottom <= captureRect.bottom &&
               captureRect.contains({zone.centerX, zone.rect.top + 10}),
               "floating hotzone overlaps and sits inside expanded primary capture HRGN");

        in.cursor = {960, zone.rect.top + zone.rect.height() / 2};
        auto hitMid = evaluateExternalTopDrag(in);
        expect(hitMid.externalTopDrag,
               "cursor at middle of floating hotzone returns externalTopDrag=true");

        in.cursor = {960, 10};
        auto hitScreenTop = evaluateExternalTopDrag(in);
        expect(!hitScreenTop.externalTopDrag,
               "floating card hotzone does not trigger at screen top away from the window");

        // Monitor visible range clamping for floating cards pushed partially/fully off screen.
        in.windowRect = {540, -150, 1380, 110};
        const auto aboveMon = computeTopHotzone(in);
        expect(aboveMon.valid && aboveMon.rect.top == in.hostMonitorRect.top,
               "floating bandTop is clamped to monitor top when window is dragged above screen");
        in.windowRect = {540, 1300, 1380, 1560};
        const auto belowMon = computeTopHotzone(in);
        expect(belowMon.valid && belowMon.rect.top == in.hostMonitorRect.bottom - belowMon.rect.height(),
               "floating bandTop is clamped so hotzone remains visible when window is dragged below screen");

        // Missing windowRect fallback anchors to workArea.top (then monitor top if workArea invalid).
        in.hasWindowRect = false;
        in.hostWorkArea = {0, 32, 1920, 1040};
        expect(computeTopHotzone(in).rect.top == 32,
               "floating card without valid windowRect falls back to hostWorkArea.top");
        in.hostWorkArea = {};
        expect(computeTopHotzone(in).rect.top == in.hostMonitorRect.top,
               "floating card without valid windowRect/workArea falls back to hostMonitorRect.top");
    }

    // 9. Floating card center must not be clamped to the work area (parity with Host::position())
    {
        ExternalTopDragInput in{};
        in.fileShelfEnabled = true;
        in.lbuttonDown = true;
        in.hasCursor = true;
        in.hostMonitorId = 5001;
        in.cursorMonitorId = 5001;
        in.hasHostMonitorRect = true;
        in.hostMonitorRect = {0, 0, 1920, 1080};
        in.hostWorkArea = {0, 0, 1920, 1040};
        in.hasWindowRect = false; // force the fallback center computation
        in.cardCenter = 0.05;
        in.useCustomCenter = true;
        in.clampToWorkArea = false; // floating card
        in.hostMonitorDpi = 96;
        in.sysDragImageWindowPresent = true;

        // Unclamped: targetLeft = 1920*0.05 - 840*0.5 = -324 -> center = 96.
        const int floatingCenter = computeIslandCenterX(in.hostWorkArea, {}, false, 0.05, true, 96, false);
        expect(floatingCenter == 96, "floating card center must not be clamped to the work area");
        in.cursor = {floatingCenter, 40};
        auto hitFloating = evaluateExternalTopDrag(in);
        expect(hitFloating.externalTopDrag && hitFloating.hotzoneCenterX == floatingCenter,
               "floating card hotzone follows the unclamped center");

        // Side-dock style card keeps the clamp (parity with position()'s useCustomX && !floating branch).
        const int clampedCenter = computeIslandCenterX(in.hostWorkArea, {}, false, 0.05, true, 96, true);
        expect(clampedCenter == 140, "side-dock card center stays clamped to the work area");
    }
}

#ifdef _WIN32

Path makeTempDir(const wchar_t* tag) {
    auto base = std::filesystem::temp_directory_path() / (Text(L"dotisle-shelf-test-") + tag + L"-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base);
    return base;
}

class TestDataObject final : public IDataObject {
public:
    explicit TestDataObject(std::vector<Text> files) : hasFiles(true), paths(std::move(files)) {}
    TestDataObject() : hasFiles(false) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDataObject)) {
            *ppvObject = static_cast<IDataObject*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG remaining = --refs;
        if (remaining == 0) delete this;
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* pformatetcIn, STGMEDIUM* pmedium) override {
        if (!pformatetcIn || !pmedium) return E_INVALIDARG;
        if (!hasFiles || pformatetcIn->cfFormat != CF_HDROP ||
            pformatetcIn->dwAspect != DVASPECT_CONTENT ||
            !(pformatetcIn->tymed & TYMED_HGLOBAL)) {
            return DV_E_FORMATETC;
        }
        struct DropHdr {
            DWORD pFiles;
            POINT pt;
            BOOL fNC;
            BOOL fWide;
        };
        size_t totalChars = 1;
        for (const auto& p : paths) totalChars += p.size() + 1;
        const size_t totalBytes = sizeof(DropHdr) + totalChars * sizeof(wchar_t);
        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, totalBytes);
        if (!hMem) return E_OUTOFMEMORY;
        auto* df = static_cast<DropHdr*>(GlobalLock(hMem));
        if (!df) {
            GlobalFree(hMem);
            return E_OUTOFMEMORY;
        }
        df->pFiles = sizeof(DropHdr);
        df->fWide = TRUE;
        auto* dst = reinterpret_cast<wchar_t*>(reinterpret_cast<BYTE*>(df) + sizeof(DropHdr));
        for (const auto& p : paths) {
            std::memcpy(dst, p.c_str(), (p.size() + 1) * sizeof(wchar_t));
            dst += p.size() + 1;
        }
        *dst = L'\0';
        GlobalUnlock(hMem);
        pmedium->tymed = TYMED_HGLOBAL;
        pmedium->hGlobal = hMem;
        pmedium->pUnkForRelease = nullptr;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* pformatetc) override {
        if (!pformatetc) return E_INVALIDARG;
        if (hasFiles && pformatetc->cfFormat == CF_HDROP &&
            pformatetc->dwAspect == DVASPECT_CONTENT &&
            (pformatetc->tymed & TYMED_HGLOBAL)) {
            return S_OK;
        }
        return DV_E_FORMATETC;
    }
    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC* out) override {
        if (out) out->ptd = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD, IEnumFORMATETC** pp) override {
        if (pp) *pp = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }

private:
    std::atomic<ULONG> refs{1};
    bool hasFiles = false;
    std::vector<Text> paths;
};

struct Gdi32Procs {
    using CreateRoundRectRgnFn = HRGN(WINAPI*)(int, int, int, int, int, int);
    using CreateRectRgnFn = HRGN(WINAPI*)(int, int, int, int);
    using CombineRgnFn = int(WINAPI*)(HRGN, HRGN, HRGN, int);
    using PtInRegionFn = BOOL(WINAPI*)(HRGN, int, int);
    using DeleteObjectFn = BOOL(WINAPI*)(HGDIOBJ);

    HMODULE mod = nullptr;
    CreateRoundRectRgnFn createRoundRectRgn = nullptr;
    CreateRectRgnFn createRectRgn = nullptr;
    CombineRgnFn combineRgn = nullptr;
    PtInRegionFn ptInRegion = nullptr;
    DeleteObjectFn deleteObject = nullptr;

    bool load() {
        mod = LoadLibraryW(L"gdi32.dll");
        if (!mod) return false;
        createRoundRectRgn = reinterpret_cast<CreateRoundRectRgnFn>(GetProcAddress(mod, "CreateRoundRectRgn"));
        createRectRgn = reinterpret_cast<CreateRectRgnFn>(GetProcAddress(mod, "CreateRectRgn"));
        combineRgn = reinterpret_cast<CombineRgnFn>(GetProcAddress(mod, "CombineRgn"));
        ptInRegion = reinterpret_cast<PtInRegionFn>(GetProcAddress(mod, "PtInRegion"));
        deleteObject = reinterpret_cast<DeleteObjectFn>(GetProcAddress(mod, "DeleteObject"));
        return createRoundRectRgn && createRectRgn && combineRgn && ptInRegion && deleteObject;
    }

    ~Gdi32Procs() {
        if (mod) FreeLibrary(mod);
    }
};

void runWin32RealProcessDragRegionE2E(const Path& realFile) {
    Gdi32Procs gdi;
    expect(gdi.load(), "Win32 E2E: loads real gdi32.dll region APIs");

    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = DefWindowProcW;
    wc.lpszClassName = L"DotIsle.FileShelf.E2E.Test";
    RegisterClassW(&wc);

    HWND hwnd = CreateWindowExW(
        WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        wc.lpszClassName,
        L"DotIsle FileShelf E2E",
        WS_POPUP,
        100, 0, 840, 260,
        nullptr, nullptr, wc.hInstance, nullptr);
    expect(hwnd != nullptr, "Win32 E2E: creates real Win32 HWND");

    drag_hotzone::DragHoverStateMachine sm{};
    int ipcEnterCount = 0;
    int ipcLeaveCount = 0;
    int rejectCount = 0;
    std::vector<Text> droppedFiles;

    IDropTarget* target = FileShelf::createDropTarget(
        [&](std::vector<Text> files) {
            droppedFiles = std::move(files);
            auto res = sm.onDropCompleted();
            if (res.emitIpc && !res.ipcHoverValue) ++ipcLeaveCount;
        },
        [&](bool entering) {
            auto res = sm.onDropTargetHover(entering, true, droppedFiles.empty());
            if (res.emitIpc) {
                if (res.ipcHoverValue) ++ipcEnterCount;
                else ++ipcLeaveCount;
            }
        },
        [&]() {
            ++rejectCount;
            sm.onDropTargetRejectNonFile();
        });
    expect(target != nullptr, "Win32 E2E: creates real FileShelf IDropTarget");
    expect(SUCCEEDED(RegisterDragDrop(hwnd, target)), "Win32 E2E: RegisterDragDrop succeeds on real HWND");

    // 1. Non-file drag must be rejected with DROPEFFECT_NONE and zero hover IPC
    auto* nonFileData = new TestDataObject();
    DWORD effect = DROPEFFECT_COPY | DROPEFFECT_LINK;
    expect(SUCCEEDED(target->DragEnter(nonFileData, MK_LBUTTON, POINTL{520, 30}, &effect)),
           "Win32 E2E: non-file DragEnter returns S_OK");
    expect(effect == DROPEFFECT_NONE && rejectCount == 1 && ipcEnterCount == 0 && sm.sysDragRejected,
           "Win32 E2E: non-file drag rejected cleanly without hover IPC");
    nonFileData->Release();

    // Reset after mouse release
    sm.sysDragRejected = false;
    sm.topDragReady = true;

    // 2. Real CF_HDROP drag enter -> apply union HRGN across morph frames -> verify PtInRegion never collapses
    auto* fileData = new TestDataObject({realFile.wstring()});
    effect = DROPEFFECT_COPY | DROPEFFECT_LINK;
    expect(SUCCEEDED(target->DragEnter(fileData, MK_LBUTTON, POINTL{520, 40}, &effect)),
           "Win32 E2E: real CF_HDROP DragEnter returns S_OK");
    expect(effect == DROPEFFECT_COPY && ipcEnterCount == 1 && ipcLeaveCount == 0 && sm.shelfDragHover,
           "Win32 E2E: CF_HDROP DragEnter emits single shelfDragHover=1 IPC");

    const float morphWidths[] = {56.f, 180.f, 240.f, 340.f, 404.f};
    const float morphHeights[] = {5.f, 30.f, 42.f, 120.f, 168.f};
    for (size_t i = 0; i < 5; ++i) {
        const bool curTopReady = (i < 2);
        expect(drag_hotzone::shouldKeepExpandedDragRegion(curTopReady, sm.shelfDragHover),
               "Win32 E2E: drag region stays expanded during morph frame");

        drag_hotzone::DragRegionInput rin{};
        rin.canvasWidthDip = 840.f;
        rin.currentFrameWidthDip = morphWidths[i];
        rin.currentFrameHeightDip = morphHeights[i];
        rin.currentFramePosYDip = 14.f;
        rin.currentFrameRadiusDip = morphHeights[i] * 0.5f;
        rin.dpi = 96;
        rin.guardPx = 2;
        const auto uni = drag_hotzone::computeDragActiveUnionRegion(rin);

        HRGN r1 = gdi.createRoundRectRgn(uni.primary.left, uni.primary.top, uni.primary.right + 1, uni.primary.bottom + 1,
                                         uni.primary.diameter, uni.primary.diameter);
        HRGN r2 = gdi.createRoundRectRgn(uni.secondary.left, uni.secondary.top, uni.secondary.right + 1, uni.secondary.bottom + 1,
                                         uni.secondary.diameter, uni.secondary.diameter);
        expect(r1 != nullptr && r2 != nullptr, "Win32 E2E: creates real Win32 HRGN objects");
        gdi.combineRgn(r1, r1, r2, RGN_OR);
        gdi.deleteObject(r2);
        expect(SetWindowRgn(hwnd, r1, FALSE) != 0, "Win32 E2E: SetWindowRgn applies union HRGN to real HWND");

        HRGN activeRgn = gdi.createRectRgn(0, 0, 0, 0);
        const int rgnType = GetWindowRgn(hwnd, activeRgn);
        expect(rgnType != ERROR && rgnType != NULLREGION, "Win32 E2E: GetWindowRgn retrieves valid active region");
        expect(gdi.ptInRegion(activeRgn, 420, 8) != FALSE, "Win32 E2E: top catch zone y=8 is inside real HWND HRGN");
        expect(gdi.ptInRegion(activeRgn, 230, 90) != FALSE, "Win32 E2E: left catch zone y=90 is inside real HWND HRGN");
        expect(gdi.ptInRegion(activeRgn, 420, 165) != FALSE, "Win32 E2E: expanded shelf card y=165 is inside real HWND HRGN");
        gdi.deleteObject(activeRgn);

        effect = DROPEFFECT_COPY;
        expect(SUCCEEDED(target->DragOver(MK_LBUTTON, POINTL{520, 90}, &effect)) && effect == DROPEFFECT_COPY,
               "Win32 E2E: DragOver stays stable with DROPEFFECT_COPY");
    }
    expect(ipcEnterCount == 1 && ipcLeaveCount == 0, "Win32 E2E: zero IPC storm across all morph frames");

    // 3. Complete Drop -> single shelfDragHover=0, file staged, and HRGN cleanly collapses to compact pill
    effect = DROPEFFECT_COPY;
    expect(SUCCEEDED(target->Drop(fileData, 0, POINTL{520, 120}, &effect)), "Win32 E2E: Drop returns S_OK");
    expect(effect == DROPEFFECT_COPY && droppedFiles.size() == 1, "Win32 E2E: Drop delivers real local file path");
    expect(ipcEnterCount == 1 && ipcLeaveCount == 1 && !sm.shelfDragHover && !sm.topDragReady,
           "Win32 E2E: Drop emits shelfDragHover=0 exactly once and clears drag state");
    expect(!drag_hotzone::shouldKeepExpandedDragRegion(sm.topDragReady, sm.shelfDragHover),
           "Win32 E2E: expanded drag region turns off after Drop");

    // Apply compact pill region (220x42 at y=14..56) and verify catch-zone point y=110 is no longer blocking clicks
    HRGN compactRgn = gdi.createRoundRectRgn(310, 14, 531, 57, 42, 42);
    expect(compactRgn != nullptr && SetWindowRgn(hwnd, compactRgn, FALSE) != 0,
           "Win32 E2E: SetWindowRgn restores compact pill HRGN after Drop");
    HRGN postRgn = gdi.createRectRgn(0, 0, 0, 0);
    expect(GetWindowRgn(hwnd, postRgn) != ERROR, "Win32 E2E: GetWindowRgn succeeds after collapse");
    expect(gdi.ptInRegion(postRgn, 420, 110) == FALSE,
           "Win32 E2E: old catch zone y=110 is cleanly released after Drop");
    gdi.deleteObject(postRgn);

    fileData->Release();
    expect(SUCCEEDED(RevokeDragDrop(hwnd)), "Win32 E2E: RevokeDragDrop succeeds cleanly");
    target->Release();
    DestroyWindow(hwnd);
}

#endif // _WIN32

} // namespace

int main() {
    runDragHotzoneUnitTests();

#ifdef _WIN32
    HRESULT hr = OleInitialize(nullptr);
    expect(SUCCEEDED(hr), "OleInitialize succeeds");

    // 1. Path security validation: reject UNC, device paths, ADS, command injection, relative paths
    expect(!FileShelf::validateLocalPath(L"").ok, "rejects empty path");
    expect(!FileShelf::validateLocalPath(L"\\\\server\\share\\file.txt").ok, "rejects UNC path");
    expect(!FileShelf::validateLocalPath(L"//server/share/file.txt").ok, "rejects forward-slash UNC path");
    expect(!FileShelf::validateLocalPath(L"\\\\?\\UNC\\server\\share\\file.txt").ok, "rejects extended UNC path");
    expect(!FileShelf::validateLocalPath(L"\\\\.\\PhysicalDrive0").ok, "rejects device path");
    expect(!FileShelf::validateLocalPath(L"\\??\\C:\\Windows\\System32\\cmd.exe").ok, "rejects NT namespace path");
    expect(!FileShelf::validateLocalPath(L"C:\\temp\\doc.txt:evil.exe").ok, "rejects NTFS alternate data stream");
    expect(!FileShelf::validateLocalPath(L"C:\\temp\\doc.txt & calc.exe").ok, "rejects command injection &");
    expect(!FileShelf::validateLocalPath(L"C:\\temp\\doc.txt | whoami").ok, "rejects command injection pipe");
    expect(!FileShelf::validateLocalPath(L"ms-msdt:/id PCWDiagnostic").ok, "rejects URI scheme");
    expect(!FileShelf::validateLocalPath(L"relative\\file.txt").ok, "rejects relative path");

    // 2. Dangerous executable/script extension blocking
    expect(FileShelf::isDangerousExecutableExtension(L"C:\\Users\\a\\tool.exe"), "blocks .exe");
    expect(FileShelf::isDangerousExecutableExtension(L"C:\\Users\\a\\run.BAT"), "blocks .BAT case-insensitively");
    expect(FileShelf::isDangerousExecutableExtension(L"C:\\Users\\a\\script.ps1"), "blocks .ps1");
    expect(FileShelf::isDangerousExecutableExtension(L"C:\\Users\\a\\evil.vbs"), "blocks .vbs");
    expect(FileShelf::isDangerousExecutableExtension(L"C:\\Users\\a\\drop.lnk"), "blocks .lnk");
    expect(!FileShelf::isDangerousExecutableExtension(L"C:\\Users\\a\\notes.txt"), "allows .txt");
    expect(!FileShelf::isDangerousExecutableExtension(L"C:\\Users\\a\\photo.png"), "allows .png");

    // 3. Real local file staging, persistence, missing-file detection, and dangerous open rejection
    Path dir = makeTempDir(L"main");
    Path txtFile = dir / L"sample.txt";
    Path batFile = dir / L"danger.bat";
    {
        std::ofstream(txtFile) << "hello dotisle";
        std::ofstream(batFile) << "@echo off\n";
    }

    // Real Win32 HWND + IDropTarget + HRGN E2E verification before deleting txtFile
    runWin32RealProcessDragRegionE2E(txtFile);

    FileShelf shelf;
    shelf.load(dir, 10);
    expect(shelf.items().empty(), "clean shelf starts empty (zero fake entries)");

    Text txtId = shelf.addPath(txtFile.wstring());
    expect(!txtId.empty(), "adds real local txt file");
    expect(shelf.items().size() == 1, "shelf count is 1");
    expect(!shelf.items().front().missing, "staged file is present");

    Text batId = shelf.addPath(batFile.wstring());
    expect(!batId.empty(), "stages bat file for reveal/drag");
    bool blockedDangerousOpen = false;
    try {
        shelf.openItem(batId);
    } catch (const wchar_t*) {
        blockedDangerousOpen = true;
    }
    expect(blockedDangerousOpen, "openItem strictly blocks dangerous .bat execution");

    // Delete txt file on disk and verify honest missing-file detection
    std::filesystem::remove(txtFile);
    shelf.refreshAvailability();
    bool foundMissing = false;
    for (const auto& item : shelf.items()) {
        if (item.id == txtId) foundMissing = item.missing;
    }
    expect(foundMissing, "deleted file is honestly marked missing");

    bool rejectedMissingOpen = false;
    try {
        shelf.openItem(txtId);
    } catch (const wchar_t*) {
        rejectedMissingOpen = true;
    }
    expect(rejectedMissingOpen, "openItem rejects deleted/missing file");

    // Reload from disk and verify persistence
    FileShelf reloaded;
    reloaded.load(dir, 10);
    expect(reloaded.items().size() == 2, "persisted items reload cleanly");
    expect(reloaded.pruneMissing() == 1, "pruneMissing removes deleted txtFile and keeps batFile");
    expect(reloaded.items().size() == 1 && reloaded.items().front().id == batId, "batFile remains after pruneMissing");

    // Test copyToClipboard (CF_HDROP), pinned protection, cancel-drag safety, & MOVE/COPY autoClearAfterDrag
    reloaded.configure(10, 24, true);
    expect(reloaded.ttlHours() == 24 && reloaded.autoClearAfterDrag(), "configure updates ttlHours and autoClearAfterDrag");
    expect(reloaded.copyToClipboard(batId) == 1, "copyToClipboard writes CF_HDROP for existing file");
    expect(IsClipboardFormatAvailable(CF_HDROP) != FALSE, "system clipboard reports CF_HDROP available after copyToClipboard");

    // Cancelled drag (DRAGDROP_S_CANCEL or DROPEFFECT_NONE) must NOT clear item
    const auto cancelRes = reloaded.onDragCompleted(reloaded.collectDraggablePaths(batId), DROPEFFECT_MOVE, DRAGDROP_S_CANCEL);
    expect(cancelRes.removedCount == 0 && !cancelRes.changed() && reloaded.items().size() == 1,
           "cancelled drag never auto-clears shelf item");
    const auto noneRes = reloaded.onDragCompleted(reloaded.collectDraggablePaths(batId), DROPEFFECT_NONE, DRAGDROP_S_DROP);
    expect(noneRes.removedCount == 0 && !noneRes.changed() && reloaded.items().size() == 1,
           "DROPEFFECT_NONE never auto-clears shelf item");

    // Pinned item is protected from auto-clear, TTL expiration, and default clear()
    expect(reloaded.setPinned(batId, true), "pins batId on shelf");
    const auto pinnedMovePresent = reloaded.onDragCompleted(reloaded.collectDraggablePaths(batId), DROPEFFECT_MOVE, DRAGDROP_S_DROP);
    expect(pinnedMovePresent.removedCount == 0 && reloaded.items().size() == 1,
           "pinned item is protected from post-drag auto-clear on MOVE");
    const int64_t pinnedFutureSec = reloaded.items().front().addedAtEpoch + 48LL * 3600LL;
    expect(reloaded.pruneExpired(pinnedFutureSec) == 0 && reloaded.items().size() == 1,
           "pinned item is protected from TTL expiration");
    reloaded.clear(false);
    expect(reloaded.items().size() == 1 && reloaded.items().front().pinned,
           "clear(false) protects pinned item");

    // DROPEFFECT_MOVE when autoClearAfterDrag == false (default) or item is pinned:
    // if the source file was actually moved away, onDragCompleted must report availabilityChanged == true
    // so Model::input() triggers publish(false) and never leaves UI/IPC stale.
    {
        Path movedDefaultFile = dir / L"moved-default.txt";
        {
            std::ofstream(movedDefaultFile) << "will be moved away";
        }
        FileShelf defaultShelf;
        defaultShelf.load(dir, 10, 0, false); // autoClearAfterDrag == false (default)
        Text movedId = defaultShelf.addPath(movedDefaultFile.wstring());
        expect(!movedId.empty(), "adds file to default-mode shelf");
        std::filesystem::remove(movedDefaultFile);
        const auto moveRes = defaultShelf.onDragCompleted({movedDefaultFile.wstring()}, DROPEFFECT_MOVE, DRAGDROP_S_DROP);
        expect(moveRes.removedCount == 0 && moveRes.availabilityChanged && moveRes.changed(),
               "DROPEFFECT_MOVE in default mode reports availabilityChanged=true when moved file disappears");
        bool markedMissing = false;
        for (const auto& item : defaultShelf.items()) {
            if (item.id == movedId) markedMissing = item.missing;
        }
        expect(markedMissing, "moved file in default mode is marked missing after onDragCompleted");

        // Also verify pinned item with autoClearAfterDrag == true reports availabilityChanged == true
        Path movedPinnedFile = dir / L"moved-pinned.txt";
        {
            std::ofstream(movedPinnedFile) << "pinned file moved away";
        }
        defaultShelf.configure(10, 0, true);
        Text movedPinnedId = defaultShelf.addPath(movedPinnedFile.wstring());
        expect(defaultShelf.setPinned(movedPinnedId, true), "pins movedPinnedId");
        std::filesystem::remove(movedPinnedFile);
        const auto pinnedMoveRes = defaultShelf.onDragCompleted({movedPinnedFile.wstring()}, DROPEFFECT_MOVE, DRAGDROP_S_DROP);
        expect(pinnedMoveRes.removedCount == 0 && pinnedMoveRes.availabilityChanged && pinnedMoveRes.changed(),
               "DROPEFFECT_MOVE on pinned item reports availabilityChanged=true when moved file disappears");

        // Also verify Explorer optimized move (DoDragDrop outEffect == DROPEFFECT_NONE while
        // CFSTR_PERFORMEDDROPEFFECT == DROPEFFECT_MOVE): refreshes availability in default mode,
        // protects pinned items, and auto-clears unpinned items when autoClearAfterDrag == true.
        Path optMoveDefaultFile = dir / L"opt-move-default.txt";
        {
            std::ofstream(optMoveDefaultFile) << "explorer optimized move default";
        }
        defaultShelf.configure(10, 0, false);
        Text optMoveDefaultId = defaultShelf.addPath(optMoveDefaultFile.wstring());
        expect(!optMoveDefaultId.empty(), "adds optMoveDefaultFile to shelf");
        std::filesystem::remove(optMoveDefaultFile);
        const auto optMoveDefaultRes = defaultShelf.onDragCompleted(
            {optMoveDefaultFile.wstring()}, DROPEFFECT_NONE, DRAGDROP_S_DROP, DROPEFFECT_MOVE);
        expect(optMoveDefaultRes.removedCount == 0 && optMoveDefaultRes.availabilityChanged && optMoveDefaultRes.changed(),
               "optimized move (outEffect=NONE, performedEffect=MOVE) refreshes availability in default mode");

        Path optMovePinnedFile = dir / L"opt-move-pinned.txt";
        Path optMoveNormalFile = dir / L"opt-move-normal.txt";
        {
            std::ofstream(optMovePinnedFile) << "explorer optimized move pinned";
            std::ofstream(optMoveNormalFile) << "explorer optimized move normal";
        }
        defaultShelf.configure(10, 0, true);
        Text optMovePinnedId = defaultShelf.addPath(optMovePinnedFile.wstring());
        Text optMoveNormalId = defaultShelf.addPath(optMoveNormalFile.wstring());
        expect(defaultShelf.setPinned(optMovePinnedId, true), "pins optMovePinnedId");
        std::filesystem::remove(optMovePinnedFile);
        std::filesystem::remove(optMoveNormalFile);
        const auto optMoveAutoRes = defaultShelf.onDragCompleted(
            {optMovePinnedFile.wstring(), optMoveNormalFile.wstring()},
            DROPEFFECT_NONE, DRAGDROP_S_DROP, DROPEFFECT_MOVE);
        expect(optMoveAutoRes.removedCount == 1 && optMoveAutoRes.availabilityChanged && optMoveAutoRes.changed(),
               "optimized move auto-clears unpinned item, protects pinned item, and refreshes pinned missing state");
        bool optNormalGone = true;
        bool optPinnedMissing = false;
        for (const auto& item : defaultShelf.items()) {
            if (item.id == optMoveNormalId) optNormalGone = false;
            if (item.id == optMovePinnedId) optPinnedMissing = item.missing && item.pinned;
        }
        expect(optNormalGone && optPinnedMissing,
               "optimized move removed unpinned entry and kept pinned entry marked missing");
    }

    // All-pinned full shelf MUST reject new unpinned additions instead of inserting & evicting (no ghost ID)
    {
        Path fullDir = makeTempDir(L"allpinned");
        FileShelf fullShelf;
        fullShelf.load(fullDir, FileShelf::kMinItems); // capacity = 5
        std::vector<Text> pinnedIds;
        for (unsigned i = 0; i < FileShelf::kMinItems; ++i) {
            Path f = fullDir / (L"pin-" + std::to_wstring(i) + L".txt");
            std::ofstream(f) << "pinned-" << i;
            Text id = fullShelf.addPath(f.wstring());
            expect(!id.empty() && fullShelf.setPinned(id, true), "adds and pins shelf slot");
            pinnedIds.push_back(id);
        }
        Path extraFile = fullDir / L"extra-overflow.txt";
        {
            std::ofstream(extraFile) << "must be rejected";
        }
        bool rejectedFullPinned = false;
        try {
            (void)fullShelf.addPath(extraFile.wstring());
        } catch (const wchar_t*) {
            rejectedFullPinned = true;
        }
        expect(rejectedFullPinned, "all-pinned full shelf refuses addPath without returning a ghost ID");
        expect(fullShelf.items().size() == FileShelf::kMinItems, "all-pinned full shelf keeps exact capacity");
        expect(fullShelf.addPaths({extraFile.wstring()}) == 0, "addPaths returns 0 when all slots are pinned");
        for (const auto& pid : pinnedIds) {
            bool found = false;
            for (const auto& item : fullShelf.items()) {
                if (item.id == pid && item.pinned) found = true;
            }
            expect(found, "existing pinned items remain intact after rejected overflow addPath");
        }
        std::error_code cleanEc;
        std::filesystem::remove_all(fullDir, cleanEc);
    }

    // Unpin -> MOVE auto-clear succeeds
    expect(reloaded.setPinned(batId, false), "unpins batId");
    const auto unpinnedMoveRes = reloaded.onDragCompleted(reloaded.collectDraggablePaths(batId), DROPEFFECT_MOVE, DRAGDROP_S_DROP);
    expect(unpinnedMoveRes.removedCount == 1 && unpinnedMoveRes.changed() && reloaded.items().empty(),
           "onDragCompleted auto-clears unpinned item on DROPEFFECT_MOVE");

    // Test pruneExpired with future timestamp
    Text batId2 = reloaded.addPath(batFile.wstring());
    expect(!batId2.empty(), "re-adds batFile for TTL test");
    const int64_t futureSec = reloaded.items().front().addedAtEpoch + 25LL * 3600LL;
    expect(reloaded.pruneExpired(futureSec) == 1 && reloaded.items().empty(), "pruneExpired removes item past ttlHours");

    reloaded.clear(true);
    expect(reloaded.items().empty(), "clear(true) empties shelf");

    // 4. Corrupted file_shelf.json must be preserved byte-for-byte and block overwrites
    Path corruptDir = makeTempDir(L"corrupt");
    Path corruptFile = corruptDir / L"file_shelf.json";
    const std::string corruptPayload = "[{\"id\":\"sh-1\", CORRUPT_JSON";
    {
        std::ofstream(corruptFile, std::ios::binary) << corruptPayload;
    }
    FileShelf broken;
    broken.load(corruptDir, 10);
    expect(!broken.error().empty(), "corrupted file_shelf.json sets store error");
    bool blockedWrite = false;
    try {
        broken.clear();
    } catch (const wchar_t*) {
        blockedWrite = true;
    }
    expect(blockedWrite, "corrupted shelf refuses overwrite");
    std::ifstream verifyCorrupt(corruptFile, std::ios::binary);
    std::string afterBytes((std::istreambuf_iterator<char>(verifyCorrupt)), std::istreambuf_iterator<char>());
    expect(afterBytes == corruptPayload, "corrupted file_shelf.json preserved byte-for-byte");

    // 5. OLE IDropTarget COM lifecycle sanity check
    IDropTarget* target = FileShelf::createDropTarget([](std::vector<Text>) {});
    expect(target != nullptr, "createDropTarget returns valid IDropTarget");
    IDropTarget* qiTarget = nullptr;
    expect(SUCCEEDED(target->QueryInterface(IID_IDropTarget, reinterpret_cast<void**>(&qiTarget))) && qiTarget == target, "IDropTarget QueryInterface succeeds");
    qiTarget->Release();
    target->Release();

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::remove_all(corruptDir, ec);
    OleUninitialize();
#endif // _WIN32

    std::printf("file_shelf_test: ALL PASS (%d checks)\n", g_checksPassed);
    return 0;
}
