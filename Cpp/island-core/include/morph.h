#pragma once
// 1:1 复刻原版 Rust morph_transition.rs：
// 灵动岛、顶部蓝条、Mini 岛与展开卡片四向切换的解析式二阶阻尼弹簧形变引擎。
// 采用 8 个独立解析式弹簧轴（欠阻尼 / 临界阻尼 / 过阻尼统一解析求解），
// 支持任意时刻无跳变打断（C¹ 位置与速度连续）与克制果冻微过冲回吸。
#include "apple_hig.h"
#include <algorithm>
#include <cmath>

namespace island {

enum class MorphMode { Normal, Strip, Mini, Card };

struct MorphRect {
    double x = 0., y = 0., w = 0., h = 0.;
};

struct AnalyticSpringAxis {
    double from = 0.;
    double to = 0.;
    double vel = 0.;
    double start = 0.;
    double omega = 20.;
    double zeta = 1.;

    std::pair<double, double> sample(double now) const {
        const double t = std::max(0., now - start);
        if (t == 0. || !std::isfinite(omega) || omega <= 0.) return {from, vel};
        const double d = from - to;
        if (d == 0. && vel == 0.) return {to, 0.};
        const double w = omega;
        const double z = std::max(0.05, zeta);
        if (std::abs(z - 1.) <= 1e-5) {
            const double b = vel + w * d;
            const double e = std::exp(-w * t);
            return {to + (d + b * t) * e, (vel - w * b * t) * e};
        } else if (z < 1.) {
            const double wd = w * std::sqrt(1. - z * z);
            const double a = d;
            const double b = (vel + z * w * d) / wd;
            const double e = std::exp(-z * w * t);
            const double sinT = std::sin(wd * t);
            const double cosT = std::cos(wd * t);
            const double env = a * cosT + b * sinT;
            return {to + e * env, e * ((-z * w * env) + (b * wd * cosT - a * wd * sinT))};
        } else {
            const double s = std::sqrt(z * z - 1.);
            const double r1 = -w * (z - s);
            const double r2 = -w * (z + s);
            const double c1 = (vel - r2 * d) / (r1 - r2);
            const double c2 = d - c1;
            const double e1 = c1 * std::exp(r1 * t);
            const double e2 = c2 * std::exp(r2 * t);
            return {to + e1 + e2, r1 * e1 + r2 * e2};
        }
    }

    void retarget(double target, double now, double w, double z) {
        auto [pos, v] = sample(now);
        from = pos;
        to = target;
        vel = v;
        start = now;
        omega = w;
        zeta = z;
    }

    void updateTarget(double target, double now) {
        if (std::abs(to - target) < 1e-6) return;
        auto [pos, v] = sample(now);
        from = pos;
        to = target;
        vel = v;
        start = now;
    }

    void snap(double value, double now) {
        from = value;
        to = value;
        vel = 0.;
        start = now;
        omega = 20.;
        zeta = 1.;
    }

    bool settled(double now, double posEps, double velEps) const {
        auto [pos, v] = sample(now);
        return std::abs(pos - to) <= posEps && std::abs(v) <= velEps;
    }
};

struct MorphPresentation {
    bool active = false;
    MorphRect rect{};
    double radius = 0.;
    double stripMix = 0.;
    double miniMix = 0.;
    double cardMix = 0.;
    float classicAlpha = 1.f;
    float miniAlpha = 0.f;
    float cardAlpha = 0.f;
    double shadowMul = 1.;
};

class IslandMorph {
public:
    bool active() const { return isActive; }
    MorphMode mode() const { return curMode; }

    void transition(MorphRect fromRect, double fromRadius, double fromStrip, double fromMini, double fromCard,
                    MorphMode toMode, MorphRect toRect, double toRadius, double now, bool animate, double durationMs) {
        double toStrip = 0., toMini = 0., toCard = 0.;
        if (toMode == MorphMode::Strip)
            toStrip = 1.;
        else if (toMode == MorphMode::Mini)
            toMini = 1.;
        else if (toMode == MorphMode::Card)
            toCard = 1.;

        if (!animate) {
            cx.snap(toRect.x + toRect.w * 0.5, now);
            y.snap(toRect.y, now);
            w.snap(toRect.w, now);
            h.snap(toRect.h, now);
            radius.snap(toRadius, now);
            stripMix.snap(toStrip, now);
            miniMix.snap(toMini, now);
            cardMix.snap(toCard, now);
            isActive = false;
            fromMode = toMode;
            curMode = toMode;
            return;
        }

        if (!isActive) {
            cx.snap(fromRect.x + fromRect.w * 0.5, now);
            y.snap(fromRect.y, now);
            w.snap(fromRect.w, now);
            h.snap(fromRect.h, now);
            radius.snap(fromRadius, now);
            stripMix.snap(std::clamp(fromStrip, 0., 1.), now);
            miniMix.snap(std::clamp(fromMini, 0., 1.), now);
            cardMix.snap(std::clamp(fromCard, 0., 1.), now);
            if (fromStrip > 0.5)
                fromMode = MorphMode::Strip;
            else if (fromMini > 0.5)
                fromMode = MorphMode::Mini;
            else if (fromCard > 0.5)
                fromMode = MorphMode::Card;
            else
                fromMode = MorphMode::Normal;
        } else {
            fromMode = curMode;
        }

        curMode = toMode;
        isActive = true;
        const double clampedDurationMs = apple_hig::clampAnimationDurationMs(durationMs);
        const double baseMs = (toMode == MorphMode::Card) ? apple_hig::kExpandDurationMs : 480.;
        const double k = std::clamp(baseMs / std::clamp(clampedDurationMs, 150., 1200.), 0.65, 1.45);
        morphStartSec = now;

        struct Param {
            double w, z;
        };
        Param pCx, pY, pW, pH, pRad, pStrip, pMini, pCard;

        if (toMode == MorphMode::Strip) {
            // 1. 灵动岛 / Mini 岛 / 大卡片 -> 蓝条：沉稳流畅凝聚成顶部状态条
            pCx = {15.5, 0.94};
            pY = {15.5, 0.92};
            pW = {14.5, 0.88};
            pH = {13.5, 0.86};
            pRad = {15.0, 0.95};
            pStrip = {14.0, 1.00};
            pMini = {18.0, 1.00};
            pCard = {18.0, 1.00};
        } else if (toMode == MorphMode::Card) {
            // 2. Apple HIG 弹性展开大卡（response ≈ 0.42s, damping ≈ 0.82）
            constexpr double wExp = apple_hig::kExpandOmega;
            constexpr double zExp = apple_hig::kExpandDamping;
            pCx = {wExp, 0.90};
            pY = {wExp, 0.88};
            pW = {wExp, zExp};
            pH = {wExp, zExp};
            pRad = {wExp, 0.88};
            pStrip = {24.0, 1.00};
            pMini = {20.0, 1.00};
            pCard = {wExp, 0.94};
        } else if (fromMode == MorphMode::Strip && toMode == MorphMode::Normal) {
            // 3. 蓝条 -> 灵动岛：高度领先弹起，宽度带轻量果冻微过冲回吸
            pCx = {16.5, 0.92};
            pY = {16.5, 0.90};
            pW = {15.0, 0.82};
            pH = {16.5, 0.82};
            pRad = {16.0, 0.92};
            pStrip = {19.0, 1.00};
            pMini = {18.0, 1.00};
            pCard = {20.0, 1.00};
        } else if (fromMode == MorphMode::Normal && toMode == MorphMode::Mini) {
            // 4. 灵动岛 -> Mini 岛：柔顺收束为细巧胶囊
            pCx = {15.5, 0.94};
            pY = {15.5, 0.92};
            pW = {14.5, 0.86};
            pH = {15.0, 0.85};
            pRad = {15.5, 0.95};
            pStrip = {20.0, 1.00};
            pMini = {14.0, 1.00};
            pCard = {20.0, 1.00};
        } else {
            // 5. Card -> Normal / Mini -> Normal 收起路径
            pCx = {16.0, 0.92};
            pY = {16.0, 0.90};
            pW = {15.2, 0.84};
            pH = {16.2, 0.84};
            pRad = {15.8, 0.92};
            pStrip = {20.0, 1.00};
            pMini = {16.5, 1.00};
            pCard = {16.0, 0.96};
        }

        cx.retarget(toRect.x + toRect.w * 0.5, now, pCx.w * k, pCx.z);
        y.retarget(toRect.y, now, pY.w * k, pY.z);
        w.retarget(toRect.w, now, pW.w * k, pW.z);
        h.retarget(toRect.h, now, pH.w * k, pH.z);
        radius.retarget(toRadius, now, pRad.w * k, pRad.z);
        stripMix.retarget(toStrip, now, pStrip.w * k, pStrip.z);
        miniMix.retarget(toMini, now, pMini.w * k, pMini.z);
        cardMix.retarget(toCard, now, pCard.w * k, pCard.z);
    }

    void updateTarget(MorphRect toRect, double toRadius, double now) {
        if (!isActive) return;
        cx.updateTarget(toRect.x + toRect.w * 0.5, now);
        y.updateTarget(toRect.y, now);
        w.updateTarget(toRect.w, now);
        h.updateTarget(toRect.h, now);
        radius.updateTarget(toRadius, now);
    }

    void cancel() { isActive = false; }

    bool tick(double now) {
        if (!isActive) return false;
        const bool timedOut = (now - morphStartSec) >= apple_hig::kMaxAnimationDurationSec;
        const bool geomDone = cx.settled(now, 0.08, 0.5) && y.settled(now, 0.08, 0.5) && w.settled(now, 0.08, 0.5) &&
                              h.settled(now, 0.08, 0.5) && radius.settled(now, 0.08, 0.5);
        const bool mixDone = stripMix.settled(now, 0.002, 0.01) && miniMix.settled(now, 0.002, 0.01) &&
                             cardMix.settled(now, 0.002, 0.01);
        if (timedOut || (geomDone && mixDone)) {
            cx.snap(cx.to, now);
            y.snap(y.to, now);
            w.snap(w.to, now);
            h.snap(h.to, now);
            radius.snap(radius.to, now);
            stripMix.snap(stripMix.to, now);
            miniMix.snap(miniMix.to, now);
            cardMix.snap(cardMix.to, now);
            isActive = false;
            return false;
        }
        return true;
    }

    MorphPresentation presentation(double now, double hostW, double hostH) const {
        if (!isActive) return {};
        const double maxW = std::max(4., hostW - 8.);
        const double maxH = std::max(3., hostH - 8.);
        const double curW = std::clamp(w.sample(now).first, 4., maxW);
        const double curH = std::clamp(h.sample(now).first, 3., maxH);
        const double curCx = cx.sample(now).first;
        const double curX = std::clamp(curCx - curW * 0.5, 4., std::max(4., hostW - curW - 4.));
        const double curY = std::clamp(y.sample(now).first, 1., std::max(1., hostH - curH - 2.));
        const double curRad = std::clamp(radius.sample(now).first, 0., std::min(curW, curH) * 0.5);
        const double sm = std::clamp(stripMix.sample(now).first, 0., 1.);
        const double mm = std::clamp(miniMix.sample(now).first, 0., 1.);
        const double cm = std::clamp(cardMix.sample(now).first, 0., 1.);

        const double cardMask = 1. - smoothstep(cm, 0.05, 0.55);
        const double classicFromStrip = 1. - smoothstep(sm, 0.05, 0.88);
        const double classicFromMini = 1. - smoothstep(mm, 0.15, 0.85);
        const float classicAlpha = static_cast<float>(classicFromStrip * classicFromMini * cardMask);
        const float miniAlpha = static_cast<float>(smoothstep(mm, 0.15, 0.85) * classicFromStrip * cardMask);
        const float cardAlpha = static_cast<float>(smoothstep(cm, 0.04, 0.62) * (1. - smoothstep(sm, 0.12, 0.82)));

        const double miniShadow = 10. / 56.;
        const double baseShadow = 1. - (1. - miniShadow) * mm * (1. - cm);
        const double shadowMul = std::clamp(baseShadow * (1. - sm), 0., 1.);

        return MorphPresentation{
            true, MorphRect{curX, curY, curW, curH}, curRad, sm, mm, cm, classicAlpha, miniAlpha, cardAlpha, shadowMul};
    }

private:
    static double smoothstep(double x, double a, double b) {
        const double span = std::max(1e-6, std::abs(b - a));
        const double t = std::clamp((x - a) / span, 0., 1.);
        return t * t * (3. - 2. * t);
    }

    bool isActive = false;
    double morphStartSec = 0.;
    MorphMode curMode = MorphMode::Normal;
    MorphMode fromMode = MorphMode::Normal;
    AnalyticSpringAxis cx, y, w, h, radius, stripMix, miniMix, cardMix;
};

} // namespace island
