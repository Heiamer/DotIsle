#pragma once
#include "renderer.h"
#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <array>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <optional>

namespace island {
// Per-renderer state. Events carry a fixed anchor; particles never read the
// next line's layout while they are in flight. No timer or worker of its own.
class LyricParticles {
    using Clock = std::chrono::steady_clock;
    using Layout = Microsoft::WRL::ComPtr<IDWriteTextLayout>;
    inline static constexpr std::wstring_view faces[]{L"😆",L"🥳",L"😍",L"😎",L"😂",L"😜",L"🤩",L"😺",L"🐣",L"💖",L"🔥",L"🎉"};
    std::array<Layout, std::size(faces)> glyphs{};
    Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
    struct Jump { double born = -10; float anchor = 0, y = 0; unsigned seed = 0, layers = 0; bool chorus = false; };
    std::array<Jump, 16> jumps{};
    unsigned sequence = 0, lastLayers = 0;
    std::optional<unsigned> lastCell;
    std::wstring lastLine, lastTrack;
    bool enabled = false;
    double lastPosition = 0;
    static unsigned mask(const Activity& a) noexcept {
        return (a.lyricEmoji?1u:0u)|(a.lyricSnow?2u:0u)|(a.lyricPetals?4u:0u)|(a.lyricStars?8u:0u);
    }
    Clock::time_point epoch = Clock::now();
    Clock::time_point lineStamp{};
    static float noise(unsigned n) {
        n = n * 747796405u + 2891336453u;
        n = ((n >> ((n >> 28u) + 4u)) ^ n) * 277803737u;
        return float(((n >> 22u) ^ n) & 65535u) / 65536.f;
    }
    IDWriteTextLayout* glyph(IDWriteFactory* factory, unsigned idx) {
        auto& item = glyphs[idx];
        if (!item) {
            if (!format) {
                if (FAILED(factory->CreateTextFormat(L"Segoe UI Emoji", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 16.f, L"en-US", &format))) return nullptr;
                format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            }
            auto s = faces[idx];
            if (FAILED(factory->CreateTextLayout(s.data(),UINT32(s.size()),format.Get(),26.f,26.f,&item))) return nullptr;
        }
        return item.Get();
    }
    void launch(double now, float x,float y,unsigned seed,bool chorus,unsigned layers) {
        jumps[sequence++ % jumps.size()] = {now,x,y,seed,layers,chorus};
    }
public:
    struct Anchor { unsigned glyph; float x,y; };
    bool jumping(const Activity& activity) const noexcept {
        if (!enabled) return false;
        const double now = std::chrono::duration<double>(Clock::now()-epoch).count();
        for (const auto& j : jumps) if ((j.layers&mask(activity)) && now-j.born < (j.chorus ? .88 : .56)) return true;
        return false;
    }
    static bool visible(const Frame& f) {
        const auto& a = *f.activity;
        return a.card == Card::music && f.playing && !f.alternate && f.live && !f.live->line.empty() &&
            a.animation && !a.persistent.reducedMotion && !f.hiddenStrip &&
            (a.lyricSnow || a.lyricPetals || a.lyricStars || a.lyricEmoji);
    }
    void paint(ID2D1DeviceContext* dc, IDWriteFactory* factory, ID2D1SolidColorBrush* ink,
               const Frame& f, float left, float width, float height, std::optional<Anchor> cell,
               Clock::time_point stamp, std::optional<float> sample) {
        using namespace D2D1;
        if (!visible(f) || width < 26.f || height < 24.f) { enabled = false; return; }
        const auto& a = *f.activity;
        const auto& live = *f.live;
        const double now = sample ? double(*sample) : std::chrono::duration<double>(Clock::now()-epoch).count();
        const auto color = ink->GetColor();
        const float alpha = ink->GetOpacity();
        const auto tint = [&](unsigned rgb, float opacity) {
            ink->SetColor(ColorF(rgb));
            ink->SetOpacity(opacity);
        };
        // Draw before the glyphs. Keep more contrast at the outer edges than
        // in the central reading band, especially with translation enabled.
        dc->PushAxisAlignedClip(RectF(left,0,left+width,height),D2D1_ANTIALIAS_MODE_ALIASED);
        const unsigned layers = mask(a);
        const bool line = !enabled || stamp != lineStamp || live.line != lastLine || live.key != lastTrack || live.position+.25<lastPosition;
        if (line) {
            jumps = {};
            lineStamp = stamp;
            lastLine = live.line;
            lastTrack = live.key;
            lastCell.reset();
            // Only the existing Emoji accent is available on plain LRC.
            if (a.lyricEmoji && !(live.wordEnd>live.wordStart)) {
                unsigned seed = sequence+17;
                for (auto c : live.line) seed=seed*31u+unsigned(c);
                const int n=std::clamp(int(width/37.f),2,6);
                for (int i=0;i<n;++i)
                    launch((sample?0.:now)+.042*i,left+width*(float(i)+.5f)/float(n),height*.5f,seed+unsigned(i)*23u,true,1u);
            }
        }
        for (auto& jump:jumps) jump.layers &= layers;
        if (cell && (!lastCell || *lastCell!=cell->glyph || (layers&~lastLayers))) {
            if (cell->x>=left && cell->x<=left+width)
                launch(now,cell->x,cell->y,sequence*71u+cell->glyph,false,layers);
            lastCell=cell->glyph;
        } else if (live.wordEnd<=live.wordStart) lastCell.reset();
        lastPosition=live.position;
        lastLayers=layers;
        for (const auto& j:jumps) {
            const float t=float(now-j.born)/.56f;
            if (t<=0.f || t>=1.f || !(j.layers&14u)) continue;
            const float fade=std::min(t*13.f,(1.f-t)*3.4f);
            for (unsigned kind:{2u,4u,8u}) {
                if (!(j.layers&kind)) continue;
                const int n=((j.layers&14u)==kind)?5:3;
                for (int i=0;i<n;++i) {
                    const float k=noise(j.seed+unsigned(i)*13u+kind*31u);
                    const float dir=float(i)*2.f/float(n-1)-1.f;
                    const float x=j.anchor+dir*t*(kind==8u?33.f:23.f)+2.f*t*std::sin(t*6.f+k*6.28f);
                    const float y=j.y-std::sin(t*3.14159265f)*std::min(height*.38f,9.f+10.f*k)+(kind==8u?-3.f:9.f)*t*t;
                    if (kind==2u) {
                        tint(0xdffaffu,.97f*fade);
                        const float r=1.7f+1.45f*k;
                        for (int arm=0;arm<3;++arm) {
                            const float angle=6.28f*k+t*2.f+float(arm)*1.0472f;
                            const float dx=r*std::cos(angle),dy=r*std::sin(angle);
                            dc->DrawLine(Point2F(x-dx,y-dy),Point2F(x+dx,y+dy),ink,1.05f);
                        }
                    } else if (kind==4u) {
                        tint(i%2?0xff85afu:0xffc9dbu,fade);
                        Matrix3x2F saved;
                        dc->GetTransform(&saved);
                        dc->SetTransform(Matrix3x2F::Rotation(180.f*k+225.f*t,Point2F(x,y))*saved);
                        dc->FillEllipse(Ellipse(Point2F(x,y),2.8f+k,1.3f+.44f*std::sin(9.f*t)),ink);
                        dc->FillEllipse(Ellipse(Point2F(x+1.3f,y+.7f),1.7f,1.f),ink);
                        dc->SetTransform(saved);
                    } else {
                        tint(i%3?0xffdb75u:0xfff1b6u,fade);
                        const float r=2.f+2.6f*k;
                        dc->DrawLine(Point2F(x-r*.72f,y),Point2F(x+r*.72f,y),ink,1.12f);
                        dc->DrawLine(Point2F(x,y-r),Point2F(x,y+r),ink,1.2f);
                        dc->FillEllipse(Ellipse(Point2F(x,y),1.f,1.f),ink);
                    }
                }
            }
        }
        if (a.lyricEmoji) {
            tint(0xffdd72u,1.f);
            for (const auto& j : jumps) {
                const float t = float(now-j.born)/(j.chorus ? .88f : .56f);
                if (!(j.layers&1u) || t<0.f || t>=1.f) continue;
                const float dir = noise(j.seed+1)*2.f-1.f;
                const float arc = t<.72f ? std::sin(t*4.363323f) : .37f*std::sin((t-.72f)*11.219974f);
                const float x = std::clamp(j.anchor + dir*(5.f+17.f*t),left+9.f,left+width-9.f);
                const float reach = std::min(height*.5f-7.f, (j.chorus?22.f:16.f)+5.f*noise(j.seed+3));
                const float y = j.y - arc*reach;
                const float size = std::min(1.f,std::min(t*11.f,(1.f-t)*5.f))*(j.chorus?.87f:.72f);
                const unsigned idx = unsigned(noise(j.seed+9)*float(std::size(faces)));
                if (auto* layout = glyph(factory,idx); layout && size>.03f) {
                    Matrix3x2F saved;
                    dc->GetTransform(&saved);
                    dc->SetTransform(Matrix3x2F::Scale(size,size)*Matrix3x2F::Rotation(dir*(t*80.f-32.f))*Matrix3x2F::Translation(x,y)*saved);
                    dc->DrawTextLayout(Point2F(-13.f,-13.f),layout,ink, D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT | D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
                    dc->SetTransform(saved);
                }
            }
        }
        enabled = true;
        dc->PopAxisAlignedClip();
        ink->SetColor(color);
        ink->SetOpacity(alpha);
    }
};
} // namespace island
