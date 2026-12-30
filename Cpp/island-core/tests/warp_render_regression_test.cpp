#include "warp_pixel_check.h"
#include "render_lifecycle.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#ifdef _WIN32
#include "expanded_dock_geometry_core.h"
#include "renderer.h"
#include "morph.h"
#include "settings_merge.h"
#include <objbase.h>
#include <windows.h>
#include <wincodec.h>
#endif

namespace wp = island::warp_pixel;

namespace {

int g_passed = 0;

void checkImpl(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL at %s:%d: %s\n", __FILE__, line, expr);
        std::fflush(stderr);
        std::abort();
    }
}

#define CHECK(expr) checkImpl((expr), #expr, __LINE__)

void testPortablePixelEvaluator() {
    // 1. All-zero blank buffer must fail nonBlank / hasOpaqueCore / hasColorDetail
    {
        const uint32_t w = 120, h = 60;
        std::vector<uint8_t> blank(static_cast<std::size_t>(w) * h * 4u, 0u);
        const auto res = wp::evaluateRenderedSurface(blank, w, h, wp::PixelRegion{20, 10, 80, 40}, 64u);
        CHECK(!res.nonBlank);
        CHECK(!res.hasOpaqueCore);
        CHECK(!res.hasColorDetail);
        CHECK(res.cornersTransparent);
    }

    // 2. Non-zero RGB with alpha == 0 must still be treated as blank
    {
        const uint32_t w = 64, h = 64;
        std::vector<uint8_t> transparent(static_cast<std::size_t>(w) * h * 4u, 0u);
        for (std::size_t i = 0; i < transparent.size(); i += 4u) {
            transparent[i + 0] = 200u;
            transparent[i + 1] = 180u;
            transparent[i + 2] = 160u;
            transparent[i + 3] = 0u;
        }
        const auto res = wp::evaluateRenderedSurface(transparent, w, h, wp::PixelRegion{8, 8, 48, 48}, 32u);
        CHECK(!res.nonBlank);
        CHECK(!res.hasOpaqueCore);
        CHECK(!res.hasColorDetail);
    }

    // 3. Valid centered opaque capsule with color detail and transparent corners passes
    {
        const uint32_t w = 160, h = 80;
        std::vector<uint8_t> buf(static_cast<std::size_t>(w) * h * 4u, 0u);
        for (uint32_t y = 16; y < 64; ++y) {
            for (uint32_t x = 24; x < 136; ++x) {
                const std::size_t idx = (static_cast<std::size_t>(y) * w + x) * 4u;
                buf[idx + 0] = static_cast<uint8_t>(40u + (x % 90u));
                buf[idx + 1] = static_cast<uint8_t>(60u + (y % 60u));
                buf[idx + 2] = static_cast<uint8_t>(90u + ((x + y) % 80u));
                buf[idx + 3] = 240u;
            }
        }
        const auto res = wp::evaluateRenderedSurface(buf, w, h, wp::PixelRegion{24, 16, 112, 48}, 64u);
        CHECK(res.nonBlank);
        CHECK(res.hasOpaqueCore);
        CHECK(res.hasColorDetail);
        CHECK(res.cornersTransparent);
        CHECK(res.focus.lumaVariance > 1.0);
    }

    // 4. Opaque corner must fail cornersTransparent
    {
        const uint32_t w = 64, h = 64;
        std::vector<uint8_t> buf(static_cast<std::size_t>(w) * h * 4u, 255u);
        const auto res = wp::evaluateRenderedSurface(buf, w, h, wp::PixelRegion{8, 8, 48, 48}, 32u);
        CHECK(res.nonBlank);
        CHECK(!res.cornersTransparent);
    }

    // 5. DPI physical pixel expectations for 96 / 144 / 192
    CHECK(wp::expectedPhysicalPixels(840.f, 96u) == 840u);
    CHECK(wp::expectedPhysicalPixels(260.f, 96u) == 260u);
    CHECK(wp::expectedPhysicalPixels(840.f, 144u) == 1260u);
    CHECK(wp::expectedPhysicalPixels(260.f, 144u) == 390u);
    CHECK(wp::expectedPhysicalPixels(840.f, 192u) == 1680u);
    CHECK(wp::expectedPhysicalPixels(260.f, 192u) == 520u);
    ++g_passed;
}

#ifdef _WIN32

struct ComScope {
    HRESULT hr = E_FAIL;
    ComScope() : hr(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {}
    ~ComScope() {
        if (SUCCEEDED(hr)) CoUninitialize();
    }
};

std::shared_ptr<island::Activity> makeActivityForCard(island::Card card, const std::wstring& dockMode) {
    auto act = std::make_shared<island::Activity>();
    act->card = card;
    act->dockMode = dockMode;
    act->enabled = true;
    act->running = true;
    act->animation = true;
    act->classicMaterial = L"SmokedCrystal";
    act->islandMaterial = L"SmokedCrystal";
    act->miniMaterial = L"SmokedCrystal";
    act->popupMaterial = L"SmokedCrystal";
    act->seedColor = 0x5BA8FFu;
    act->lyricColor = 0xDDF6FFu;
    act->expandedTextColor = 0xFFFFFFu;
    act->expandedComponentColor = 0xA9E6CDu;

    if (dockMode == L"Taskbar") {
        act->taskbar.enabled = true;
        act->taskbar.alwaysShow = true;
        act->taskbar.showPlayerBadge = true;
    } else if (dockMode == L"Side") {
        act->sideDock.edge = L"Left";
        act->sideDock.yRatio = 0.45;
    }

    switch (card) {
        case island::Card::music:
            act->id = L"music";
            act->title = L"Nocturne";
            act->detail = L"Jay Chou";
            act->primary = L"Playing lyrics line one";
            act->secondary = L"Translation line two";
            act->progress = 0.42f;
            break;
        case island::Card::timer:
            act->id = L"timer-1";
            act->title = L"Focus Session";
            act->detail = L"Round 1 / 4";
            act->value = L"24:30";
            act->progress = 0.38f;
            break;
        case island::Card::todo:
            act->id = L"todo";
            act->title = L"Today Tasks";
            act->detail = L"2 remaining";
            act->todoDoneCount = 1;
            act->todoTotalCount = 3;
            act->todoRows = {
                {L"t1", L"Verify WARP render pipeline", L"14:00"},
                {L"t2", L"Run IPC parity contract suite", L"16:30"},
            };
            break;
        case island::Card::clock:
            act->id = L"clock";
            act->title = L"12:34";
            act->detail = L"Dec 25 Thu";
            act->residentClock = L"12:34";
            act->residentDate = L"12/25";
            act->residentCpu = 28;
            act->residentMem = 54;
            break;
        case island::Card::notice:
            act->id = L"notice-1";
            act->title = L"Build Succeeded";
            act->detail = L"All regression checks passed";
            act->displayProgress = 0.75f;
            break;
        case island::Card::quota:
            act->id = L"quota";
            act->title = L"AI Quota";
            act->detail = L"2 active sources";
            act->quotaRows = {
                {L"codex", L"Codex Pro", L"Plus", L"OK", L"5h 42%", 42.f, 68.f, 42.f, {}},
                {L"claude", L"Claude Team", L"Pro", L"OK", L"5h 21%", 21.f, 35.f, 21.f, {}},
            };
            break;
        case island::Card::calendar:
            act->id = L"calendar-1";
            act->title = L"Architecture Review";
            act->detail = L"Core rendering and IPC sync";
            act->calendarRange = L"14:00 - 15:00";
            act->calendarLocation = L"Room A";
            act->calendarOngoing = true;
            break;
        case island::Card::extension:
            act->id = L"ext-demo";
            act->title = L"Extension Card";
            act->detail = L"Plugin status active";
            act->blocks = {
                {L"text", L"Pipeline healthy", L"Status", 0.f},
                {L"progress", L"78%", L"Completion", 0.78f},
            };
            act->buttons = {
                {L"refresh", L"Refresh", true},
                {L"open", L"Open", true},
            };
            break;
    }
    return act;
}

island::Frame makeFrameForMode(const std::shared_ptr<island::Activity>& act,
                               const std::wstring& dockMode,
                               wp::PixelRegion& outFocusDip) {
    island::Frame frame{};
    frame.activity = act;
    frame.playing = true;
    frame.progress = 0.42f;
    frame.duration = 216.f;
    frame.age = 0.5f;

    if (act->card == island::Card::music) {
        auto live = std::make_shared<island::Playback>();
        live->title = act->title;
        live->artist = act->detail;
        live->line = act->primary;
        live->translation = act->secondary;
        live->playing = true;
        live->ready = true;
        live->duration = 216.0;
        live->position = 90.0;
        frame.live = live;
    }

    if (dockMode == L"Side") {
        frame.sideDock = true;
        frame.sideRight = false;
        frame.sideExpanded = true;
        frame.sideExpandMix = 1.f;
        frame.sideCapsule = {0.f, 46.f, 36.f, 168.f};
        frame.sideCard = {12.f, 40.f, 360.f, 160.f};
        frame.sideMorphBox = frame.sideCard;
        frame.sideMorphRadius = 24.f;
        frame.width = 360.f;
        frame.height = 160.f;
        frame.radius = 24.f;
        outFocusDip = wp::PixelRegion{12u, 40u, 360u, 160u};
    } else if (dockMode == L"Taskbar") {
        frame.taskbar = true;
        frame.taskbarExpanded = true;
        frame.taskbarCapsule = {260.f, 212.f, 320.f, 40.f};
        frame.taskbarCard = {220.f, 40.f, 400.f, 160.f};
        frame.width = 400.f;
        frame.height = 160.f;
        frame.radius = 24.f;
        outFocusDip = wp::PixelRegion{220u, 40u, 400u, 212u};
    } else {
        frame.width = 400.f;
        frame.height = 148.f;
        frame.radius = 28.f;
        frame.posY = island::top;
        frame.classicAlpha = 1.f;
        frame.cardAlpha = 1.f;
        const uint32_t leftDip = static_cast<uint32_t>((island::canvasWidth - frame.width) * 0.5f);
        outFocusDip = wp::PixelRegion{leftDip, static_cast<uint32_t>(island::top), 400u, 148u};
    }
    return frame;
}

wp::PixelRegion scaleFocusRegion(wp::PixelRegion dip, UINT dpi, UINT surfaceW, UINT surfaceH) {
    const double scale = static_cast<double>(dpi) / 96.0;
    const uint32_t x = static_cast<uint32_t>(std::floor(dip.x * scale));
    const uint32_t y = static_cast<uint32_t>(std::floor(dip.y * scale));
    const uint32_t w = static_cast<uint32_t>(std::ceil(dip.width * scale));
    const uint32_t h = static_cast<uint32_t>(std::ceil(dip.height * scale));
    wp::PixelRegion out{};
    out.x = x < surfaceW ? x : 0u;
    out.y = y < surfaceH ? y : 0u;
    out.width = (out.x + w <= surfaceW) ? w : (surfaceW - out.x);
    out.height = (out.y + h <= surfaceH) ? h : (surfaceH - out.y);
    return out;
}

void testWarpOffscreenCardAndDockMatrix() {
    const island::Card cards[] = {
        island::Card::music,
        island::Card::timer,
        island::Card::todo,
        island::Card::clock,
        island::Card::notice,
        island::Card::quota,
        island::Card::calendar,
        island::Card::extension,
    };
    const std::wstring dockModes[] = {L"Top", L"Side", L"Taskbar"};

    island::Renderer renderer;
    for (island::Card card : cards) {
        for (const auto& dockMode : dockModes) {
            auto act = makeActivityForCard(card, dockMode);
            wp::PixelRegion focusDip{};
            auto frame = makeFrameForMode(act, dockMode, focusDip);

            const auto pixels = renderer.renderOffscreenWarp(frame, 96u, island::canvasWidth, island::canvasHeight);
            CHECK(pixels.usingWarp);
            CHECK(pixels.width == wp::expectedPhysicalPixels(island::canvasWidth, 96u));
            CHECK(pixels.height == wp::expectedPhysicalPixels(island::canvasHeight, 96u));
            CHECK(pixels.bgra.size() == static_cast<std::size_t>(pixels.width) * pixels.height * 4u);

            const auto focusPx = scaleFocusRegion(focusDip, 96u, pixels.width, pixels.height);
            const auto checkRes = wp::evaluateRenderedSurface(pixels.bgra, pixels.width, pixels.height, focusPx, 64u);
            if (!checkRes.nonBlank || !checkRes.hasOpaqueCore || !checkRes.hasColorDetail) {
                std::fprintf(stderr,
                             "WARP card=%d dock=%ls failed: nonBlank=%d core=%d color=%d fullNonTrans=%llu focusNonTrans=%llu maxA=%u maxCh=%u\n",
                             static_cast<int>(card),
                             dockMode.c_str(),
                             checkRes.nonBlank ? 1 : 0,
                             checkRes.hasOpaqueCore ? 1 : 0,
                             checkRes.hasColorDetail ? 1 : 0,
                             static_cast<unsigned long long>(checkRes.full.nonTransparentPixels),
                             static_cast<unsigned long long>(checkRes.focus.nonTransparentPixels),
                             static_cast<unsigned>(checkRes.focus.maxAlpha),
                             static_cast<unsigned>(checkRes.focus.maxChannel));
            }
            CHECK(checkRes.nonBlank);
            CHECK(checkRes.hasOpaqueCore);
            CHECK(checkRes.hasColorDetail);
            CHECK(checkRes.cornersTransparent);
        }
    }

    std::vector<std::vector<uint8_t>> cardFrames;
    for (island::Card card : cards) {
        auto act = makeActivityForCard(card, L"Top");
        wp::PixelRegion focusDip{};
        auto frame = makeFrameForMode(act, L"Top", focusDip);
        const auto pixels = renderer.renderOffscreenWarp(frame, 96u, island::canvasWidth, island::canvasHeight);
        CHECK(pixels.usingWarp);
        cardFrames.push_back(pixels.bgra);
    }
    for (std::size_t i = 0; i < cardFrames.size(); ++i) {
        for (std::size_t j = i + 1; j < cardFrames.size(); ++j) {
            CHECK(cardFrames[i] != cardFrames[j]);
        }
    }
    ++g_passed;
}

void testSoftRim() {
    using namespace island;
    Renderer renderer;
    for (int variant : {0, 1, 2}) {
        auto act = makeActivityForCard(variant == 1 ? Card::timer : Card::music, L"Top");
        act->animation = false; // lock pulse for a reproducible upper bound
        act->running = true;
        act->timerGlow = act->musicGlow = act->updateGlow = false;
        wp::PixelRegion focus{};
        auto frame = makeFrameForMode(act, L"Top", focus);
        frame.width = 250.f;
        frame.height = 42.f;
        frame.radius = 21.f;
        const auto off = renderer.renderOffscreenWarp(frame, 192u);
        act->musicGlow = variant == 0;
        act->timerGlow = variant == 1;
        act->updateGlow = variant == 2;
        const auto on = renderer.renderOffscreenWarp(frame, 192u);
        int peak = 0, reach = 0, chroma = 0;
        const int bottom = int(2*(frame.posY+frame.height));
        for (int d = 0; d < 26; ++d) {
            const auto p = ((bottom+d)*on.width+on.width/2)*4;
            CHECK(p+3 < on.bgra.size());
            int delta = int(on.bgra[p+3])-int(off.bgra[p+3]);
            peak = std::max(peak, delta);
            if (delta > 0) reach = d+1;
            if (delta > 0) chroma = std::max(chroma, std::abs(int(on.bgra[p])-int(on.bgra[p+2])));
        }
        std::printf("rim %d: max alpha delta=%d/255, reach=%.1f DIP, blue-red=%d\n", variant, peak, reach*.5, chroma);
        CHECK(peak >= 24 && peak <= 220);
        CHECK(reach > 0 && reach <= 26);
    }
    ++g_passed;
}

void testWordMotion() {
    using namespace island;
    using Mode = Activity::WordMotion;
    Renderer renderer;
    for (bool compact : {true,false}) {
        wp::PixelRegion focus{};
        auto act = makeActivityForCard(Card::music,L"Top");
        act->animation = true;
        act->persistent.reducedMotion = false;
        act->wordHighlight = false;
        act->primary = L"山海之间有一座岛";
        act->secondary = L"晚霞";
        auto before = makeFrameForMode(act,L"Top",focus);
        if (compact) { before.width=278.f; before.height=42.f; before.radius=21.f; }
        auto timed = [&](unsigned i) {
            auto data = std::make_shared<Playback>(*before.live);
            data->wordStart = i;
            data->wordEnd = i+1;
            data->wordDuration = .48;
            return data;
        };
        before.live = timed(2);
        auto after = before;
        after.live = timed(3);
        auto sample = [&](float fraction, float when=1.51f) {
            after.wordFraction = fraction;
            const auto b = renderer.renderLyricTransitionWarp(before,after,when,144,1.3f);
            const auto box = scaleFocusRegion({uint32_t((canvasWidth-before.width)/2+78),uint32_t(top),
                145u,compact ? 42u : 60u},144,b.width,b.height);
            std::vector<uint8_t> out;
            for (auto y=box.y; y<box.y+box.height; ++y) {
                const auto p = (y*b.width+box.x)*4;
                out.insert(out.end(),b.bgra.begin()+p,b.bgra.begin()+p+box.width*4);
            }
            return out;
        };
        const auto still = sample(.34f);
        CHECK(still == sample(.77f));
        std::vector<std::vector<uint8_t>> seen;
        for (auto mode : {Mode::Bounce,Mode::Wave,Mode::Pop,Mode::Flip,Mode::Swing,Mode::Glow,Mode::Stretch,Mode::Kick,Mode::Tilt,Mode::Squeeze,Mode::Drop,Mode::Shake}) {
            act->wordMotion = mode;
            auto mid = sample(.34f);
            CHECK(mid != still);
            CHECK(mid != sample(.83f));
            for (const auto& other : seen) CHECK(mid!=other);
            seen.push_back(mid);
            CHECK(sample(1.f)==still);
            act->persistent.reducedMotion = true;
            CHECK(sample(.34f)==still);
            act->persistent.reducedMotion = false;
        }
        for (auto mode:{Mode::Typewriter,Mode::JumpIn,Mode::WipeIn,Mode::FadeIn}) {
            act->wordMotion=mode;
            const auto mid=sample(.24f);
            CHECK(mid!=still);
            for (const auto& distinct:seen) CHECK(mid!=distinct);
            seen.push_back(mid);
            if (mode==Mode::Typewriter) {
                after.live=timed(5);
                CHECK(sample(.24f)!=mid);
                CHECK(sample(.83f)==sample(.24f));
                after.live=timed(3);
            } else CHECK(mid!=sample(.83f));
            act->persistent.reducedMotion=true;
            CHECK(sample(.34f)==still);
            act->persistent.reducedMotion=false;
        }
        act->wordMotion = Mode::None;
        act->lyricEmoji = true;
        CHECK(sample(.34f)!=still);
        CHECK(sample(.34f,2.1f)==still);
        after.live=before.live;
        CHECK(sample(.34f)==still);
        act->lyricEmoji = false;
        act->wordMotion = Mode::Bounce;
        after.live=std::make_shared<Playback>(*makeFrameForMode(act,L"Top",focus).live);
        CHECK(sample(.34f)==still);
        std::printf("same-line %s: %zu distinct glyph motions; word-triggered emoji and untimed fallback passed\n", compact?"compact":"expanded",seen.size());
    }
    ++g_passed;
}

void testLyricParticles() {
    using namespace island;
    Renderer renderer;
    for (bool compact : {true, false}) {
        wp::PixelRegion focus{};
        auto act = makeActivityForCard(Card::music,L"Top");
        act->animation = true;
        act->persistent.reducedMotion = false;
        act->primary = L"山海之间有一座岛";
        act->secondary.clear();
        auto before = makeFrameForMode(act,L"Top",focus);
        if (compact) { before.width=278.f; before.height=42.f; before.radius=21.f; }
        act->primary = L"暮色沿着海岸亮起";
        auto after = before;
        after.live = makeFrameForMode(act,L"Top",focus).live;
        auto sample = [&](float seconds) {
            auto buf = renderer.renderLyricTransitionWarp(before,after,seconds,192);
            CHECK(buf.usingWarp);
            const auto box = scaleFocusRegion({uint32_t((canvasWidth-before.width)/2+76),uint32_t(top),
                compact ? 162u : 232u, compact ? 42u : 60u},192,buf.width,buf.height);
            std::vector<uint8_t> region;
            for (auto y=box.y; y<box.y+box.height; ++y) {
                const auto offset = (y*buf.width+box.x)*4;
                region.insert(region.end(),buf.bgra.begin()+offset,buf.bgra.begin()+offset+box.width*4);
            }
            return region;
        };
        const auto still = sample(.39f);
        std::vector<std::vector<uint8_t>> seen;
        for (auto flag : {&Activity::lyricEmoji, &Activity::lyricSnow, &Activity::lyricPetals, &Activity::lyricStars}) {
            (*act).*flag = true;
            const auto pixels = sample(.39f);
            CHECK(act->lyricEmoji ? (pixels!=still && pixels!=sample(.61f)) : pixels==still);
            if (act->lyricEmoji) seen.push_back(pixels);
            if (act->lyricEmoji) {
                size_t warm = 0;
                for (size_t k=0;k+3<pixels.size();k+=4) {
                    if (pixels[k+2]>pixels[k]+70 && pixels[k+2]>160 && pixels[k]!=still[k]) ++warm;
                }
                std::printf("emoji %s: %zu colored pixels\n",compact ? "compact" : "expanded",warm);
                CHECK(warm > 30);
                CHECK(sample(1.25f)==still);
            }
            (*act).*flag = false;
        }
        act->lyricEmoji = act->lyricSnow = act->lyricPetals = act->lyricStars = true;
        const auto combined = sample(.39f);
        CHECK(seen.size()==1 && combined==seen.front());
        act->persistent.reducedMotion = true;
        CHECK(sample(.39f)==still);
        act->persistent.reducedMotion = false;
        act->animation = false;
        CHECK(sample(.39f)==still);
        act->animation = true;
        before.playing = after.playing = false;
        const auto paused = sample(.39f);
        act->lyricEmoji = act->lyricSnow = act->lyricPetals = act->lyricStars = false;
        CHECK(sample(.39f)==paused);
    }
    // Same text, same phase and particle age; only the active glyph moves.
    for (bool compact : {true,false}) {
        wp::PixelRegion focus{};
        auto act=makeActivityForCard(Card::music,L"Top");
        act->animation=true;
        act->persistent.reducedMotion=false;
        act->wordHighlight=false;
        act->primary=L"山海之间有一座岛";
        act->secondary.clear();
        auto before=makeFrameForMode(act,L"Top",focus);
        if (compact) { before.width=278.f; before.height=42.f; before.radius=21.f; }
        auto after=before;
        auto sample=[&](unsigned index,float at=.46f) {
            auto word=std::make_shared<Playback>(*before.live);
            word->wordStart=index; word->wordEnd=index+1; word->wordDuration=.45;
            after.live=word;
            after.wordFraction=.28f;
            return renderer.renderLyricTransitionWarp(before,after,at,144,.30f);
        };
        const auto base=sample(1);
        for (auto flag:{&Activity::lyricSnow,&Activity::lyricPetals,&Activity::lyricStars}) {
            (*act).*flag=true;
            auto center=[&](const OffscreenPixelBuffer& image) {
                size_t total=0,count=0;
                const auto box=scaleFocusRegion({uint32_t((canvasWidth-before.width)/2+64),uint32_t(top),180u,compact?42u:60u},144,base.width,base.height);
                for (auto y=box.y;y<box.y+box.height;++y) for (auto x=box.x;x<box.x+box.width;++x) {
                    const size_t at=(size_t(y)*base.width+x)*4;
                    if (std::abs(int(base.bgra[at])-int(image.bgra[at]))+std::abs(int(base.bgra[at+1])-int(image.bgra[at+1]))+
                        std::abs(int(base.bgra[at+2])-int(image.bgra[at+2]))>30) { total+=x; ++count; }
                }
                CHECK(count>12);
                return double(total)/double(count);
            };
            const auto x1=center(sample(1)),x2=center(sample(5));
            CHECK(x2-x1>35.);
            CHECK(sample(1,1.30f).bgra==base.bgra);
            std::printf("%s particle anchor moved %.1f px on the same line\n",compact?"compact":"expanded",x2-x1);
            (*act).*flag=false;
        }
    }
    ++g_passed;
}

void testLongWordMotion() {
    using namespace island;
    wp::PixelRegion focus{};
    auto act=makeActivityForCard(Card::music,L"Top");
    act->animation=true;
    act->wordHighlight=false;
    act->primary=L"山海之间有一座岛晚灯沿着石阶一盏盏亮起风轻轻推开木窗";
    act->secondary=L"窗外是归航的灯";
    auto f=makeFrameForMode(act,L"Top",focus);
    auto live=std::make_shared<Playback>(*f.live);
    live->wordStart=22; live->wordEnd=23; live->wordDuration=.62;
    f.live=live;
    f.wordFraction=.38f;
    Renderer renderer;
    for (bool compact:{true,false}) {
        const auto original=f;
        if (compact) { f.width=242; f.height=42; f.radius=21; }
        act->wordMotion=Activity::WordMotion::Bounce;
        const auto still=renderer.renderLyricTransitionWarp(f,f,.41f,144).bgra;
        f.wordFraction=.76f;
        const auto moved=renderer.renderLyricTransitionWarp(f,f,.41f,144).bgra;
        CHECK(moved!=still);
        auto glyphs=[&] {
            const auto b=renderer.renderLyricTransitionWarp(f,f,.41f,144);
            const auto box=scaleFocusRegion({uint32_t((canvasWidth-f.width)/2+70),uint32_t(top+3),compact?111u:213u,compact?34u:38u},144,b.width,b.height);
            std::vector<uint8_t> out;
            for (auto y=box.y;y<box.y+box.height;++y) {
                const auto p=(y*b.width+box.x)*4;
                out.insert(out.end(),b.bgra.begin()+p,b.bgra.begin()+p+box.width*4);
            }
            return out;
        };
        act->wordMotion=Activity::WordMotion::Typewriter;
        const auto revealed=glyphs();
        f.playing=false;
        CHECK(glyphs()==revealed);
        f=original;
    }
    ++g_passed;
}

void testDockWordMotion() {
    using namespace island;
    Renderer renderer;
    for (const auto* dock:{L"Side",L"Taskbar"}) for (bool latin:{false,true}) {
        wp::PixelRegion focus{};
        auto act=makeActivityForCard(Card::music,dock);
        act->animation=true;
        act->persistent.reducedMotion=false;
        act->wordHighlight=false;
        act->idleState.phase=idle::Phase::Playing;
        act->primary=latin?L"Nascent rays":L"山海之间有一座岛";
        act->secondary.clear();
        auto before=makeFrameForMode(act,dock,focus);
        before.sideExpanded=before.taskbarExpanded=false;
        before.sideExpandMix=0;
        if (before.sideDock) before.sideMorphBox=before.sideCapsule;
        auto word=std::make_shared<Playback>(*before.live);
        word->key=L"fixture-track";
        before.live=word;
        auto after=before;
        auto timed=std::make_shared<Playback>(*word);
        timed->wordStart=2; timed->wordEnd=3; timed->wordDuration=.61;
        after.live=timed; after.wordFraction=.34f;
        auto sample=[&] { return renderer.renderLyricTransitionWarp(before,after,.47f,144,.30f).bgra; };
        const auto steady=sample();
        act->wordMotion=Activity::WordMotion::Typewriter;
        CHECK(sample()!=steady);
        act->wordMotion=Activity::WordMotion::Bounce;
        CHECK(sample()!=steady);
        act->wordMotion=Activity::WordMotion::None;
        act->lyricSnow=true;
        CHECK(sample()!=steady);
        act->persistent.reducedMotion=true;
        CHECK(sample()==steady);
        std::printf("compact %s %s: word and particle paths passed\n",before.sideDock?"side":"taskbar",latin?"Latin":"CJK");
    }
    ++g_passed;
}

void testLyricTransitions() {
    using namespace island;
    using Mode = Activity::LyricTransition;
    Renderer renderer;
    for (bool compact : {true, false}) {
        auto act = makeActivityForCard(Card::music, L"Top");
        act->animation = true;
        act->persistent.reducedMotion = false;
        act->primary = L"潮声越过山脊";
        wp::PixelRegion focus{};
        auto before = makeFrameForMode(act, L"Top", focus);
        if (compact) {
            before.width = 250.f;
            before.height = 42.f;
            before.radius = 21.f;
        }
        act->primary = L"夜色停在岛上";
        auto after = before;
        after.live = makeFrameForMode(act, L"Top", focus).live;
        auto sample = [&](float sec) {
            const auto buf = renderer.renderLyricTransitionWarp(before, after, sec, 144);
            CHECK(buf.usingWarp);
            const auto rect = scaleFocusRegion({static_cast<uint32_t>((canvasWidth-before.width)/2+76),
                static_cast<uint32_t>(top+4), 136u, 35u}, 144, buf.width, buf.height);
            std::vector<uint8_t> region;
            for (auto y = rect.y; y < rect.y+rect.height; ++y) {
                const auto offset = (y*buf.width+rect.x)*4;
                region.insert(region.end(), buf.bgra.begin()+offset, buf.bgra.begin()+offset+rect.width*4);
            }
            return region;
        };
        const auto settled = sample(.6f);
        std::vector<std::vector<uint8_t>> seen;
        for (auto mode : {Mode::Slide, Mode::Scatter, Mode::Ink, Mode::Flip,
                          Mode::Curtain, Mode::Wave, Mode::Zoom, Mode::Comet}) {
            act->lyricTransition = mode;
            const auto mid = sample(.176f);
            CHECK(mid != sample(.072f));
            CHECK(mid != settled);
            for (const auto& other : seen) CHECK(mid != other);
            seen.push_back(mid);
            CHECK(sample(.55f) == settled);
            act->persistent.reducedMotion = true;
            CHECK(sample(.176f) == settled);
            act->persistent.reducedMotion = false;
        }
        act->animation = false;
        CHECK(sample(.176f) == settled);
        std::printf("lyrics %s: %zu distinct midframes, matched settled and motion-off pixels\n", compact ? "compact" : "expanded", seen.size());
    }
    ++g_passed;
}

void testWarpMotionFrames() {
    using namespace island;
    Renderer renderer;
    auto act = makeActivityForCard(Card::music, L"Top");
    act->animation = settings_merge::computeIslandAnimationEnabled(true, false);
    wp::PixelRegion focus{};
    auto frame = makeFrameForMode(act, L"Top", focus);
    const MorphRect capsule{(canvasWidth - 250.) / 2., top, 250., 42.};
    const MorphRect expanded{(canvasWidth - 404.) / 2., top, 404., 168.};
    for (bool opening : {true, false}) {
        IslandMorph morph;
        morph.transition(opening ? capsule : expanded, opening ? 21. : 28., 0., 0., opening ? 0. : 1.,
                         opening ? MorphMode::Card : MorphMode::Normal, opening ? expanded : capsule,
                         opening ? 28. : 21., 0., act->animation, 480.);
        std::size_t previous = 0;
        for (double t : {0., .032, .064, .096}) {
            CHECK(morph.tick(t));
            const auto p = morph.presentation(t, canvasWidth, canvasHeight);
            frame.morphActive = p.active;
            frame.width = static_cast<float>(p.rect.w);
            frame.height = static_cast<float>(p.rect.h);
            frame.radius = static_cast<float>(p.radius);
            frame.posY = static_cast<float>(p.rect.y);
            frame.cardMix = static_cast<float>(p.cardMix);
            frame.classicAlpha = p.classicAlpha;
            frame.cardAlpha = p.cardAlpha;
            const auto pixels = renderer.renderOffscreenWarp(frame, 144u, canvasWidth, canvasHeight);
            // Count solid pixels, not changes in artwork or animated text.
            std::size_t area = 0;
            for (std::size_t i = 3; i < pixels.bgra.size(); i += 4) {
                if (pixels.bgra[i] >= 128) ++area;
            }
            std::printf("%s %.0fms area=%zu\n", opening ? "expand" : "collapse", t * 1000., area);
            CHECK(area > 0);
            if (previous) CHECK(opening ? area > previous : area < previous);
            previous = area;
        }
    }
    ++g_passed;
}

void testWarpOffscreenDpiMatrix() {
    const UINT dpis[] = {96u, 144u, 192u};
    const std::wstring dockModes[] = {L"Top", L"Side", L"Taskbar"};

    island::Renderer renderer;
    for (UINT dpi : dpis) {
        for (const auto& dockMode : dockModes) {
            auto act = makeActivityForCard(island::Card::music, dockMode);
            wp::PixelRegion focusDip{};
            auto frame = makeFrameForMode(act, dockMode, focusDip);

            const auto pixels = renderer.renderOffscreenWarp(frame, dpi, island::canvasWidth, island::canvasHeight);
            CHECK(pixels.usingWarp);
            CHECK(pixels.width == wp::expectedPhysicalPixels(island::canvasWidth, dpi));
            CHECK(pixels.height == wp::expectedPhysicalPixels(island::canvasHeight, dpi));

            const auto focusPx = scaleFocusRegion(focusDip, dpi, pixels.width, pixels.height);
            const auto checkRes = wp::evaluateRenderedSurface(pixels.bgra, pixels.width, pixels.height, focusPx, 64u);
            CHECK(checkRes.nonBlank);
            CHECK(checkRes.hasOpaqueCore);
            CHECK(checkRes.hasColorDetail);
            CHECK(checkRes.cornersTransparent);
        }
    }
    ++g_passed;
}

void testRealHandleLeakRegression() {
    auto act = makeActivityForCard(island::Card::music, L"Top");
    wp::PixelRegion focusDip{};
    auto frame = makeFrameForMode(act, L"Top", focusDip);

    auto runCycle = [&](UINT dpi) {
        HWND hwnd = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            L"STATIC",
            L"DotIsleWarpLeakHost",
            WS_POPUP,
            -32000, -32000, 320, 120,
            nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        CHECK(hwnd != nullptr);

        {
            island::Renderer renderer;
            // Exercise offscreen WARP render + real HWND Resume/Draw/Pause/Suspend/Reset lifecycle
            const auto offscreen = renderer.renderOffscreenWarp(frame, dpi, island::canvasWidth, island::canvasHeight);
            CHECK(offscreen.usingWarp);
            CHECK(!offscreen.bgra.empty());

            renderer.ResumeRendererWarp(hwnd, dpi, island::canvasWidth, island::canvasHeight);
            CHECK(renderer.active());
            CHECK(renderer.draw(frame));
            // A preview with another line and different geometry must not
            // start or replace a transition on the real window.
            auto sample = frame;
            auto music = std::make_shared<island::Playback>(*frame.live);
            music->line = L"仅在预览中显示";
            sample.live = music;
            sample.width = 250.f;
            sample.height = 42.f;
            sample.radius = 21.f;
            CHECK(!renderer.preview(sample, std::nullopt).empty());
            CHECK(!renderer.lyricTransitionActive());
            CHECK(renderer.draw(frame));
            CHECK(!renderer.lyricTransitionActive());
            renderer.PauseRenderer();
            // 休眠暂停期间 preview 不应唤醒主渲染器；恢复绘制后再次生成离屏预览必须安全懒重建且零泄漏
            CHECK(renderer.preview(sample, std::nullopt).empty());
            CHECK(renderer.draw(frame));
            CHECK(!renderer.preview(sample, std::nullopt).empty());
            renderer.SuspendRenderer();
            renderer.ResetRenderer();
        }
        CHECK(DestroyWindow(hwnd) != FALSE);
    };

    // Warmup cycles to stabilize one-time D2D/DWrite/WARP factory & thread-pool allocations
    for (int i = 0; i < 3; ++i) {
        runCycle(96u);
    }

    const HANDLE proc = GetCurrentProcess();
    const DWORD baseGdi = GetGuiResources(proc, GR_GDIOBJECTS);
    const DWORD baseUser = GetGuiResources(proc, GR_USEROBJECTS);
    DWORD baseHandles = 0;
    CHECK(GetProcessHandleCount(proc, &baseHandles) != FALSE);

    for (int i = 0; i < 16; ++i) {
        runCycle((i % 2 == 0) ? 96u : 144u);
    }

    const DWORD midGdi = GetGuiResources(proc, GR_GDIOBJECTS);
    const DWORD midUser = GetGuiResources(proc, GR_USEROBJECTS);
    DWORD midHandles = 0;
    CHECK(GetProcessHandleCount(proc, &midHandles) != FALSE);

    for (int i = 0; i < 16; ++i) {
        runCycle((i % 2 == 0) ? 144u : 192u);
    }

    const DWORD endGdi = GetGuiResources(proc, GR_GDIOBJECTS);
    const DWORD endUser = GetGuiResources(proc, GR_USEROBJECTS);
    DWORD endHandles = 0;
    CHECK(GetProcessHandleCount(proc, &endHandles) != FALSE);

    // Steady-state delta between batch 1 and batch 2 must be strictly zero/noise-bounded (no per-cycle leak).
    const long long gdiDrift = static_cast<long long>(endGdi) - static_cast<long long>(midGdi);
    const long long userDrift = static_cast<long long>(endUser) - static_cast<long long>(midUser);
    const long long handleDrift = static_cast<long long>(endHandles) - static_cast<long long>(midHandles);
    const long long totalGdiDrift = static_cast<long long>(endGdi) - static_cast<long long>(baseGdi);
    const long long totalUserDrift = static_cast<long long>(endUser) - static_cast<long long>(baseUser);

    if (gdiDrift != 0 || userDrift != 0 || handleDrift != 0 || totalGdiDrift != 0 || totalUserDrift != 0) {
        std::fprintf(stderr,
                     "Handle leak detected: GDI base=%lu mid=%lu end=%lu | USER base=%lu mid=%lu end=%lu | Handles base=%lu mid=%lu end=%lu\n",
                     static_cast<unsigned long>(baseGdi), static_cast<unsigned long>(midGdi), static_cast<unsigned long>(endGdi),
                     static_cast<unsigned long>(baseUser), static_cast<unsigned long>(midUser), static_cast<unsigned long>(endUser),
                     static_cast<unsigned long>(baseHandles), static_cast<unsigned long>(midHandles), static_cast<unsigned long>(endHandles));
    }
    CHECK(gdiDrift == 0);
    CHECK(userDrift == 0);
    CHECK(handleDrift == 0);
    CHECK(totalGdiDrift == 0);
    CHECK(totalUserDrift == 0);

    island::Renderer::shutdownThreadDispatcherQueue();
    ++g_passed;
}

void testDualPaneLiquidGlassMusicCard() {
    auto act = makeActivityForCard(island::Card::music, L"Top");
    act->islandMaterial = L"LightField";
    act->classicMaterial = L"LightField";
    act->translation = true;
    act->wordHighlight = true;
    act->seedColor = 0x5CA8FFu;
    act->lyricColor = 0xFFFFFFu;

    auto art = std::make_shared<island::Artwork>();
    for (unsigned y = 0; y < island::Artwork::side; ++y) {
        for (unsigned x = 0; x < island::Artwork::side; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(island::Artwork::side);
            const float v = static_cast<float>(y) / static_cast<float>(island::Artwork::side);
            const float glow = std::exp(-((u - 0.35f) * (u - 0.35f) + (v - 0.35f) * (v - 0.35f)) * 5.0f);
            const float wave = 0.5f + 0.5f * std::sin((u * 3.1f + v * 2.2f) * 3.14159f);
            const uint8_t b = static_cast<uint8_t>(std::clamp((0.28f + 0.55f * (1.f - u) + 0.35f * glow) * 255.f, 0.f, 255.f));
            const uint8_t g = static_cast<uint8_t>(std::clamp((0.16f + 0.38f * wave + 0.40f * glow) * 255.f, 0.f, 255.f));
            const uint8_t r = static_cast<uint8_t>(std::clamp((0.36f + 0.52f * u + 0.25f * (1.f - v)) * 255.f, 0.f, 255.f));
            const std::size_t idx = (static_cast<std::size_t>(y) * island::Artwork::side + x) * 4u;
            art->pixels[idx + 0] = b;
            art->pixels[idx + 1] = g;
            art->pixels[idx + 2] = r;
            art->pixels[idx + 3] = 255u;
        }
    }

    island::Frame frame{};
    frame.activity = act;
    frame.playing = true;
    frame.progress = 0.54f;
    frame.duration = 432.f;
    frame.age = 1.6f;
    frame.width = island::MusicLayout::expandedWidth;
    frame.height = island::MusicLayout::expandedHeight;
    frame.radius = 28.f;
    frame.posY = 24.f;
    frame.pagerTotal = 5;
    frame.pagerIndex = 0;

    auto live = std::make_shared<island::Playback>();
    live->key = L"demo-dual";
    live->title = L"Faint Dream";
    live->artist = L"初音ミク / Bernis";
    live->prevLine = L"声が聞こえたその方角へと";
    live->prevTranslation = L"向着听得见声音的方向";
    live->line = L"虹に向かって、ずっと、ずっと…";
    live->translation = L"向着彩虹、一直前进、一直…";
    live->nextLine = L"(君に会いたい)";
    live->nextTranslation = L"(好想遇见你)";
    live->artwork = art;
    live->playing = true;
    live->ready = true;
    live->canSeek = true;
    live->duration = 432.0;
    live->position = 230.0;
    frame.live = live;

    island::Renderer renderer;
    const auto out = renderer.renderOffscreenWarp(frame, 144u, island::canvasWidth, island::canvasHeight);
    CHECK(out.usingWarp);
    CHECK(out.width == wp::expectedPhysicalPixels(island::canvasWidth, 144u));
    CHECK(out.height == wp::expectedPhysicalPixels(island::canvasHeight, 144u));
    const wp::PixelRegion focusPx{
        wp::expectedPhysicalPixels((island::canvasWidth - frame.width) * 0.5f, 144u),
        wp::expectedPhysicalPixels(frame.posY, 144u),
        wp::expectedPhysicalPixels(frame.width, 144u),
        wp::expectedPhysicalPixels(frame.height, 144u),
    };
    const auto res = wp::evaluateRenderedSurface(out.bgra, out.width, out.height, focusPx, 128u);
    CHECK(res.nonBlank);
    CHECK(res.hasOpaqueCore);
    CHECK(res.hasColorDetail);
    CHECK(res.cornersTransparent);

    wchar_t capturePath[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"DOTISLE_ISLAND_CAPTURE_PATH", capturePath, ARRAYSIZE(capturePath)) > 0) {
        // 将透明 BGRA 灵动岛实机像素合成在深空流体壁纸上，导出高清 PNG 供视觉核验
        std::vector<uint8_t> comp(out.bgra.size(), 255u);
        for (uint32_t y = 0; y < out.height; ++y) {
            const float v = static_cast<float>(y) / static_cast<float>(std::max(1u, out.height - 1u));
            for (uint32_t x = 0; x < out.width; ++x) {
                const float u = static_cast<float>(x) / static_cast<float>(std::max(1u, out.width - 1u));
                const float g1 = std::exp(-((u - 0.25f) * (u - 0.25f) * 5.0f + (v - 0.25f) * (v - 0.25f) * 3.0f));
                const float g2 = std::exp(-((u - 0.78f) * (u - 0.78f) * 5.0f + (v - 0.72f) * (v - 0.72f) * 3.0f));
                const float bgR = std::clamp(0.08f + 0.16f * g1 + 0.24f * g2, 0.f, 1.f) * 255.f;
                const float bgG = std::clamp(0.11f + 0.22f * g1 + 0.17f * g2, 0.f, 1.f) * 255.f;
                const float bgB = std::clamp(0.17f + 0.30f * g1 + 0.14f * g2, 0.f, 1.f) * 255.f;
                const std::size_t idx = (static_cast<std::size_t>(y) * out.width + x) * 4u;
                const float sa = static_cast<float>(out.bgra[idx + 3]) / 255.f;
                // out.bgra 为预乘 BGRA
                comp[idx + 0] = static_cast<uint8_t>(std::clamp(static_cast<float>(out.bgra[idx + 0]) + bgB * (1.f - sa), 0.f, 255.f));
                comp[idx + 1] = static_cast<uint8_t>(std::clamp(static_cast<float>(out.bgra[idx + 1]) + bgG * (1.f - sa), 0.f, 255.f));
                comp[idx + 2] = static_cast<uint8_t>(std::clamp(static_cast<float>(out.bgra[idx + 2]) + bgR * (1.f - sa), 0.f, 255.f));
                comp[idx + 3] = 255u;
            }
        }
        IWICImagingFactory* wic = nullptr;
        if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) && wic) {
            IWICStream* stream = nullptr;
            IWICBitmapEncoder* enc = nullptr;
            IWICBitmapFrameEncode* frameEnc = nullptr;
            if (SUCCEEDED(wic->CreateStream(&stream)) && stream &&
                SUCCEEDED(stream->InitializeFromFilename(capturePath, GENERIC_WRITE)) &&
                SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) && enc &&
                SUCCEEDED(enc->Initialize(stream, WICBitmapEncoderNoCache)) &&
                SUCCEEDED(enc->CreateNewFrame(&frameEnc, nullptr)) && frameEnc &&
                SUCCEEDED(frameEnc->Initialize(nullptr))) {
                frameEnc->SetSize(out.width, out.height);
                WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
                frameEnc->SetPixelFormat(&fmt);
                frameEnc->WritePixels(out.height, out.width * 4u, static_cast<UINT>(comp.size()), comp.data());
                frameEnc->Commit();
                enc->Commit();
            }
            if (frameEnc) frameEnc->Release();
            if (enc) enc->Release();
            if (stream) stream->Release();
            wic->Release();
        }
    }

    // 若指定 DOTISLE_ISLAND_CAPTURE_DIR，则额外真机 WARP 实拍全部 6 类 Skia+Yoga 展开活动卡与常驻胶囊长条
    wchar_t capDir[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"DOTISLE_ISLAND_CAPTURE_DIR", capDir, ARRAYSIZE(capDir)) > 0) {
        auto saveBgraPng = [](const std::wstring& path, const island::OffscreenPixelBuffer& buf) {
            std::vector<uint8_t> comp(buf.bgra.size(), 255u);
            for (uint32_t y = 0; y < buf.height; ++y) {
                const float v = static_cast<float>(y) / static_cast<float>(std::max(1u, buf.height - 1u));
                for (uint32_t x = 0; x < buf.width; ++x) {
                    const float u = static_cast<float>(x) / static_cast<float>(std::max(1u, buf.width - 1u));
                    const float g1 = std::exp(-((u - 0.25f) * (u - 0.25f) * 5.0f + (v - 0.25f) * (v - 0.25f) * 3.0f));
                    const float g2 = std::exp(-((u - 0.78f) * (u - 0.78f) * 5.0f + (v - 0.72f) * (v - 0.72f) * 3.0f));
                    const float bgR = std::clamp(0.08f + 0.16f * g1 + 0.24f * g2, 0.f, 1.f) * 255.f;
                    const float bgG = std::clamp(0.11f + 0.22f * g1 + 0.17f * g2, 0.f, 1.f) * 255.f;
                    const float bgB = std::clamp(0.17f + 0.30f * g1 + 0.14f * g2, 0.f, 1.f) * 255.f;
                    const std::size_t idx = (static_cast<std::size_t>(y) * buf.width + x) * 4u;
                    const float sa = static_cast<float>(buf.bgra[idx + 3]) / 255.f;
                    comp[idx + 0] = static_cast<uint8_t>(std::clamp(static_cast<float>(buf.bgra[idx + 0]) + bgB * (1.f - sa), 0.f, 255.f));
                    comp[idx + 1] = static_cast<uint8_t>(std::clamp(static_cast<float>(buf.bgra[idx + 1]) + bgG * (1.f - sa), 0.f, 255.f));
                    comp[idx + 2] = static_cast<uint8_t>(std::clamp(static_cast<float>(buf.bgra[idx + 2]) + bgR * (1.f - sa), 0.f, 255.f));
                    comp[idx + 3] = 255u;
                }
            }
            IWICImagingFactory* wic = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) && wic) {
                IWICStream* stream = nullptr;
                IWICBitmapEncoder* enc = nullptr;
                IWICBitmapFrameEncode* frameEnc = nullptr;
                if (SUCCEEDED(wic->CreateStream(&stream)) && stream &&
                    SUCCEEDED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
                    SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) && enc &&
                    SUCCEEDED(enc->Initialize(stream, WICBitmapEncoderNoCache)) &&
                    SUCCEEDED(enc->CreateNewFrame(&frameEnc, nullptr)) && frameEnc &&
                    SUCCEEDED(frameEnc->Initialize(nullptr))) {
                    frameEnc->SetSize(buf.width, buf.height);
                    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
                    frameEnc->SetPixelFormat(&fmt);
                    frameEnc->WritePixels(buf.height, buf.width * 4u, static_cast<UINT>(comp.size()), comp.data());
                    frameEnc->Commit();
                    enc->Commit();
                }
                if (frameEnc) frameEnc->Release();
                if (enc) enc->Release();
                if (stream) stream->Release();
                wic->Release();
            }
        };

        const std::wstring dir(capDir);
        island::Renderer capRenderer;
        // 实拍音乐展开卡全部三种模式（并列 / 纯歌词静止 / 纯歌词悬停三大金刚 / 纯播放器）及纯白网页凝光对照
        const std::pair<island::MusicCardMode, const wchar_t*> kMusicModes[] = {
            {island::MusicCardMode::Split, L"island_music_split.png"},
            {island::MusicCardMode::LyricsOnly, L"island_music_lyrics_only.png"},
            {island::MusicCardMode::PlayerOnly, L"island_music_player_only.png"},
        };
        for (const auto& [mMode, fname] : kMusicModes) {
            island::Frame mf = frame;
            mf.musicCardMode = mMode;
            mf.prevMusicCardMode = mMode;
            mf.musicModeMix = 1.f;
            mf.lyricsHoverMix = 0.f;
            mf.width = island::MusicLayout::expandedWidthFor(mMode);
            mf.height = island::MusicLayout::expandedHeightFor(mMode);
            const auto mbuf = capRenderer.renderOffscreenWarp(mf, 144u, island::canvasWidth, island::canvasHeight);
            if (!mbuf.bgra.empty()) saveBgraPng(dir + L"\\" + fname, mbuf);
            if (mMode == island::MusicCardMode::Split && !mbuf.bgra.empty()) {
                // 纯白网页底图合成实拍，专门验收凝光视效在白底下的深邃均匀质感（杜绝下半截发灰泛白）
                island::OffscreenPixelBuffer whiteComp = mbuf;
                for (std::size_t idx = 0; idx + 3 < whiteComp.bgra.size(); idx += 4u) {
                    const float sa = static_cast<float>(whiteComp.bgra[idx + 3]) / 255.f;
                    whiteComp.bgra[idx + 0] = static_cast<uint8_t>(std::clamp(static_cast<float>(whiteComp.bgra[idx + 0]) + 255.f * (1.f - sa), 0.f, 255.f));
                    whiteComp.bgra[idx + 1] = static_cast<uint8_t>(std::clamp(static_cast<float>(whiteComp.bgra[idx + 1]) + 255.f * (1.f - sa), 0.f, 255.f));
                    whiteComp.bgra[idx + 2] = static_cast<uint8_t>(std::clamp(static_cast<float>(whiteComp.bgra[idx + 2]) + 255.f * (1.f - sa), 0.f, 255.f));
                    whiteComp.bgra[idx + 3] = 255u;
                }
                saveBgraPng(dir + L"\\island_music_white_bg.png", whiteComp);
            }
        }
        {
            island::Frame hf = frame;
            hf.musicCardMode = island::MusicCardMode::LyricsOnly;
            hf.prevMusicCardMode = island::MusicCardMode::LyricsOnly;
            hf.musicModeMix = 1.f;
            hf.lyricsHoverMix = 1.f;
            hf.hover = island::Control::play;
            hf.width = island::MusicLayout::expandedWidthFor(island::MusicCardMode::LyricsOnly);
            hf.height = island::MusicLayout::expandedHeightFor(island::MusicCardMode::LyricsOnly);
            const auto hbuf = capRenderer.renderOffscreenWarp(hf, 144u, island::canvasWidth, island::canvasHeight);
            if (!hbuf.bgra.empty()) saveBgraPng(dir + L"\\island_music_lyrics_hover.png", hbuf);
        }
        const std::pair<island::Card, const wchar_t*> kCards[] = {
            {island::Card::timer, L"island_skia_timer.png"},
            {island::Card::todo, L"island_skia_todo.png"},
            {island::Card::clock, L"island_skia_clock.png"},
            {island::Card::quota, L"island_skia_quota.png"},
            {island::Card::calendar, L"island_skia_calendar.png"},
            {island::Card::extension, L"island_skia_agent.png"},
        };
        for (const auto& [cKind, fname] : kCards) {
            auto a = makeActivityForCard(cKind, L"Top");
            a->islandMaterial = L"LiquidGlass";
            a->classicMaterial = L"LiquidGlass";
            if (cKind == island::Card::timer) {
                a->title = L"深度专注 · 番茄钟";
                a->detail = L"第 2 / 4 轮 · 还剩 18 分钟";
                a->value = L"18:12";
                a->primary = L"pause";
                a->auxiliary = L"extend5";
                a->progress = 0.72f;
            } else if (cKind == island::Card::todo) {
                a->todoDoneCount = 2;
                a->todoTotalCount = 5;
                a->todoRows = {
                    {L"t1", L"审阅 Skia + Yoga 灵动岛实拍图", L"13:30"},
                    {L"t2", L"完成全量 CTest 核心门禁回归", L"15:00"},
                    {L"t3", L"打包交付阶段 2 便携调试包", L"16:00"},
                };
            } else if (cKind == island::Card::clock) {
                a->residentClock = L"13:18";
                a->residentDate = L"12月27日 周日";
                a->residentCpu = 31;
                a->residentMem = 62;
                a->residentGpu = 24;
                a->residentHostBattery = 88;
                a->residentHostCharging = true;
            } else if (cKind == island::Card::quota) {
                a->quotaRows = {
                    {L"claude", L"Claude Code", L"Pro", L"OK", L"5h 78% · 周 64%", 78.f, 64.f, 78.f,
                        {{L"5 小时窗口", L"剩余 78%", L"↻ 03:15 重置 · 1.1小时", 78.f}, {L"每周额度", L"剩余 64%", L"↻ 12/31 10:57 重置 · 3.4天", 64.f}}},
                    {L"codex", L"Codex CLI", L"Plus", L"OK", L"5h 62% · 周 81%", 62.f, 81.f, 62.f,
                        {{L"5 小时窗口", L"剩余 62%", L"↻ 04:00 重置 · 1.9小时", 62.f}}},
                };
            } else if (cKind == island::Card::calendar) {
                a->title = L"点屿架构评审与视觉验收";
                a->detail = L"14:00 - 15:00 · 线上会议室 A";
                a->value = L"12 分钟后";
                a->displayLink = L"https://meet.example.com/dotisle-review";
                a->calendarOngoing = true;
            } else if (cKind == island::Card::extension) {
                a->id = L"ai_session:claude";
                a->title = L"Claude Code · 工作中";
                a->value = L"运行中";
                a->displayProgress = 0.68f;
                a->blocks = {
                    {L"text", L"正在编译 Skia 灵动岛卡片并跑回归", L"当前任务", 0.f},
                    {L"text", L"skia_island_cards.cpp", L"编辑文件", 0.f},
                };
                a->buttons = {
                    {L"focus", L"聚焦终端", true},
                    {L"mute", L"静默会话", true},
                };
            }
            island::Frame f{};
            f.activity = a;
            f.width = island::ActivityLayout::width;
            f.height = island::ActivityLayout::height;
            f.radius = 28.f;
            f.age = 1.2f;
            auto shot = capRenderer.renderOffscreenWarp(f, 192u, island::canvasWidth, 220.f);
            saveBgraPng(dir + L"\\" + fname, shot);
        }

        // 7) 常驻自由拼接胶囊长条（42dp Classic 风格）
        {
            auto a = makeActivityForCard(island::Card::clock, L"Top");
            a->islandMaterial = L"LiquidGlass";
            a->classicMaterial = L"LiquidGlass";
            a->persistent.stripStyle = island::persistent::StripStyle::Stacked;
            a->residentCpu = 31;
            a->residentCpuFreqGhz = 4.2;
            a->residentMem = 62;
            a->residentMemUsedGib = 19.8;
            a->residentGpu = 24;
            a->residentGpuVramGib = 3.6;
            a->residentHostBattery = 88;
            a->residentHostCharging = true;
            island::Frame f{};
            f.activity = a;
            f.persistentShape = island::persistent::Shape::TierS_Strip;
            f.stripTiles = {
                {L"clock", 14.f, 68.f, island::persistent::InteractMode::Expandable, false},
                {L"cpu", 92.f, 78.f, island::persistent::InteractMode::DisplayOnly, false},
                {L"memory", 180.f, 78.f, island::persistent::InteractMode::DisplayOnly, false},
                {L"gpu", 268.f, 78.f, island::persistent::InteractMode::DisplayOnly, false},
                {L"battery", 356.f, 64.f, island::persistent::InteractMode::DisplayOnly, false},
            };
            f.width = 434.f;
            f.height = 42.f;
            f.radius = 21.f;
            f.age = 1.0f;
            auto shot = capRenderer.renderOffscreenWarp(f, 192u, island::canvasWidth, 92.f);
            saveBgraPng(dir + L"\\island_skia_strip.png", shot);
        }
    }
    ++g_passed;
}

void testFiveCanonicalMaterialsAndSlimGlowMatrix() {
    using namespace island;
    const std::wstring materials[] = {
        L"LiquidGlass",
        L"MonetFrost",
        L"MonetGlass",
        L"ColorCard",
        L"SolidDark",
    };
    const UINT dpis[] = {96u, 144u, 192u};

    Renderer renderer;
    std::vector<std::vector<uint8_t>> compactMaterialFrames144;
    compactMaterialFrames144.reserve(std::size(materials));

    // 1. 五档规范材质 × 三档 DPI（100%/150%/200%）胶囊渲染与纤薄律动柔光像素断言
    for (const auto& mat : materials) {
        for (UINT dpi : dpis) {
            auto act = makeActivityForCard(Card::music, L"Top");
            act->classicMaterial = mat;
            act->islandMaterial = mat;
            act->miniMaterial = mat;
            act->popupMaterial = mat;
            act->animation = true;
            act->persistent.reducedMotion = false;
            act->musicGlowMode = L"Rhythm";
            act->musicGlow = false;
            act->timerGlow = false;
            act->updateGlow = false;

            wp::PixelRegion focusDip{};
            auto frame = makeFrameForMode(act, L"Top", focusDip);
            frame.width = 250.f;
            frame.height = 42.f;
            frame.radius = 21.f;
            frame.musicPulse = {0.f, 0.f, 0.f, 0.f, 0.f};
            focusDip = wp::PixelRegion{
                static_cast<uint32_t>((canvasWidth - frame.width) * 0.5f),
                static_cast<uint32_t>(frame.posY),
                static_cast<uint32_t>(frame.width),
                static_cast<uint32_t>(frame.height),
            };

            const auto offBuf = renderer.renderOffscreenWarp(frame, dpi, canvasWidth, canvasHeight);
            CHECK(offBuf.usingWarp);
            CHECK(offBuf.width == wp::expectedPhysicalPixels(canvasWidth, dpi));
            CHECK(offBuf.height == wp::expectedPhysicalPixels(canvasHeight, dpi));

            const auto focusPx = scaleFocusRegion(focusDip, dpi, offBuf.width, offBuf.height);
            const auto offEval = wp::evaluateRenderedSurface(offBuf.bgra, offBuf.width, offBuf.height, focusPx, 64u);
            CHECK(offEval.nonBlank);
            CHECK(offEval.hasOpaqueCore);
            CHECK(offEval.hasColorDetail);
            CHECK(offEval.cornersTransparent);

            if (dpi == 144u) {
                compactMaterialFrames144.push_back(offBuf.bgra);
            }

            // 开启音乐律动纤薄柔光并注入真实 WASAPI 峰值脉冲，验证外沿柔光 alpha 增量与纤薄扩散范围
            act->musicGlow = true;
            frame.musicPulse = {0.35f, 0.62f, 0.92f, 0.58f, 0.28f};
            const auto onBuf = renderer.renderOffscreenWarp(frame, dpi, canvasWidth, canvasHeight);
            CHECK(onBuf.usingWarp);
            CHECK(onBuf.width == offBuf.width && onBuf.height == offBuf.height);

            const double scale = static_cast<double>(dpi) / 96.0;
            const int bottomPx = static_cast<int>(std::round((frame.posY + frame.height) * scale));
            const int scanDepth = std::max(8, static_cast<int>(std::ceil(14.0 * scale)));
            int peakDelta = 0;
            int reachPx = 0;
            for (int d = 0; d < scanDepth && bottomPx + d < static_cast<int>(onBuf.height); ++d) {
                const std::size_t p = (static_cast<std::size_t>(bottomPx + d) * onBuf.width + onBuf.width / 2u) * 4u;
                CHECK(p + 3u < onBuf.bgra.size());
                const int delta = static_cast<int>(onBuf.bgra[p + 3u]) - static_cast<int>(offBuf.bgra[p + 3u]);
                if (delta > peakDelta) peakDelta = delta;
                if (delta > 0) reachPx = d + 1;
            }
            const double reachDip = static_cast<double>(reachPx) / scale;
            CHECK(peakDelta >= 12 && peakDelta <= 220);
            CHECK(reachPx > 0 && reachDip <= 14.0);
        }
    }

    // 2. 五档规范材质在 150% DPI 下须呈现出各自可区分的像素外观（避免材质别名塌缩为同一渲染结果）
    CHECK(compactMaterialFrames144.size() == 5u);
    for (std::size_t i = 0; i < compactMaterialFrames144.size(); ++i) {
        for (std::size_t j = i + 1; j < compactMaterialFrames144.size(); ++j) {
            CHECK(compactMaterialFrames144[i] != compactMaterialFrames144[j]);
        }
    }
    ++g_passed;
}

void testSidebarAndTaskbarExpandedWarpMatrix() {
    island::Renderer renderer;

    const float sideCanvasW = island::expanded_dock::kSideCanvasMaxWidth;
    const float sideCanvasH = island::expanded_dock::kSideCanvasMaxHeight;
    const float tbCanvasW = island::expanded_dock::kTaskbarCanvasMaxWidth;
    const float tbCanvasH = island::expanded_dock::kTaskbarCanvasMaxHeight;
    constexpr uint32_t kDpi = 144u;

    // 1. 侧边栏模式：左/右贴边 + 音乐三模式（含 LyricsOnly 悬停浮层）+ AI 额度（480x248）+ 待办卡 + unseeded morphBox
    const std::array<island::MusicCardMode, 3> musicModes = {
        island::MusicCardMode::Split,
        island::MusicCardMode::LyricsOnly,
        island::MusicCardMode::PlayerOnly,
    };
    for (bool rightEdge : {false, true}) {
        for (island::MusicCardMode mode : musicModes) {
            auto act = makeActivityForCard(island::Card::music, L"Side");
            act->musicCardMode = island::musicCardModeKey(mode);
            wp::PixelRegion focus{};
            auto frame = makeFrameForMode(act, L"Side", focus);
            frame.sideRight = rightEdge;
            frame.musicCardMode = mode;
            frame.prevMusicCardMode = mode;
            frame.musicModeMix = 1.f;
            frame.lyricsHoverMix = (mode == island::MusicCardMode::LyricsOnly) ? 1.f : 0.f;
            const float cw = island::MusicLayout::expandedWidthFor(mode);
            const float ch = island::MusicLayout::expandedHeightFor(mode);
            const float cx = rightEdge ? (sideCanvasW - 10.f - cw) : 10.f;
            frame.sideCapsule = {rightEdge ? (sideCanvasW - 36.f) : 0.f, 46.f, 36.f, 168.f};
            frame.sideCard = {cx, 40.f, cw, ch};
            frame.sideMorphBox = frame.sideCard;
            frame.width = cw;
            frame.height = ch;

            const auto buf = renderer.renderOffscreenWarp(frame, kDpi, sideCanvasW, sideCanvasH);
            CHECK(buf.usingWarp);
            CHECK(buf.width == wp::expectedPhysicalPixels(sideCanvasW, kDpi));
            CHECK(buf.height == wp::expectedPhysicalPixels(sideCanvasH, kDpi));
            const wp::PixelRegion cardDip{
                static_cast<uint32_t>(cx), 40u,
                static_cast<uint32_t>(cw), static_cast<uint32_t>(ch),
            };
            const auto focusPx = scaleFocusRegion(cardDip, kDpi, buf.width, buf.height);
            const auto eval = wp::evaluateRenderedSurface(buf.bgra, buf.width, buf.height, focusPx, 64u);
            CHECK(eval.nonBlank);
            CHECK(eval.hasOpaqueCore);
            CHECK(eval.hasColorDetail);
        }

        // 侧边栏 AI 额度大卡（480x248）与待办卡（404x168），含 sideMorphBox 未初始化兜底
        for (island::Card c : {island::Card::quota, island::Card::todo}) {
            auto act = makeActivityForCard(c, L"Side");
            wp::PixelRegion focus{};
            auto frame = makeFrameForMode(act, L"Side", focus);
            frame.sideRight = rightEdge;
            const float cw = island::ActivityLayout::widthFor(c);
            const float ch = island::ActivityLayout::heightFor(c);
            const float cx = rightEdge ? (sideCanvasW - 10.f - cw) : 10.f;
            frame.sideCard = {cx, 40.f, cw, ch};
            frame.sideMorphBox = {0.f, 0.f, 0.f, 0.f}; // 验证 unseeded morphBox 不会渲染空白
            frame.width = cw;
            frame.height = ch;

            const auto buf = renderer.renderOffscreenWarp(frame, kDpi, sideCanvasW, sideCanvasH);
            CHECK(buf.usingWarp);
            const wp::PixelRegion cardDip{
                static_cast<uint32_t>(cx), 40u,
                static_cast<uint32_t>(cw), static_cast<uint32_t>(ch),
            };
            const auto focusPx = scaleFocusRegion(cardDip, kDpi, buf.width, buf.height);
            const auto eval = wp::evaluateRenderedSurface(buf.bgra, buf.width, buf.height, focusPx, 64u);
            CHECK(eval.nonBlank);
            CHECK(eval.hasOpaqueCore);
            CHECK(eval.hasColorDetail);
        }
    }

    // 2. 任务栏模式：底部与顶部停靠 + 音乐三模式 + AI 额度（480x248）+ 待办卡
    for (bool topDocked : {false, true}) {
        for (island::MusicCardMode mode : musicModes) {
            auto act = makeActivityForCard(island::Card::music, L"Taskbar");
            act->musicCardMode = island::musicCardModeKey(mode);
            wp::PixelRegion focus{};
            auto frame = makeFrameForMode(act, L"Taskbar", focus);
            frame.musicCardMode = mode;
            frame.prevMusicCardMode = mode;
            frame.musicModeMix = 1.f;
            frame.lyricsHoverMix = (mode == island::MusicCardMode::LyricsOnly) ? 1.f : 0.f;
            const float cw = island::MusicLayout::expandedWidthFor(mode);
            const float ch = island::MusicLayout::expandedHeightFor(mode);
            const float cx = (tbCanvasW - cw) * 0.5f;
            const float cy = topDocked ? 58.f : (tbCanvasH - 48.f - 10.f - ch);
            frame.taskbarCapsule = {200.f, topDocked ? 5.f : (tbCanvasH - 43.f), 320.f, 38.f};
            frame.taskbarCard = {cx, cy, cw, ch};
            frame.width = cw;
            frame.height = ch;

            const auto buf = renderer.renderOffscreenWarp(frame, kDpi, tbCanvasW, tbCanvasH);
            CHECK(buf.usingWarp);
            const wp::PixelRegion cardDip{
                static_cast<uint32_t>(cx), static_cast<uint32_t>(cy),
                static_cast<uint32_t>(cw), static_cast<uint32_t>(ch),
            };
            const auto focusPx = scaleFocusRegion(cardDip, kDpi, buf.width, buf.height);
            const auto eval = wp::evaluateRenderedSurface(buf.bgra, buf.width, buf.height, focusPx, 64u);
            CHECK(eval.nonBlank);
            CHECK(eval.hasOpaqueCore);
            CHECK(eval.hasColorDetail);
        }

        for (island::Card c : {island::Card::quota, island::Card::todo}) {
            auto act = makeActivityForCard(c, L"Taskbar");
            wp::PixelRegion focus{};
            auto frame = makeFrameForMode(act, L"Taskbar", focus);
            const float cw = island::ActivityLayout::widthFor(c);
            const float ch = island::ActivityLayout::heightFor(c);
            const float cx = (tbCanvasW - cw) * 0.5f;
            const float cy = topDocked ? 58.f : (tbCanvasH - 48.f - 10.f - ch);
            frame.taskbarCapsule = {200.f, topDocked ? 5.f : (tbCanvasH - 43.f), 320.f, 38.f};
            frame.taskbarCard = {cx, cy, cw, ch};
            frame.width = cw;
            frame.height = ch;

            const auto buf = renderer.renderOffscreenWarp(frame, kDpi, tbCanvasW, tbCanvasH);
            CHECK(buf.usingWarp);
            const wp::PixelRegion cardDip{
                static_cast<uint32_t>(cx), static_cast<uint32_t>(cy),
                static_cast<uint32_t>(cw), static_cast<uint32_t>(ch),
            };
            const auto focusPx = scaleFocusRegion(cardDip, kDpi, buf.width, buf.height);
            const auto eval = wp::evaluateRenderedSurface(buf.bgra, buf.width, buf.height, focusPx, 64u);
            CHECK(eval.nonBlank);
            CHECK(eval.hasOpaqueCore);
            CHECK(eval.hasColorDetail);
        }
    }
    ++g_passed;
}

#endif // _WIN32

void testWarpActiveRecoveryPolicy() {
    namespace rl = island::render_lifecycle;
    // Active WARP fallback must schedule bounded hardware recovery probes instead of staying locked in WARP forever
    rl::HardwareRecoveryBackoff backoff;
    CHECK(!rl::shouldAttemptActiveWarpHardwareRecovery(false, true, backoff, 1000));
    CHECK(rl::shouldAttemptActiveWarpHardwareRecovery(true, true, backoff, 1000));
    backoff.recordWarpFallback(1000);
    CHECK(!rl::shouldAttemptActiveWarpHardwareRecovery(true, true, backoff, 5999));
    CHECK(rl::shouldAttemptActiveWarpHardwareRecovery(true, true, backoff, 6000));
    const auto nextMs = rl::nextActiveWarpHardwareRecoveryMs(true, true, backoff, 1000);
    CHECK(nextMs.has_value() && *nextMs == 6000);
    ++g_passed;
}

} // namespace

int main() {
    testPortablePixelEvaluator();
    testWarpActiveRecoveryPolicy();
#ifdef _WIN32
    ComScope com;
    testWarpOffscreenCardAndDockMatrix();
    testWarpMotionFrames();
    testLyricTransitions();
    testLyricParticles();
    testWordMotion();
    testDockWordMotion();
    testLongWordMotion();
    testSoftRim();
    testFiveCanonicalMaterialsAndSlimGlowMatrix();
    testSidebarAndTaskbarExpandedWarpMatrix();
    testWarpOffscreenDpiMatrix();
    testDualPaneLiquidGlassMusicCard();
    testRealHandleLeakRegression();
#endif
    std::printf("warp_render_regression_test: %d/%d groups PASSED\n", g_passed, g_passed);
    return 0;
}
