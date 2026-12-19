#include "cc/preview_svg.h"
#include "cc/appearance_model.h"
#include "cc/i18n.h"
#include "cc/m3e_primitives.h"
#include "cc/text_input.h"

#include "squircle.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <sstream>

namespace dotisle::cc {

namespace {

std::string xmlEscape(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (char c : text) {
        switch (c) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        default:
            out.push_back(c);
            break;
        }
    }
    return out;
}

std::string fmtF(float v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.2f", v);
    return std::string(buf);
}

std::string squircleSvgPath(float x, float y, float w, float h, float radius) {
    const auto p = dotisle::geometry::buildSquirclePath(x, y, x + w, y + h, radius);
    std::ostringstream d;
    d << "M " << fmtF(p.start.x) << " " << fmtF(p.start.y);
    for (std::size_t i = 0; i < 4; ++i) {
        d << " L " << fmtF(p.lineEnds[i].x) << " " << fmtF(p.lineEnds[i].y);
        const auto& c = p.corners[i];
        d << " C " << fmtF(c.c1.x) << " " << fmtF(c.c1.y) << " " << fmtF(c.c2.x) << " " << fmtF(c.c2.y) << " "
          << fmtF(c.end.x) << " " << fmtF(c.end.y);
    }
    d << " Z";
    return d.str();
}

void emitIcon(std::ostringstream& out, IconId id, float x, float y, float size, const Color& color) {
    const auto& def = getIcon(id);
    const float scale = size / def.viewBox;
    const std::string strokeCol = color.toCssRgba();

    out << "<g transform=\"translate(" << fmtF(x) << "," << fmtF(y) << ") scale(" << fmtF(scale) << ")\">";
    std::ostringstream pathD;
    float currentSw = 1.85f;
    bool currentFilled = false;
    bool hasPath = false;

    auto flushPath = [&]() {
        if (!hasPath) return;
        if (currentFilled) {
            out << "<path d=\"" << pathD.str() << "\" fill=\"" << strokeCol << "\" stroke=\"none\"/>";
        } else {
            out << "<path d=\"" << pathD.str() << "\" fill=\"none\" stroke=\"" << strokeCol << "\" stroke-width=\""
                << fmtF(currentSw) << "\" stroke-linecap=\"round\" stroke-linejoin=\"round\"/>";
        }
        pathD.str("");
        pathD.clear();
        hasPath = false;
    };

    for (const auto& cmd : def.commands) {
        switch (cmd.type) {
        case VectorCmdType::MoveTo:
            if (hasPath && (std::abs(cmd.strokeWidth - currentSw) > 0.05f || cmd.filled != currentFilled)) {
                flushPath();
            }
            currentSw = cmd.strokeWidth;
            currentFilled = cmd.filled;
            pathD << "M " << fmtF(cmd.x1) << " " << fmtF(cmd.y1) << " ";
            hasPath = true;
            break;
        case VectorCmdType::LineTo:
            pathD << "L " << fmtF(cmd.x1) << " " << fmtF(cmd.y1) << " ";
            hasPath = true;
            break;
        case VectorCmdType::CubicTo:
            pathD << "C " << fmtF(cmd.x1) << " " << fmtF(cmd.y1) << " " << fmtF(cmd.x2) << " " << fmtF(cmd.y2) << " "
                  << fmtF(cmd.x3) << " " << fmtF(cmd.y3) << " ";
            hasPath = true;
            break;
        case VectorCmdType::Close:
            pathD << "Z ";
            flushPath();
            break;
        case VectorCmdType::Circle:
            flushPath();
            if (cmd.filled) {
                out << "<circle cx=\"" << fmtF(cmd.x1) << "\" cy=\"" << fmtF(cmd.y1) << "\" r=\"" << fmtF(cmd.x2)
                    << "\" fill=\"" << strokeCol << "\"/>";
            } else {
                out << "<circle cx=\"" << fmtF(cmd.x1) << "\" cy=\"" << fmtF(cmd.y1) << "\" r=\"" << fmtF(cmd.x2)
                    << "\" fill=\"none\" stroke=\"" << strokeCol << "\" stroke-width=\"" << fmtF(cmd.strokeWidth)
                    << "\"/>";
            }
            break;
        case VectorCmdType::RoundedRect:
            flushPath();
            if (cmd.filled) {
                out << "<rect x=\"" << fmtF(cmd.x1) << "\" y=\"" << fmtF(cmd.y1) << "\" width=\"" << fmtF(cmd.x2)
                    << "\" height=\"" << fmtF(cmd.y2) << "\" rx=\"" << fmtF(cmd.x3) << "\" fill=\"" << strokeCol
                    << "\"/>";
            } else {
                out << "<rect x=\"" << fmtF(cmd.x1) << "\" y=\"" << fmtF(cmd.y1) << "\" width=\"" << fmtF(cmd.x2)
                    << "\" height=\"" << fmtF(cmd.y2) << "\" rx=\"" << fmtF(cmd.x3) << "\" fill=\"none\" stroke=\""
                    << strokeCol << "\" stroke-width=\"" << fmtF(cmd.strokeWidth) << "\"/>";
            }
            break;
        }
    }
    flushPath();
    out << "</g>\n";
}

std::string asymmetricRoundedRectSvgPath(const Rect& r, const CornerRadii& rawCorners) {
    const CornerRadii c = rawCorners.clamped(r.w, r.h);
    if (c.isUniform()) {
        return squircleSvgPath(r.x, r.y, r.w, r.h, c.tl);
    }
    const float x0 = r.x;
    const float y0 = r.y;
    const float x1 = r.right();
    const float y1 = r.bottom();
    std::ostringstream d;
    d << "M " << fmtF(x0 + c.tl) << " " << fmtF(y0) << " L " << fmtF(x1 - c.tr) << " " << fmtF(y0);
    if (c.tr > 0.01f) {
        d << " A " << fmtF(c.tr) << " " << fmtF(c.tr) << " 0 0 1 " << fmtF(x1) << " " << fmtF(y0 + c.tr);
    }
    d << " L " << fmtF(x1) << " " << fmtF(y1 - c.br);
    if (c.br > 0.01f) {
        d << " A " << fmtF(c.br) << " " << fmtF(c.br) << " 0 0 1 " << fmtF(x1 - c.br) << " " << fmtF(y1);
    }
    d << " L " << fmtF(x0 + c.bl) << " " << fmtF(y1);
    if (c.bl > 0.01f) {
        d << " A " << fmtF(c.bl) << " " << fmtF(c.bl) << " 0 0 1 " << fmtF(x0) << " " << fmtF(y1 - c.bl);
    }
    d << " L " << fmtF(x0) << " " << fmtF(y0 + c.tl);
    if (c.tl > 0.01f) {
        d << " A " << fmtF(c.tl) << " " << fmtF(c.tl) << " 0 0 1 " << fmtF(x0 + c.tl) << " " << fmtF(y0);
    }
    d << " Z";
    return d.str();
}

void emitCardShell(std::ostringstream& out, const Rect& r, float radius, const ThemeTokens& theme,
                   bool elevated = false) {
    const std::string path = squircleSvgPath(r.x, r.y, r.w, r.h, radius);
    const Color fill = elevated ? theme.cardElevatedBg : theme.cardBg;
    out << "<path d=\"" << path << "\" fill=\"" << fill.toCssRgba() << "\"/>\n";
    if (theme.highContrast) {
        out << "<path d=\"" << path << "\" fill=\"none\" stroke=\"" << theme.borderStrong.toCssRgba()
            << "\" stroke-width=\"1.5\"/>\n";
    } else if (elevated) {
        out << "<path d=\"" << path << "\" fill=\"none\" stroke=\"" << theme.outlineVariant.withAlpha(0.42f).toCssRgba()
            << "\" stroke-width=\"0.9\"/>\n";
    }
}

void emitSegmentedListTileBg(std::ostringstream& out, const Rect& r, SegmentPosition pos, bool active, bool hovered,
                             bool danger, const ThemeTokens& theme) {
    const CornerRadii corners = segmentedTileCorners(pos, theme.radii.innerTile, theme.radii.segmentedInnerCorner);
    const std::string p = asymmetricRoundedRectSvgPath(r, corners);
    Color bg;
    if (danger) {
        bg = theme.dangerSoftBg;
    } else if (active) {
        bg = theme.mode == ThemeMode::Light ? theme.surfaceContainerLowest : theme.surfaceContainer;
    } else if (hovered) {
        bg = theme.surfaceContainerHigh;
    } else {
        bg = theme.mode == ThemeMode::Light ? theme.surfaceContainerLowest : theme.surfaceContainer;
    }
    out << "<path d=\"" << p << "\" fill=\"" << bg.toCssRgba() << "\"";
    if (theme.highContrast) {
        out << " stroke=\"" << (danger ? theme.danger.toCssRgba() : theme.borderStrong.toCssRgba())
            << "\" stroke-width=\"1.4\"";
    } else if (danger) {
        out << " stroke=\"" << theme.danger.withAlpha(0.45f).toCssRgba() << "\" stroke-width=\"1\"";
    }
    out << "/>\n";
}

void emitCheckmarkSwitch(std::ostringstream& out, const Rect& rowRect, bool checked, bool hovered,
                         const ThemeTokens& theme) {
    const CheckmarkSwitchGeometry g = computeCheckmarkSwitchGeometry(rowRect, checked, hovered);
    if (checked) {
        const Color trackBg = theme.highContrast ? theme.accentSolid : theme.primaryContainer;
        out << "<rect x=\"" << fmtF(g.track.x) << "\" y=\"" << fmtF(g.track.y) << "\" width=\"" << fmtF(g.track.w)
            << "\" height=\"" << fmtF(g.track.h) << "\" rx=\"" << fmtF(g.trackRadius) << "\" fill=\""
            << trackBg.toCssRgba() << "\"";
        if (theme.highContrast) {
            out << " stroke=\"" << theme.borderStrong.toCssRgba() << "\" stroke-width=\"1.5\"";
        }
        out << "/>\n";
        out << "<circle cx=\"" << fmtF(g.thumbCenterX) << "\" cy=\"" << fmtF(g.thumbCenterY) << "\" r=\""
            << fmtF(g.thumbRadius) << "\" fill=\"" << theme.switchThumb.toCssRgba() << "\"/>\n";
        if (g.drawCheckmark) {
            const Color chkColor = theme.highContrast ? theme.inkOnAccent : theme.primaryContainer;
            emitIcon(out, IconId::Check, g.checkmarkRect.x, g.checkmarkRect.y, g.checkmarkRect.w, chkColor);
        }
    } else {
        const Color trackBg = theme.highContrast ? theme.cardBg : theme.surfaceContainerHigh;
        const Color outlineCol = theme.highContrast ? theme.borderStrong : theme.outline;
        out << "<rect x=\"" << fmtF(g.track.x) << "\" y=\"" << fmtF(g.track.y) << "\" width=\"" << fmtF(g.track.w)
            << "\" height=\"" << fmtF(g.track.h) << "\" rx=\"" << fmtF(g.trackRadius) << "\" fill=\""
            << trackBg.toCssRgba() << "\" stroke=\"" << outlineCol.toCssRgba() << "\" stroke-width=\"2\"/>\n";
        out << "<circle cx=\"" << fmtF(g.thumbCenterX) << "\" cy=\"" << fmtF(g.thumbCenterY) << "\" r=\""
            << fmtF(g.thumbRadius) << "\" fill=\"" << outlineCol.toCssRgba() << "\"/>\n";
    }
}

void emitExpressiveSlider(std::ostringstream& out, const LayoutItem& item, bool hovered, bool focused,
                          const ThemeTokens& theme) {
    const Rect& r = item.rect;
    const ExpressiveSliderGeometry g = computeExpressiveSliderGeometry(r, item.value, item.minValue, item.maxValue);
    const Color activeColor = theme.highContrast ? theme.accentSolid : theme.primaryContainer;
    const Color inactiveTrackColor = theme.highContrast ? theme.sliderTrackBg : theme.surfaceContainerHigh;

    // Header row: icon + title on left, capsule value badge on right (tabular numerals)
    const float iconSize = 15.0f;
    emitIcon(out, item.icon, g.headerRow.x + 2.0f, g.headerRow.y + (g.headerRow.h - iconSize) * 0.5f, iconSize,
             (hovered || focused) ? activeColor : theme.inkSecondary);
    out << "<text x=\"" << fmtF(g.headerRow.x + 24.0f) << "\" y=\"" << fmtF(g.headerRow.y + g.headerRow.h * 0.5f + 4.5f)
        << "\" font-size=\"12.5\" font-weight=\"600\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
        << xmlEscape(item.title) << "</text>\n";

    const Color badgeBg = (hovered || focused) ? theme.primaryFixed : theme.surfaceContainerLow;
    const Color badgeFg = (hovered || focused) ? theme.onPrimaryFixed : theme.inkPrimary;
    out << "<rect x=\"" << fmtF(g.valueBadge.x) << "\" y=\"" << fmtF(g.valueBadge.y) << "\" width=\""
        << fmtF(g.valueBadge.w) << "\" height=\"" << fmtF(g.valueBadge.h) << "\" rx=\"" << fmtF(g.valueBadge.h * 0.5f)
        << "\" fill=\"" << (theme.highContrast ? theme.cardElevatedBg.toCssRgba() : badgeBg.toCssRgba()) << "\"";
    if (theme.highContrast) {
        out << " stroke=\"" << theme.borderStrong.toCssRgba() << "\" stroke-width=\"1.2\"";
    }
    out << "/>\n";
    out << "<text class=\"tnum\" x=\"" << fmtF(g.valueBadge.x + g.valueBadge.w * 0.5f) << "\" y=\""
        << fmtF(g.valueBadge.y + g.valueBadge.h * 0.5f + 4.0f)
        << "\" text-anchor=\"middle\" font-size=\"11.5\" font-weight=\"700\" fill=\"" << badgeFg.toCssRgba() << "\">"
        << xmlEscape(item.valueText) << "</text>\n";

    // Bottom row: 16px thick M3E track split around the vertical narrow pill handle
    if (g.hasActiveFill) {
        const CornerRadii activeCorners{8.0f, 3.0f, 3.0f, 8.0f};
        out << "<path d=\"" << asymmetricRoundedRectSvgPath(g.activeFillRect, activeCorners) << "\" fill=\""
            << activeColor.toCssRgba() << "\"/>\n";
    }
    if (g.hasInactiveTrack) {
        const CornerRadii inactiveCorners{3.0f, 8.0f, 8.0f, 3.0f};
        out << "<path d=\"" << asymmetricRoundedRectSvgPath(g.inactiveTrackRect, inactiveCorners) << "\" fill=\""
            << inactiveTrackColor.toCssRgba() << "\"";
        if (theme.highContrast) {
            out << " stroke=\"" << theme.borderStrong.toCssRgba() << "\" stroke-width=\"1.2\"";
        }
        out << "/>\n";
    }
    if (g.showStopIndicator) {
        out << "<circle cx=\"" << fmtF(g.stopIndicatorX) << "\" cy=\"" << fmtF(g.stopIndicatorY) << "\" r=\""
            << fmtF(g.stopIndicatorRadius) << "\" fill=\""
            << (theme.highContrast ? theme.borderStrong.toCssRgba() : theme.outline.toCssRgba()) << "\"/>\n";
    }

    // Vertical narrow pill handle with subtle surface-colored halo separator
    out << "<rect x=\"" << fmtF(g.handleRect.x - 1.5f) << "\" y=\"" << fmtF(g.handleRect.y - 1.0f) << "\" width=\""
        << fmtF(g.handleRect.w + 3.0f) << "\" height=\"" << fmtF(g.handleRect.h + 2.0f) << "\" rx=\""
        << fmtF((g.handleRect.w + 3.0f) * 0.5f) << "\" fill=\"" << theme.cardBg.toCssRgba() << "\"/>\n";
    out << "<rect x=\"" << fmtF(g.handleRect.x) << "\" y=\"" << fmtF(g.handleRect.y) << "\" width=\""
        << fmtF(g.handleRect.w) << "\" height=\"" << fmtF(g.handleRect.h) << "\" rx=\"" << fmtF(g.handleRect.w * 0.5f)
        << "\" fill=\"" << (theme.highContrast ? theme.focusRing.toCssRgba() : activeColor.toCssRgba()) << "\"/>\n";
}

void emitConnectedButtonGroup(std::ostringstream& out, const LayoutItem& item, bool hovered, const ThemeTokens& theme) {
    const Rect& r = item.rect;
    const bool hasTopLabel = (item.kind == LayoutItemKind::SegmentedControl && r.h >= 54.0f && !item.title.empty());
    const Rect segRect = hasTopLabel ? Rect{r.x, r.y + 20.0f, r.w, r.h - 20.0f} : r;
    if (hasTopLabel) {
        out << "<text x=\"" << fmtF(r.x + 2.0f) << "\" y=\"" << fmtF(r.y + 13.0f)
            << "\" font-size=\"11.5\" font-weight=\"600\" fill=\"" << theme.inkSecondary.toCssRgba() << "\">"
            << xmlEscape(item.title) << "</text>\n";
    }

    const std::size_t count = std::max<std::size_t>(1, item.options.size());
    const float gap = theme.radii.segmentedGap;
    const float innerCorner = theme.radii.segmentedInnerCorner;
    const bool isThemeSeg = (item.kind == LayoutItemKind::ThemeSegment);

    for (std::size_t i = 0; i < count; ++i) {
        const ConnectedSegmentMetrics seg = computeConnectedSegmentMetrics(segRect, i, count, gap, innerCorner);
        const bool sel = (static_cast<int>(i) == item.selectedIndex);

        Color segBg;
        Color segFg;
        if (sel) {
            if (isThemeSeg) {
                segBg = theme.primaryFixed;
                segFg = theme.onPrimaryFixed;
            } else {
                segBg = theme.highContrast ? theme.accentSolid : theme.primaryContainer;
                segFg = theme.highContrast ? theme.inkOnAccent : theme.onPrimaryContainer;
            }
        } else {
            segBg = hovered ? theme.surfaceContainerHigh
                            : (theme.mode == ThemeMode::Light ? theme.surfaceContainerLowest : theme.surfaceContainer);
            segFg = theme.inkSecondary;
        }

        const std::string p = asymmetricRoundedRectSvgPath(seg.rect, seg.corners);
        out << "<path d=\"" << p << "\" fill=\"" << segBg.toCssRgba() << "\"";
        if (theme.highContrast) {
            out << " stroke=\"" << (sel ? theme.accentBorder.toCssRgba() : theme.borderStrong.toCssRgba())
                << "\" stroke-width=\"" << (sel ? "1.8" : "1.2") << "\"";
        } else if (!sel) {
            out << " stroke=\"" << theme.outlineVariant.withAlpha(0.55f).toCssRgba() << "\" stroke-width=\"0.9\"";
        }
        out << "/>\n";

        if (i < item.options.size()) {
            const float cx = seg.rect.x + seg.rect.w * 0.5f;
            if (isThemeSeg && count == 2 && seg.rect.w >= 64.0f) {
                const IconId icons[2] = {IconId::Sun, IconId::Moon};
                emitIcon(out, icons[i], cx - 22.0f, seg.rect.y + (seg.rect.h - 14.0f) * 0.5f, 14.0f, segFg);
                out << "<text x=\"" << fmtF(cx - 4.0f) << "\" y=\"" << fmtF(seg.rect.y + seg.rect.h * 0.5f + 4.0f)
                    << "\" font-size=\"11.5\" font-weight=\"" << (sel ? "600" : "500") << "\" fill=\""
                    << segFg.toCssRgba() << "\">" << xmlEscape(item.options[i]) << "</text>\n";
            } else {
                out << "<text x=\"" << fmtF(cx) << "\" y=\"" << fmtF(seg.rect.y + seg.rect.h * 0.5f + 4.5f)
                    << "\" text-anchor=\"middle\" font-size=\"" << (isThemeSeg ? "11.5" : "12") << "\" font-weight=\""
                    << (sel ? "600" : "500") << "\" fill=\"" << segFg.toCssRgba() << "\">" << xmlEscape(item.options[i])
                    << "</text>\n";
            }
        }
    }
}

void emitSplitButton(std::ostringstream& out, const LayoutItem& item, bool hovered, const ThemeTokens& theme) {
    const SplitButtonGeometry g =
        computeSplitButtonGeometry(item.rect, theme.radii.segmentedGap, theme.radii.segmentedInnerCorner);
    const Color primaryBg = item.danger
                                ? theme.danger
                                : (item.active ? (theme.highContrast ? theme.accentSolid : theme.primaryContainer)
                                               : (hovered ? theme.surfaceContainerHigh : theme.surfaceContainerLowest));
    const Color secondaryBg = item.danger
                                  ? theme.danger.withAlpha(0.88f)
                                  : (item.active ? (theme.highContrast ? theme.accentSolid : theme.primaryContainer)
                                                 : (hovered ? theme.surfaceContainerHigh : theme.surfaceContainerLow));
    const Color fg = (item.active || item.danger) ? theme.onPrimaryContainer : theme.inkPrimary;

    const std::string pPri = asymmetricRoundedRectSvgPath(g.primaryRect, g.primaryCorners);
    const std::string pSec = asymmetricRoundedRectSvgPath(g.secondaryRect, g.secondaryCorners);
    const bool drawBorder = theme.highContrast || (!item.active && !item.danger);
    const Color strokeCol = theme.highContrast ? theme.borderStrong : theme.outlineVariant;
    const std::string sw = theme.highContrast ? "1.5" : "1";

    out << "<path d=\"" << pPri << "\" fill=\"" << primaryBg.toCssRgba() << "\"";
    if (drawBorder) out << " stroke=\"" << strokeCol.toCssRgba() << "\" stroke-width=\"" << sw << "\"";
    out << "/>\n";
    out << "<path d=\"" << pSec << "\" fill=\"" << secondaryBg.toCssRgba() << "\"";
    if (drawBorder) out << " stroke=\"" << strokeCol.toCssRgba() << "\" stroke-width=\"" << sw << "\"";
    out << "/>\n";

    emitIcon(out, item.icon, g.primaryRect.x + 14.0f, g.primaryRect.y + (g.primaryRect.h - 15.0f) * 0.5f, 15.0f, fg);
    out << "<text x=\"" << fmtF(g.primaryRect.x + 35.0f) << "\" y=\""
        << fmtF(g.primaryRect.y + g.primaryRect.h * 0.5f + 4.5f) << "\" font-size=\"12.5\" font-weight=\"600\" fill=\""
        << fg.toCssRgba() << "\">" << xmlEscape(item.title) << "</text>\n";
    emitIcon(out, item.splitSecondaryIcon, g.secondaryRect.x + (g.secondaryRect.w - 15.0f) * 0.5f,
             g.secondaryRect.y + (g.secondaryRect.h - 15.0f) * 0.5f, 15.0f, fg);
}

void emitCircularProgressRing(std::ostringstream& out, const Rect& bounds, float progress, std::string_view valueText,
                              std::string_view label, const ThemeTokens& theme, float strokeWidth = 12.0f) {
    const CircularProgressRingGeometry g = computeCircularProgressRingGeometry(bounds, progress, strokeWidth);
    const Color trackCol = theme.highContrast ? theme.sliderTrackBg : theme.surfaceContainerHigh;
    const Color arcCol = theme.highContrast ? theme.accentSolid : theme.primaryContainer;

    out << "<circle cx=\"" << fmtF(g.cx) << "\" cy=\"" << fmtF(g.cy) << "\" r=\"" << fmtF(g.radius)
        << "\" fill=\"none\" stroke=\"" << trackCol.toCssRgba() << "\" stroke-width=\"" << fmtF(g.strokeWidth)
        << "\"/>\n";
    if (g.isFullCircle) {
        out << "<circle cx=\"" << fmtF(g.cx) << "\" cy=\"" << fmtF(g.cy) << "\" r=\"" << fmtF(g.radius)
            << "\" fill=\"none\" stroke=\"" << arcCol.toCssRgba() << "\" stroke-width=\"" << fmtF(g.strokeWidth)
            << "\"/>\n";
    } else if (g.hasProgressArc) {
        out << "<path d=\"M " << fmtF(g.startX) << " " << fmtF(g.startY) << " A " << fmtF(g.radius) << " "
            << fmtF(g.radius) << " 0 " << (g.largeArc ? "1" : "0") << " 1 " << fmtF(g.endX) << " " << fmtF(g.endY)
            << "\" fill=\"none\" stroke=\"" << arcCol.toCssRgba() << "\" stroke-width=\"" << fmtF(g.strokeWidth)
            << "\" stroke-linecap=\"round\"/>\n";
    }

    const float valueFont = std::clamp(g.radius * 0.42f, 14.0f, 32.0f);
    const float labelFont = std::clamp(g.radius * 0.19f, 10.0f, 14.0f);
    if (!valueText.empty()) {
        const float valY = label.empty() ? (g.cy + valueFont * 0.36f) : (g.cy + valueFont * 0.14f);
        out << "<text class=\"tnum\" x=\"" << fmtF(g.cx) << "\" y=\"" << fmtF(valY)
            << "\" text-anchor=\"middle\" font-size=\"" << fmtF(valueFont) << "\" font-weight=\"700\" fill=\""
            << theme.inkPrimary.toCssRgba() << "\">" << xmlEscape(valueText) << "</text>\n";
    }
    if (!label.empty()) {
        out << "<text x=\"" << fmtF(g.cx) << "\" y=\"" << fmtF(g.cy + valueFont * 0.85f)
            << "\" text-anchor=\"middle\" font-size=\"" << fmtF(labelFont) << "\" font-weight=\"500\" fill=\""
            << theme.inkSecondary.toCssRgba() << "\">" << xmlEscape(label) << "</text>\n";
    }
}

void emitLiveIslandPreview(std::ostringstream& out, const Rect& stage, const ControlCenterState& state,
                           const ThemeTokens& theme, bool compactStrip) {
    const auto& s = state.store.settings();
    const float alpha =
        state.live.islandVisible ? std::clamp(static_cast<float>(s.islandOpacity) / 100.0f, 0.30f, 1.0f) : 0.28f;

    const bool isLightMat = (s.islandMaterial == "LightField");
    const bool isAcrylic = (s.islandMaterial == "AcrylicClassic");
    const std::string fillGrad = isLightMat  ? "url(#islandLightField)"
                                 : isAcrylic ? "url(#islandAcrylic)"
                                             : "url(#islandSmoked)";
    const std::string islandTextPrimary = isLightMat ? "#111827" : "#F8FAFC";
    const std::string islandTextSecondary = isLightMat ? "#4B5563" : "#A6B5CB";
    const std::string islandBorder = isLightMat ? "rgba(15,23,42,0.12)" : "rgba(255,255,255,0.16)";

    const std::string displayTitle =
        !state.live.connected ? "灵动岛未运行" : (state.live.title.empty() ? "灵动岛待机中" : state.live.title);
    const std::string displayArtist =
        !state.live.connected ? "离线配置模式" : (state.live.artist.empty() ? "DotIsle" : state.live.artist);
    const std::string displayLine = !state.live.connected
                                        ? "点击「启动灵动岛」恢复实时联动"
                                        : (state.live.currentLine.empty() ? "暂无媒体播放" : state.live.currentLine);

    if (compactStrip) {
        // Miniature live capsule on left side of compact header strip
        const float w = std::clamp(static_cast<float>(s.compactWidth) * 0.78f, 172.0f, 252.0f);
        const float h = 44.0f;
        const float ix = stage.x;
        const float iy = stage.y + (stage.h - h) * 0.5f;
        const float rad = std::clamp(static_cast<float>(s.capsuleCornerRadius), 10.0f, h * 0.5f);
        const std::string p = squircleSvgPath(ix, iy, w, h, rad);

        out << "<g opacity=\"" << fmtF(alpha) << "\">";
        out << "<path d=\"" << p << "\" fill=\"" << fillGrad << "\" filter=\"url(#islandShadow)\"/>";
        out << "<path d=\"" << p << "\" fill=\"none\" stroke=\"" << islandBorder << "\" stroke-width=\"1\"/>";
        // Mini album art squircle
        const std::string artP = squircleSvgPath(ix + 8.0f, iy + 8.0f, 28.0f, 28.0f, 8.0f);
        out << "<path d=\"" << artP << "\" fill=\"url(#albumGrad)\"/>";
        out << "<circle cx=\"" << fmtF(ix + 22.0f) << "\" cy=\"" << fmtF(iy + 22.0f)
            << "\" r=\"4.5\" fill=\"rgba(255,255,255,0.85)\"/>";
        // Mini title + lyric
        out << "<text x=\"" << fmtF(ix + 44.0f) << "\" y=\"" << fmtF(iy + 19.5f)
            << "\" font-size=\"11.5\" font-weight=\"600\" fill=\"" << islandTextPrimary << "\">"
            << xmlEscape(displayTitle) << "</text>";
        out << "<text x=\"" << fmtF(ix + 44.0f) << "\" y=\"" << fmtF(iy + 33.5f) << "\" font-size=\"10\" fill=\""
            << islandTextSecondary << "\">" << xmlEscape(displayArtist) << "</text>";
        // Equalizer bars on right
        const float eqX = ix + w - 26.0f;
        const float eqHeights[3] = {8.0f, 14.0f, 10.0f};
        for (int i = 0; i < 3; ++i) {
            const float bh = eqHeights[i];
            out << "<rect x=\"" << fmtF(eqX + static_cast<float>(i) * 5.0f) << "\" y=\"" << fmtF(iy + (h - bh) * 0.5f)
                << "\" width=\"2.6\" height=\"" << fmtF(bh) << "\" rx=\"1.3\" fill=\"#60A5FA\"/>";
        }
        out << "</g>\n";
        return;
    }

    // Full Hero Ambient Stage
    const std::string stagePath = squircleSvgPath(stage.x, stage.y, stage.w, stage.h,
                                                  dotisle::geometry::concentricInnerRadius(theme.radii.heroCard, 8.0f));
    out << "<path d=\"" << stagePath << "\" fill=\"url(#heroStageBg)\"/>\n";
    out << "<path d=\"" << stagePath << "\" fill=\"url(#heroStageGlow)\"/>\n";
    out << "<path d=\"" << stagePath << "\" fill=\"none\" stroke=\"" << theme.heroStageBorder.toCssRgba()
        << "\" stroke-width=\"1\"/>\n";

    // Subtle simulated desktop top bezel line (or side indicator when Side docked)
    if (s.dockMode == "Side") {
        out << "<rect x=\"" << fmtF(stage.x + 12.0f) << "\" y=\"" << fmtF(stage.y + 24.0f) << "\" width=\"3\" height=\""
            << fmtF(stage.h - 48.0f) << "\" rx=\"1.5\" fill=\"" << theme.accentSolid.withAlpha(0.32f).toCssRgba()
            << "\"/>\n";
    } else if (s.dockMode == "Taskbar") {
        out << "<rect x=\"" << fmtF(stage.x + 32.0f) << "\" y=\"" << fmtF(stage.bottom() - 10.0f) << "\" width=\""
            << fmtF(stage.w - 64.0f) << "\" height=\"3\" rx=\"1.5\" fill=\""
            << theme.inkTertiary.withAlpha(0.25f).toCssRgba() << "\"/>\n";
    } else {
        out << "<rect x=\"" << fmtF(stage.x + stage.w * 0.5f - 64.0f) << "\" y=\"" << fmtF(stage.y + 8.0f)
            << "\" width=\"128\" height=\"3\" rx=\"1.5\" fill=\"" << theme.inkTertiary.withAlpha(0.22f).toCssRgba()
            << "\"/>\n";
    }

    out << "<g opacity=\"" << fmtF(alpha) << "\">\n";
    if (state.live.expanded) {
        // Expanded Dynamic Island Music & Lyric Card
        const float iw = std::min(stage.w - 64.0f, 432.0f);
        const float ih = 122.0f;
        const float ix = stage.x + (stage.w - iw) * 0.5f;
        const float iy = stage.y + (stage.h - ih) * 0.5f + 2.0f;
        const float rad = std::clamp(static_cast<float>(s.capsuleCornerRadius) + 8.0f, 18.0f, 34.0f);
        const std::string p = squircleSvgPath(ix, iy, iw, ih, rad);

        out << "<path d=\"" << p << "\" fill=\"" << fillGrad << "\" filter=\"url(#islandShadow)\"/>\n";
        out << "<path d=\"" << p << "\" fill=\"none\" stroke=\"" << islandBorder << "\" stroke-width=\"1.1\"/>\n";

        // Album Art Cover (62x62 squircle)
        const std::string artP = squircleSvgPath(ix + 16.0f, iy + 16.0f, 62.0f, 62.0f, 15.0f);
        out << "<path d=\"" << artP << "\" fill=\"url(#albumGrad)\"/>\n";
        out << "<circle cx=\"" << fmtF(ix + 47.0f) << "\" cy=\"" << fmtF(iy + 47.0f)
            << "\" r=\"13\" fill=\"rgba(255,255,255,0.18)\"/>\n";
        out << "<circle cx=\"" << fmtF(ix + 47.0f) << "\" cy=\"" << fmtF(iy + 47.0f)
            << "\" r=\"5\" fill=\"rgba(255,255,255,0.92)\"/>\n";

        // Track title, artist, lyric
        out << "<text x=\"" << fmtF(ix + 92.0f) << "\" y=\"" << fmtF(iy + 35.0f)
            << "\" font-size=\"15.5\" font-weight=\"600\" fill=\"" << islandTextPrimary << "\">"
            << xmlEscape(displayTitle) << "</text>\n";
        out << "<text x=\"" << fmtF(ix + 92.0f) << "\" y=\"" << fmtF(iy + 53.0f) << "\" font-size=\"12\" fill=\""
            << islandTextSecondary << "\">" << xmlEscape(displayArtist) << "</text>\n";
        out << "<text x=\"" << fmtF(ix + 92.0f) << "\" y=\"" << fmtF(iy + 73.0f)
            << "\" font-size=\"12.5\" font-weight=\"500\" fill=\"#7CC2FF\">" << xmlEscape(displayLine) << "</text>\n";

        // Waveform on top-right
        const float eqX = ix + iw - 42.0f;
        const float eqH[4] = {10.0f, 18.0f, 13.0f, 8.0f};
        for (int i = 0; i < 4; ++i) {
            out << "<rect x=\"" << fmtF(eqX + static_cast<float>(i) * 5.5f) << "\" y=\""
                << fmtF(iy + 34.0f - eqH[i] * 0.5f) << "\" width=\"3\" height=\"" << fmtF(eqH[i])
                << "\" rx=\"1.5\" fill=\"url(#accentGrad)\"/>\n";
        }

        // Progress bar at bottom
        const float pbX = ix + 16.0f;
        const float pbY = iy + ih - 22.0f;
        const float pbW = iw - 32.0f;
        const float prog =
            std::clamp(static_cast<float>(state.live.position / std::max(1.0, state.live.duration)), 0.08f, 0.95f);
        out << "<rect x=\"" << fmtF(pbX) << "\" y=\"" << fmtF(pbY) << "\" width=\"" << fmtF(pbW)
            << "\" height=\"5\" rx=\"2.5\" fill=\"" << (isLightMat ? "rgba(15,23,42,0.12)" : "rgba(255,255,255,0.14)")
            << "\"/>\n";
        out << "<rect x=\"" << fmtF(pbX) << "\" y=\"" << fmtF(pbY) << "\" width=\"" << fmtF(pbW * prog)
            << "\" height=\"5\" rx=\"2.5\" fill=\"url(#accentGrad)\"/>\n";
    } else if (s.persistent.enabled && s.persistent.stripStyle == "pill_grouped") {
        // Stage 2: Persistent Mode Plan A — 42px M3E Pill-Capsule Grouped Bar live preview
        const auto& pb = s.persistent;
        const bool pillDark =
            (pb.pillTheme == "dark")
                ? true
                : ((pb.pillTheme == "light") ? false : (theme.mode == ThemeMode::Dark || !isLightMat));
        const std::string outerFill = pillDark ? "rgba(27,29,36,0.92)" : "rgba(255,255,255,0.90)";
        const std::string outerStroke = pillDark ? "rgba(255,255,255,0.14)" : "rgba(15,23,42,0.11)";
        const std::string subFill = pillDark ? "rgba(255,255,255,0.068)" : "rgba(15,23,42,0.048)";
        const std::string subBorder = pillDark ? "rgba(255,255,255,0.08)" : "rgba(15,23,42,0.07)";
        const std::string mediaFill =
            pb.monetTint ? (pillDark ? "rgba(46,58,89,0.78)" : "rgba(232,238,255,0.94)") : subFill;
        const std::string mediaStroke =
            pb.monetTint ? (pillDark ? "rgba(168,199,250,0.22)" : "rgba(37,99,235,0.18)") : subBorder;
        const std::string fgPri = pillDark ? "#F3F4F6" : "#111827";
        const std::string fgSec = pillDark ? "#9CA3AF" : "#4B5563";
        const std::string ringTrack = pillDark ? "rgba(255,255,255,0.13)" : "rgba(15,23,42,0.12)";
        const std::string cCol = pillDark ? "#22D3EE" : "#0891B2";
        const std::string gCol = pillDark ? "#818CF8" : "#4F46E5";
        const std::string mCol = pillDark ? "#60A5FA" : "#3B5BA9";

        const bool hasTelemetry = (pb.showCpu || pb.showGpu || pb.showMemory || pb.showNetwork);
        const bool hasEnv = (pb.showClock || pb.showWeather || pb.showMic || pb.showPin);

        struct PillGrp {
            std::string kind;
            float w = 0.0f;
        };
        std::vector<PillGrp> groups;
        for (const auto& g : pb.groupOrder) {
            if (g == "media" && pb.showMedia) {
                groups.push_back({"media", 196.0f});
            } else if (g == "telemetry" && hasTelemetry) {
                float tw = 16.0f;
                int cnt = 0;
                if (pb.showCpu) {
                    tw += 60.0f;
                    ++cnt;
                }
                if (pb.showGpu) {
                    tw += 60.0f;
                    ++cnt;
                }
                if (pb.showMemory) {
                    tw += 60.0f;
                    ++cnt;
                }
                if (pb.showNetwork) {
                    tw += 58.0f;
                    ++cnt;
                }
                if (cnt > 1) tw += static_cast<float>(cnt - 1) * 7.0f;
                groups.push_back({"telemetry", tw});
            } else if (g == "env" && hasEnv) {
                float ew = 16.0f;
                int cnt = 0;
                if (pb.showClock) {
                    ew += 40.0f;
                    ++cnt;
                }
                if (pb.showWeather) {
                    ew += 32.0f;
                    ++cnt;
                }
                if (pb.showMic) {
                    ew += 24.0f;
                    ++cnt;
                }
                if (pb.showPin) {
                    ew += 24.0f;
                    ++cnt;
                }
                if (cnt > 1) ew += static_cast<float>(cnt - 1) * 6.0f;
                groups.push_back({"env", ew});
            }
        }
        if (groups.empty()) {
            groups.push_back({"env", 96.0f});
        }

        const float outerH = 42.0f;
        const float subH = 34.0f;
        const float gap = 6.0f;
        const float padX = 5.0f;
        float naturalW = padX * 2.0f;
        for (std::size_t i = 0; i < groups.size(); ++i) {
            naturalW += groups[i].w;
            if (i + 1 < groups.size()) naturalW += gap;
        }
        const float maxW = std::max(240.0f, stage.w - 32.0f);
        const float scale = (naturalW > maxW) ? (maxW / naturalW) : 1.0f;
        const float drawW = naturalW * scale;
        const float ox = stage.x + (stage.w - drawW) * 0.5f;
        const float oy = stage.y + (stage.h - outerH * scale) * 0.5f + 2.0f;

        out << "<g id=\"preview_pill_grouped_bar\" transform=\"translate(" << fmtF(ox) << "," << fmtF(oy) << ") scale("
            << fmtF(scale) << ")\">\n";
        out << "<ellipse cx=\"" << fmtF(naturalW * 0.5f) << "\" cy=\"" << fmtF(outerH * 0.5f + 9.0f) << "\" rx=\""
            << fmtF(naturalW * 0.44f) << "\" ry=\"18\" fill=\"rgba(37,123,255,0.14)\" filter=\"url(#softBlur)\"/>\n";
        out << "<rect x=\"0\" y=\"0\" width=\"" << fmtF(naturalW) << "\" height=\"" << fmtF(outerH)
            << "\" rx=\"21\" fill=\"" << outerFill << "\" stroke=\"" << outerStroke
            << "\" stroke-width=\"1\" filter=\"url(#islandShadow)\"/>\n";

        float gx = padX;
        const float gy = 4.0f;
        for (const auto& grp : groups) {
            if (grp.kind == "media") {
                out << "<rect x=\"" << fmtF(gx) << "\" y=\"" << fmtF(gy) << "\" width=\"" << fmtF(grp.w)
                    << "\" height=\"" << fmtF(subH) << "\" rx=\"15\" fill=\"" << mediaFill << "\" stroke=\""
                    << mediaStroke << "\" stroke-width=\"0.9\"/>\n";
                // 24x24 album art
                out << "<rect x=\"" << fmtF(gx + 6.0f) << "\" y=\"" << fmtF(gy + 5.0f)
                    << "\" width=\"24\" height=\"24\" rx=\"8\" fill=\"url(#albumGrad)\"/>\n";
                out << "<circle cx=\"" << fmtF(gx + 18.0f) << "\" cy=\"" << fmtF(gy + 17.0f)
                    << "\" r=\"4\" fill=\"rgba(255,255,255,0.88)\"/>\n";
                const std::string mediaLabel =
                    !state.live.title.empty() ? state.live.title : std::string("稻香 · 周杰伦");
                auto truncUtf8 = [](std::string_view sv, std::size_t maxChars) {
                    std::size_t chars = 0;
                    std::size_t i = 0;
                    while (i < sv.size() && chars < maxChars) {
                        const unsigned char c = static_cast<unsigned char>(sv[i]);
                        std::size_t step = 1;
                        if ((c & 0xE0u) == 0xC0u)
                            step = 2;
                        else if ((c & 0xF0u) == 0xE0u)
                            step = 3;
                        else if ((c & 0xF8u) == 0xF0u)
                            step = 4;
                        if (i + step > sv.size()) break;
                        i += step;
                        ++chars;
                    }
                    return std::string(sv.substr(0, i));
                };
                out << "<text x=\"" << fmtF(gx + 36.0f) << "\" y=\"" << fmtF(gy + 21.0f)
                    << "\" font-size=\"11.5\" font-weight=\"600\" fill=\"" << fgPri << "\">"
                    << xmlEscape(truncUtf8(mediaLabel, 10)) << "</text>\n";
                const float eqX = gx + grp.w - 28.0f;
                const float eqH[4] = {7.0f, 13.0f, 9.5f, 12.0f};
                for (int i = 0; i < 4; ++i) {
                    out << "<rect x=\"" << fmtF(eqX + static_cast<float>(i) * 4.5f) << "\" y=\""
                        << fmtF(gy + (subH - eqH[i]) * 0.5f) << "\" width=\"2.4\" height=\"" << fmtF(eqH[i])
                        << "\" rx=\"1.2\" fill=\"" << (pillDark ? "#A8C7FA" : "#2563EB") << "\"/>\n";
                }
            } else if (grp.kind == "telemetry") {
                out << "<rect x=\"" << fmtF(gx) << "\" y=\"" << fmtF(gy) << "\" width=\"" << fmtF(grp.w)
                    << "\" height=\"" << fmtF(subH) << "\" rx=\"15\" fill=\"" << subFill << "\" stroke=\"" << subBorder
                    << "\" stroke-width=\"0.9\"/>\n";
                float cx = gx + 8.0f;
                auto emitRingMetric = [&](const char* letter, int pct, const std::string& subTxt,
                                          const std::string& col) {
                    const float r = 7.5f;
                    const float circ = 47.12f;
                    const float dash = circ * std::clamp(static_cast<float>(pct) / 100.0f, 0.05f, 1.0f);
                    const float rcx = cx + 9.0f;
                    const float rcy = gy + 17.0f;
                    out << "<circle cx=\"" << fmtF(rcx) << "\" cy=\"" << fmtF(rcy) << "\" r=\"" << fmtF(r)
                        << "\" fill=\"none\" stroke=\"" << ringTrack << "\" stroke-width=\"2.2\"/>\n";
                    out << "<circle cx=\"" << fmtF(rcx) << "\" cy=\"" << fmtF(rcy) << "\" r=\"" << fmtF(r)
                        << "\" fill=\"none\" stroke=\"" << col << "\" stroke-width=\"2.2\" stroke-dasharray=\""
                        << fmtF(dash) << " " << fmtF(circ) << "\" stroke-linecap=\"round\" transform=\"rotate(-90 "
                        << fmtF(rcx) << " " << fmtF(rcy) << ")\"/>\n";
                    out << "<text x=\"" << fmtF(rcx) << "\" y=\"" << fmtF(rcy + 3.0f)
                        << "\" text-anchor=\"middle\" font-size=\"8\" font-weight=\"700\" fill=\"" << col << "\">"
                        << letter << "</text>\n";
                    out << "<text class=\"tnum\" x=\"" << fmtF(cx + 21.0f) << "\" y=\"" << fmtF(gy + 15.0f)
                        << "\" font-size=\"10.5\" font-weight=\"700\" fill=\"" << fgPri << "\">" << pct << "%</text>\n";
                    out << "<text class=\"tnum\" x=\"" << fmtF(cx + 21.0f) << "\" y=\"" << fmtF(gy + 25.5f)
                        << "\" font-size=\"8.2\" fill=\"" << fgSec << "\">" << xmlEscape(subTxt) << "</text>\n";
                    cx += 67.0f;
                };
                if (pb.showCpu) {
                    emitRingMetric("C", static_cast<int>(std::lround(state.live.residentCpu)), "3.8G", cCol);
                }
                if (pb.showGpu) {
                    emitRingMetric("G", static_cast<int>(std::lround(state.live.residentGpu)), "5.4G", gCol);
                }
                if (pb.showMemory) {
                    emitRingMetric("M", static_cast<int>(std::lround(state.live.residentMem)), "20.5G", mCol);
                }
                if (pb.showNetwork) {
                    out << "<text class=\"tnum\" x=\"" << fmtF(cx) << "\" y=\"" << fmtF(gy + 15.0f)
                        << "\" font-size=\"8.8\" font-weight=\"600\" fill=\"" << cCol << "\">↑128K</text>\n";
                    out << "<text class=\"tnum\" x=\"" << fmtF(cx) << "\" y=\"" << fmtF(gy + 25.5f)
                        << "\" font-size=\"8.8\" font-weight=\"600\" fill=\"" << gCol << "\">↓1.4M</text>\n";
                }
            } else if (grp.kind == "env") {
                out << "<rect x=\"" << fmtF(gx) << "\" y=\"" << fmtF(gy) << "\" width=\"" << fmtF(grp.w)
                    << "\" height=\"" << fmtF(subH) << "\" rx=\"15\" fill=\"" << subFill << "\" stroke=\"" << subBorder
                    << "\" stroke-width=\"0.9\"/>\n";
                float ex = gx + 8.0f;
                if (pb.showClock) {
                    out << "<text class=\"tnum\" x=\"" << fmtF(ex) << "\" y=\"" << fmtF(gy + 21.0f)
                        << "\" font-size=\"11.5\" font-weight=\"700\" fill=\"" << fgPri << "\">21:08</text>\n";
                    ex += 46.0f;
                }
                if (pb.showWeather) {
                    out << "<text class=\"tnum\" x=\"" << fmtF(ex) << "\" y=\"" << fmtF(gy + 21.0f)
                        << "\" font-size=\"11\" font-weight=\"600\" fill=\"" << fgSec << "\">"
                        << static_cast<int>(std::lround(state.live.residentWeatherTemp)) << "°</text>\n";
                    ex += 36.0f;
                }
                if (pb.showMic) {
                    const std::string micBg = state.live.residentMicMuted
                                                  ? "rgba(239,68,68,0.22)"
                                                  : (pillDark ? "rgba(255,255,255,0.10)" : "rgba(15,23,42,0.08)");
                    const std::string micFg = state.live.residentMicMuted ? "#F87171" : fgPri;
                    out << "<circle cx=\"" << fmtF(ex + 12.0f) << "\" cy=\"" << fmtF(gy + 17.0f)
                        << "\" r=\"12\" fill=\"" << micBg << "\"/>\n";
                    out << "<rect x=\"" << fmtF(ex + 9.5f) << "\" y=\"" << fmtF(gy + 11.5f)
                        << "\" width=\"5\" height=\"8\" rx=\"2.5\" fill=\"" << micFg << "\"/>\n";
                    out << "<line x1=\"" << fmtF(ex + 12.0f) << "\" y1=\"" << fmtF(gy + 20.5f) << "\" x2=\""
                        << fmtF(ex + 12.0f) << "\" y2=\"" << fmtF(gy + 23.0f) << "\" stroke=\"" << micFg
                        << "\" stroke-width=\"1.4\"/>\n";
                    ex += 30.0f;
                }
                if (pb.showPin) {
                    out << "<circle cx=\"" << fmtF(ex + 12.0f) << "\" cy=\"" << fmtF(gy + 17.0f)
                        << "\" r=\"12\" fill=\"" << (pillDark ? "rgba(168,199,250,0.22)" : "rgba(37,99,235,0.14)")
                        << "\"/>\n";
                    out << "<circle cx=\"" << fmtF(ex + 12.0f) << "\" cy=\"" << fmtF(gy + 15.5f) << "\" r=\"3\" fill=\""
                        << (pillDark ? "#A8C7FA" : "#2563EB") << "\"/>\n";
                    out << "<line x1=\"" << fmtF(ex + 12.0f) << "\" y1=\"" << fmtF(gy + 18.5f) << "\" x2=\""
                        << fmtF(ex + 12.0f) << "\" y2=\"" << fmtF(gy + 22.5f) << "\" stroke=\""
                        << (pillDark ? "#A8C7FA" : "#2563EB") << "\" stroke-width=\"1.5\"/>\n";
                }
            }
            gx += grp.w + gap;
        }
        out << "</g>\n";
    } else {
        // Sleek Dynamic Island Capsule Preview (reacting to CompactWidth & CapsuleCornerRadius)
        const float iw =
            std::clamp(static_cast<float>(s.compactWidth) * 1.18f, 240.0f, std::min(stage.w - 64.0f, 440.0f));
        const float ih = 56.0f;
        const float ix = stage.x + (stage.w - iw) * 0.5f;
        const float iy = stage.y + (stage.h - ih) * 0.5f + 2.0f;
        const float rad = std::clamp(static_cast<float>(s.capsuleCornerRadius), 8.0f, ih * 0.5f);
        const std::string p = squircleSvgPath(ix, iy, iw, ih, rad);

        // Ambient glow halo beneath capsule
        out << "<ellipse cx=\"" << fmtF(ix + iw * 0.5f) << "\" cy=\"" << fmtF(iy + ih * 0.5f + 10.0f) << "\" rx=\""
            << fmtF(iw * 0.42f) << "\" ry=\"22\" fill=\"rgba(37,123,255,0.16)\" filter=\"url(#softBlur)\"/>\n";

        out << "<path d=\"" << p << "\" fill=\"" << fillGrad << "\" filter=\"url(#islandShadow)\"/>\n";
        out << "<path d=\"" << p << "\" fill=\"none\" stroke=\"" << islandBorder << "\" stroke-width=\"1.1\"/>\n";

        // Album art squircle
        const std::string artP = squircleSvgPath(ix + 10.0f, iy + 10.0f, 36.0f, 36.0f, std::min(11.0f, rad * 0.55f));
        out << "<path d=\"" << artP << "\" fill=\"url(#albumGrad)\"/>\n";
        out << "<circle cx=\"" << fmtF(ix + 28.0f) << "\" cy=\"" << fmtF(iy + 28.0f)
            << "\" r=\"5.5\" fill=\"rgba(255,255,255,0.88)\"/>\n";

        // Track title + live lyric
        out << "<text x=\"" << fmtF(ix + 56.0f) << "\" y=\"" << fmtF(iy + 25.5f)
            << "\" font-size=\"13.5\" font-weight=\"600\" fill=\"" << islandTextPrimary << "\">"
            << xmlEscape(displayTitle) << "</text>\n";
        out << "<text x=\"" << fmtF(ix + 56.0f) << "\" y=\"" << fmtF(iy + 42.0f) << "\" font-size=\"11\" fill=\""
            << islandTextSecondary << "\">" << xmlEscape(displayLine) << "</text>\n";

        // Luminous acoustic bars
        const float eqX = ix + iw - 34.0f;
        const float eqH[4] = {9.0f, 17.0f, 12.0f, 7.0f};
        for (int i = 0; i < 4; ++i) {
            out << "<rect x=\"" << fmtF(eqX + static_cast<float>(i) * 5.0f) << "\" y=\""
                << fmtF(iy + (ih - eqH[i]) * 0.5f) << "\" width=\"2.8\" height=\"" << fmtF(eqH[i])
                << "\" rx=\"1.4\" fill=\"url(#accentGrad)\"/>\n";
        }
    }
    out << "</g>\n";

    // Subtle overlay pill if island is hidden
    if (!state.live.islandVisible) {
        const float bw = 126.0f, bh = 26.0f;
        const float bx = stage.x + (stage.w - bw) * 0.5f;
        const float by = stage.bottom() - 34.0f;
        out << "<path d=\"" << squircleSvgPath(bx, by, bw, bh, 13.0f) << "\" fill=\""
            << theme.cardBg.withAlpha(0.88f).toCssRgba() << "\" stroke=\"" << theme.cardBorder.toCssRgba() << "\"/>";
        out << "<text x=\"" << fmtF(bx + bw * 0.5f) << "\" y=\"" << fmtF(by + 17.0f)
            << "\" text-anchor=\"middle\" font-size=\"11\" font-weight=\"500\" fill=\""
            << theme.inkSecondary.toCssRgba() << "\">岛体当前已隐藏</text>\n";
    }
}

void emitWidgetArchetypeThumb(std::ostringstream& out, const Rect& box, WidgetPreviewArchetype archetype, bool active,
                              const ThemeTokens& theme) {
    const float rad = std::min(13.0f, box.w * 0.28f);
    const std::string bg = active ? "url(#accentGrad)"
                                  : (theme.mode == ThemeMode::Light ? "rgba(236,243,254,0.92)" : "rgba(32,43,66,0.92)");
    const Color fg = active ? theme.inkOnAccent : theme.accentSolid;
    const Color fgSoft = active ? Color::fromHex(0xFFFFFF, 0.42f) : theme.accentSolid.withAlpha(0.28f);

    out << "<path d=\"" << squircleSvgPath(box.x, box.y, box.w, box.h, rad) << "\" fill=\"" << bg << "\"/>\n";
    if (!active) {
        out << "<path d=\"" << squircleSvgPath(box.x, box.y, box.w, box.h, rad) << "\" fill=\"none\" stroke=\""
            << theme.cardBorder.toCssRgba() << "\" stroke-width=\"0.9\"/>\n";
    }

    const float cx = box.x + box.w * 0.5f;
    const float cy = box.y + box.h * 0.5f;
    const float u = std::min(box.w, box.h);

    switch (archetype) {
    case WidgetPreviewArchetype::ClockDial:
        out << "<circle cx=\"" << fmtF(cx) << "\" cy=\"" << fmtF(cy) << "\" r=\"" << fmtF(u * 0.32f)
            << "\" fill=\"none\" stroke=\"" << fgSoft.toCssRgba() << "\" stroke-width=\"2.2\"/>\n";
        out << "<path d=\"M " << fmtF(cx) << " " << fmtF(cy - u * 0.19f) << " L " << fmtF(cx) << " " << fmtF(cy)
            << " L " << fmtF(cx + u * 0.14f) << " " << fmtF(cy + u * 0.08f) << "\" fill=\"none\" stroke=\""
            << fg.toCssRgba() << "\" stroke-width=\"2.2\" stroke-linecap=\"round\" stroke-linejoin=\"round\"/>\n";
        out << "<circle cx=\"" << fmtF(cx) << "\" cy=\"" << fmtF(cy) << "\" r=\"2.1\" fill=\"" << fg.toCssRgba()
            << "\"/>\n";
        break;

    case WidgetPreviewArchetype::CalendarGrid: {
        const float rx = box.x + u * 0.20f, ry = box.y + u * 0.21f;
        const float rw = u * 0.60f, rh = u * 0.58f;
        out << "<rect x=\"" << fmtF(rx) << "\" y=\"" << fmtF(ry) << "\" width=\"" << fmtF(rw) << "\" height=\""
            << fmtF(rh) << "\" rx=\"5\" fill=\"none\" stroke=\"" << fg.toCssRgba() << "\" stroke-width=\"1.8\"/>\n";
        out << "<rect x=\"" << fmtF(rx) << "\" y=\"" << fmtF(ry) << "\" width=\"" << fmtF(rw) << "\" height=\""
            << fmtF(rh * 0.30f) << "\" rx=\"3\" fill=\"" << fgSoft.toCssRgba() << "\"/>\n";
        for (int r = 0; r < 2; ++r) {
            for (int c = 0; c < 3; ++c) {
                out << "<circle cx=\"" << fmtF(rx + rw * (0.25f + c * 0.25f)) << "\" cy=\""
                    << fmtF(ry + rh * (0.56f + r * 0.24f)) << "\" r=\"1.8\" fill=\"" << fg.toCssRgba() << "\"/>\n";
            }
        }
        break;
    }

    case WidgetPreviewArchetype::MusicWave: {
        const float heights[4] = {0.26f, 0.50f, 0.38f, 0.22f};
        const float barW = 3.6f;
        const float gap = 4.2f;
        const float totalW = barW * 4.0f + gap * 3.0f;
        const float startX = cx - totalW * 0.5f;
        for (int i = 0; i < 4; ++i) {
            const float bh = u * heights[i];
            out << "<rect x=\"" << fmtF(startX + i * (barW + gap)) << "\" y=\"" << fmtF(cy - bh * 0.5f) << "\" width=\""
                << fmtF(barW) << "\" height=\"" << fmtF(bh) << "\" rx=\"1.8\" fill=\""
                << (i % 2 == 0 ? fg.toCssRgba() : fgSoft.toCssRgba()) << "\"/>\n";
        }
        break;
    }

    case WidgetPreviewArchetype::SystemRings:
        out << "<circle cx=\"" << fmtF(cx) << "\" cy=\"" << fmtF(cy) << "\" r=\"" << fmtF(u * 0.31f)
            << "\" fill=\"none\" stroke=\"" << fgSoft.toCssRgba() << "\" stroke-width=\"3.2\"/>\n";
        out << "<path d=\"M " << fmtF(cx) << " " << fmtF(cy - u * 0.31f) << " A " << fmtF(u * 0.31f) << " "
            << fmtF(u * 0.31f) << " 0 1 1 " << fmtF(cx - u * 0.24f) << " " << fmtF(cy + u * 0.19f)
            << "\" fill=\"none\" stroke=\"" << fg.toCssRgba() << "\" stroke-width=\"3.2\" stroke-linecap=\"round\"/>\n";
        out << "<circle cx=\"" << fmtF(cx) << "\" cy=\"" << fmtF(cy) << "\" r=\"" << fmtF(u * 0.15f)
            << "\" fill=\"none\" stroke=\"" << fg.toCssRgba() << "\" stroke-width=\"2.2\" opacity=\"0.78\"/>\n";
        break;

    case WidgetPreviewArchetype::WeatherSun:
        out << "<circle cx=\"" << fmtF(cx + u * 0.10f) << "\" cy=\"" << fmtF(cy - u * 0.10f) << "\" r=\""
            << fmtF(u * 0.14f) << "\" fill=\"" << (active ? "#FDE047" : "#F59E0B") << "\"/>\n";
        out << "<rect x=\"" << fmtF(cx - u * 0.28f) << "\" y=\"" << fmtF(cy - u * 0.01f) << "\" width=\""
            << fmtF(u * 0.52f) << "\" height=\"" << fmtF(u * 0.24f) << "\" rx=\"" << fmtF(u * 0.12f) << "\" fill=\""
            << fg.toCssRgba() << "\"/>\n";
        out << "<circle cx=\"" << fmtF(cx - u * 0.08f) << "\" cy=\"" << fmtF(cy - u * 0.02f) << "\" r=\""
            << fmtF(u * 0.14f) << "\" fill=\"" << fg.toCssRgba() << "\"/>\n";
        break;

    case WidgetPreviewArchetype::QuickMatrix: {
        const float cell = u * 0.24f;
        const float g = u * 0.08f;
        const float ox = cx - cell - g * 0.5f;
        const float oy = cy - cell - g * 0.5f;
        for (int r = 0; r < 2; ++r) {
            for (int c = 0; c < 2; ++c) {
                const bool accentCell = (r == 0 && c == 0) || (r == 1 && c == 1);
                out << "<rect x=\"" << fmtF(ox + c * (cell + g)) << "\" y=\"" << fmtF(oy + r * (cell + g))
                    << "\" width=\"" << fmtF(cell) << "\" height=\"" << fmtF(cell) << "\" rx=\"3.5\" fill=\""
                    << (accentCell ? fg.toCssRgba() : fgSoft.toCssRgba()) << "\"/>\n";
            }
        }
        break;
    }
    }
}

} // namespace

std::string renderControlCenterSvg(const ControlCenterState& state, const LayoutTree& tree, const ThemeTokens& theme,
                                   const std::string& fontDirUri) {
    std::ostringstream out;
    const float w = tree.viewportWidth;
    const float h = tree.viewportHeight;

    out << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"" << fmtF(w) << "\" height=\"" << fmtF(h)
        << "\" viewBox=\"0 0 " << fmtF(w) << " " << fmtF(h) << "\">\n";

    // Definitions: fonts, gradients, shadows, clips
    out << "<defs>\n";
    if (!fontDirUri.empty()) {
        out << "<style>\n"
            << "@font-face { font-family: 'DotIsleSans'; src: url('" << fontDirUri
            << "/GoogleSansFlex-Regular.ttf'); font-weight: 400; }\n"
            << "@font-face { font-family: 'DotIsleSans'; src: url('" << fontDirUri
            << "/GoogleSansFlex-Medium.ttf'); font-weight: 500; }\n"
            << "@font-face { font-family: 'DotIsleSans'; src: url('" << fontDirUri
            << "/GoogleSansFlex-SemiBold.ttf'); font-weight: 600; }\n"
            << "@font-face { font-family: 'DotIsleSans'; src: url('" << fontDirUri
            << "/GoogleSansFlex-Bold.ttf'); font-weight: 700; }\n"
            << "@font-face { font-family: 'DotIsleCJK'; src: url('" << fontDirUri
            << "/NotoSansSC.ttf'); font-weight: 100 900; }\n"
            << "text { font-family: 'DotIsleSans', 'DotIsleCJK', 'Segoe UI Variable', 'Microsoft YaHei UI', "
               "sans-serif; }\n"
            << ".tnum { font-variant-numeric: tabular-nums; font-feature-settings: 'tnum' 1; }\n"
            << "</style>\n";
    } else {
        out << "<style>text { font-family: 'Segoe UI Variable', 'Noto Sans SC', 'Microsoft YaHei UI', sans-serif; } "
               ".tnum { font-variant-numeric: tabular-nums; font-feature-settings: 'tnum' 1; }</style>\n";
    }

    // Ambient canvas radial glows
    out << "<radialGradient id=\"ambientTL\" cx=\"0.08\" cy=\"0.05\" r=\"0.62\">\n"
        << "  <stop offset=\"0%\" stop-color=\"" << theme.ambientGlowTopLeft.toCssHex() << "\" stop-opacity=\""
        << fmtF(theme.ambientGlowTopLeft.a) << "\"/>\n"
        << "  <stop offset=\"100%\" stop-color=\"" << theme.canvasBg.toCssHex() << "\" stop-opacity=\"0\"/>\n"
        << "</radialGradient>\n";
    out << "<radialGradient id=\"ambientBR\" cx=\"0.92\" cy=\"0.94\" r=\"0.55\">\n"
        << "  <stop offset=\"0%\" stop-color=\"" << theme.ambientGlowBottomRight.toCssHex() << "\" stop-opacity=\""
        << fmtF(theme.ambientGlowBottomRight.a) << "\"/>\n"
        << "  <stop offset=\"100%\" stop-color=\"" << theme.canvasBg.toCssHex() << "\" stop-opacity=\"0\"/>\n"
        << "</radialGradient>\n";

    // ColorOS 17 Luminous Blue Accent Gradient
    out << "<linearGradient id=\"accentGrad\" x1=\"0\" y1=\"0\" x2=\"1\" y2=\"1\">\n"
        << "  <stop offset=\"0%\" stop-color=\"" << theme.accentGradient.start.toCssHex() << "\"/>\n"
        << "  <stop offset=\"100%\" stop-color=\"" << theme.accentGradient.end.toCssHex() << "\"/>\n"
        << "</linearGradient>\n";

    // Top specular rim gradient
    out << "<linearGradient id=\"specularStroke\" x1=\"0\" y1=\"0\" x2=\"0\" y2=\"1\">\n"
        << "  <stop offset=\"0%\" stop-color=\"" << theme.cardSpecularTop.toCssHex() << "\" stop-opacity=\""
        << fmtF(theme.cardSpecularTop.a) << "\"/>\n"
        << "  <stop offset=\"28%\" stop-color=\"" << theme.cardSpecularTop.toCssHex() << "\" stop-opacity=\"0\"/>\n"
        << "</linearGradient>\n";

    // Hero stage background & glow
    out << "<linearGradient id=\"heroStageBg\" x1=\"0\" y1=\"0\" x2=\"0\" y2=\"1\">\n"
        << "  <stop offset=\"0%\" stop-color=\"" << theme.heroStageTop.toCssHex() << "\"/>\n"
        << "  <stop offset=\"100%\" stop-color=\"" << theme.heroStageBottom.toCssHex() << "\"/>\n"
        << "</linearGradient>\n";
    out << "<radialGradient id=\"heroStageGlow\" cx=\"0.5\" cy=\"0.42\" r=\"0.55\">\n"
        << "  <stop offset=\"0%\" stop-color=\"" << theme.heroStageGlow.toCssHex() << "\" stop-opacity=\""
        << fmtF(theme.heroStageGlow.a) << "\"/>\n"
        << "  <stop offset=\"100%\" stop-color=\"" << theme.heroStageBottom.toCssHex() << "\" stop-opacity=\"0\"/>\n"
        << "</radialGradient>\n";

    // Dynamic Island material gradients
    out << "<linearGradient id=\"islandSmoked\" x1=\"0\" y1=\"0\" x2=\"1\" y2=\"1\">\n"
        << "  <stop offset=\"0%\" stop-color=\"#151923\"/>\n"
        << "  <stop offset=\"55%\" stop-color=\"#0E121A\"/>\n"
        << "  <stop offset=\"100%\" stop-color=\"#171E2C\"/>\n"
        << "</linearGradient>\n";
    out << "<linearGradient id=\"islandLightField\" x1=\"0\" y1=\"0\" x2=\"1\" y2=\"1\">\n"
        << "  <stop offset=\"0%\" stop-color=\"#FFFFFF\"/>\n"
        << "  <stop offset=\"100%\" stop-color=\"#EAF1FC\"/>\n"
        << "</linearGradient>\n";
    out << "<linearGradient id=\"islandAcrylic\" x1=\"0\" y1=\"0\" x2=\"1\" y2=\"1\">\n"
        << "  <stop offset=\"0%\" stop-color=\"#2B3548\"/>\n"
        << "  <stop offset=\"100%\" stop-color=\"#1E2636\"/>\n"
        << "</linearGradient>\n";

    // Album cover gradient
    out << "<linearGradient id=\"albumGrad\" x1=\"0\" y1=\"0\" x2=\"1\" y2=\"1\">\n"
        << "  <stop offset=\"0%\" stop-color=\"#38BDF8\"/>\n"
        << "  <stop offset=\"50%\" stop-color=\"#3B82F6\"/>\n"
        << "  <stop offset=\"100%\" stop-color=\"#8B5CF6\"/>\n"
        << "</linearGradient>\n";

    // Multi-pass diffused card shadow filter
    out << "<filter id=\"cardShadow\" x=\"-8%\" y=\"-8%\" width=\"116%\" height=\"124%\">\n"
        << "  <feDropShadow dx=\"0\" dy=\"2\" stdDeviation=\"2.5\" flood-color=\"" << theme.cardShadowNear.toCssHex()
        << "\" flood-opacity=\"" << fmtF(theme.cardShadowNear.a) << "\"/>\n"
        << "  <feDropShadow dx=\"0\" dy=\"10\" stdDeviation=\"12\" flood-color=\"" << theme.cardShadowFar.toCssHex()
        << "\" flood-opacity=\"" << fmtF(theme.cardShadowFar.a) << "\"/>\n"
        << "</filter>\n";

    out << "<filter id=\"accentShadow\" x=\"-10%\" y=\"-12%\" width=\"120%\" height=\"135%\">\n"
        << "  <feDropShadow dx=\"0\" dy=\"6\" stdDeviation=\"8\" flood-color=\"" << theme.accentSolid.toCssHex()
        << "\" flood-opacity=\"" << (theme.mode == ThemeMode::Light ? "0.26" : "0.34") << "\"/>\n"
        << "</filter>\n";

    out << "<filter id=\"islandShadow\" x=\"-12%\" y=\"-18%\" width=\"124%\" height=\"150%\">\n"
        << "  <feDropShadow dx=\"0\" dy=\"12\" stdDeviation=\"14\" flood-color=\"#050914\" flood-opacity=\""
        << (theme.mode == ThemeMode::Light ? "0.22" : "0.52") << "\"/>\n"
        << "</filter>\n";

    out << "<filter id=\"softBlur\" x=\"-30%\" y=\"-30%\" width=\"160%\" height=\"160%\">\n"
        << "  <feGaussianBlur stdDeviation=\"12\"/>\n"
        << "</filter>\n";

    // Content viewport clip
    out << "<clipPath id=\"contentClip\"><rect x=\"" << fmtF(tree.contentViewportRect.x) << "\" y=\""
        << fmtF(tree.contentViewportRect.y) << "\" width=\"" << fmtF(tree.contentViewportRect.w) << "\" height=\""
        << fmtF(tree.contentViewportRect.h) << "\"/></clipPath>\n";

    out << "</defs>\n";

    // 1. Canvas & ambient glow layers
    out << "<rect width=\"" << fmtF(w) << "\" height=\"" << fmtF(h) << "\" fill=\"" << theme.canvasBg.toCssHex()
        << "\"/>\n";
    out << "<rect width=\"" << fmtF(w) << "\" height=\"" << fmtF(h) << "\" fill=\"url(#ambientTL)\"/>\n";
    out << "<rect width=\"" << fmtF(w) << "\" height=\"" << fmtF(h) << "\" fill=\"url(#ambientBR)\"/>\n";

    // 2. Left Frosted Navigation Rail
    const Rect& nav = tree.navRailRect;
    out << "<rect x=\"" << fmtF(nav.x) << "\" y=\"" << fmtF(nav.y) << "\" width=\"" << fmtF(nav.w) << "\" height=\""
        << fmtF(nav.h) << "\" fill=\"" << theme.navRailBg.toCssRgba() << "\"/>\n";
    out << "<line x1=\"" << fmtF(nav.right()) << "\" y1=\"0\" x2=\"" << fmtF(nav.right()) << "\" y2=\"" << fmtF(nav.h)
        << "\" stroke=\"" << theme.navRailBorder.toCssRgba() << "\" stroke-width=\"1\"/>\n";

    // Render helper for non-scrollable (nav rail) and scrollable (content) items
    auto renderItem = [&](const LayoutItem& item) {
        const Rect& r = item.rect;
        const bool isHovered = (state.hoveredId == item.id);

        switch (item.kind) {
        case LayoutItemKind::BrandHeader: {
            out << "<path d=\"" << squircleSvgPath(r.x, r.y, r.w, r.h, item.radius) << "\" fill=\""
                << theme.primaryFixed.toCssRgba() << "\"";
            if (theme.highContrast) {
                out << " stroke=\"" << theme.accentBorder.toCssRgba() << "\" stroke-width=\"1.5\"";
            }
            out << "/>\n";
            const bool compact = (r.h < 46.0f);
            const float padX = compact ? 8.0f : 12.0f;
            const float badgeSize = compact ? 28.0f : 34.0f;
            const float bx = r.x + padX;
            const float by = r.y + (r.h - badgeSize) * 0.5f;
            out << "<path d=\"" << squircleSvgPath(bx, by, badgeSize, badgeSize, compact ? 9.0f : 11.0f)
                << "\" fill=\"url(#accentGrad)\"/>\n";
            const float iconSz = compact ? 16.0f : 19.0f;
            emitIcon(out, item.icon, bx + (badgeSize - iconSz) * 0.5f, by + (badgeSize - iconSz) * 0.5f, iconSz,
                     theme.inkOnAccent);
            const float tx = bx + badgeSize + (compact ? 8.0f : 10.0f);
            if (compact) {
                out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + r.h * 0.5f + 4.5f)
                    << "\" font-size=\"13.5\" font-weight=\"700\" fill=\"" << theme.onPrimaryFixed.toCssRgba() << "\">"
                    << xmlEscape(item.title) << "</text>\n";
            } else {
                out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(by + 14.0f)
                    << "\" font-size=\"14.5\" font-weight=\"700\" fill=\"" << theme.onPrimaryFixed.toCssRgba() << "\">"
                    << xmlEscape(item.title) << "</text>\n";
                out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(by + 29.0f)
                    << "\" font-size=\"10.5\" font-weight=\"500\" fill=\""
                    << theme.onPrimaryFixed.withAlpha(0.78f).toCssRgba() << "\">" << xmlEscape(item.subtitle)
                    << "</text>\n";
            }
            break;
        }

        case LayoutItemKind::NavSectionLabel:
            out << "<text x=\"" << fmtF(r.x + 10.0f) << "\" y=\"" << fmtF(r.y + r.h * 0.5f + 4.0f)
                << "\" font-size=\"10.5\" font-weight=\"600\" letter-spacing=\"0.6\" fill=\""
                << theme.inkTertiary.toCssRgba() << "\">" << xmlEscape(item.title) << "</text>\n";
            break;

        case LayoutItemKind::NavItem: {
            const bool compactPill = (r.w < 140.0f);
            if (item.active) {
                out << "<path d=\"" << squircleSvgPath(r.x, r.y, r.w, r.h, item.radius) << "\" fill=\""
                    << theme.navPillActiveBg.toCssRgba() << "\"";
                if (theme.highContrast) {
                    out << " stroke=\"" << theme.accentBorder.toCssRgba() << "\" stroke-width=\"1.5\"";
                }
                out << "/>\n";
            } else if (isHovered) {
                out << "<path d=\"" << squircleSvgPath(r.x, r.y, r.w, r.h, item.radius) << "\" fill=\""
                    << theme.navPillHoverBg.toCssRgba() << "\"/>\n";
            }
            const Color iconCol = item.active ? theme.navPillActiveText : theme.inkSecondary;
            const Color textCol = item.active ? theme.navPillActiveText : theme.inkPrimary;
            if (compactPill) {
                const float iconSize = 14.0f;
                emitIcon(out, item.icon, r.x + 8.0f, r.y + (r.h - iconSize) * 0.5f, iconSize, iconCol);
                out << "<text x=\"" << fmtF(r.x + 25.0f) << "\" y=\"" << fmtF(r.y + r.h * 0.5f + 4.0f)
                    << "\" font-size=\"11.5\" font-weight=\"" << (item.active ? "600" : "500") << "\" fill=\""
                    << textCol.toCssRgba() << "\">" << xmlEscape(item.title) << "</text>\n";
            } else {
                const float iconSize = 16.0f;
                emitIcon(out, item.icon, r.x + 14.0f, r.y + (r.h - iconSize) * 0.5f, iconSize, iconCol);
                out << "<text x=\"" << fmtF(r.x + 38.0f) << "\" y=\"" << fmtF(r.y + r.h * 0.5f + 4.5f)
                    << "\" font-size=\"13\" font-weight=\"" << (item.active ? "600" : "500") << "\" fill=\""
                    << textCol.toCssRgba() << "\">" << xmlEscape(item.title) << "</text>\n";
            }
            if (!item.badge.empty() && !compactPill) {
                const float bw = 28.0f, bh = 18.0f;
                const float bx = r.right() - bw - 10.0f;
                const float by = r.y + (r.h - bh) * 0.5f;
                out << "<path d=\"" << squircleSvgPath(bx, by, bw, bh, 9.0f) << "\" fill=\""
                    << theme.cardElevatedBg.toCssRgba() << "\" stroke=\"" << theme.cardBorder.toCssRgba()
                    << "\" stroke-width=\"0.8\"/>\n";
                out << "<text x=\"" << fmtF(bx + bw * 0.5f) << "\" y=\"" << fmtF(by + 12.5f)
                    << "\" text-anchor=\"middle\" font-size=\"9.5\" font-weight=\"600\" fill=\""
                    << theme.inkTertiary.toCssRgba() << "\">" << xmlEscape(item.badge) << "</text>\n";
            }
            break;
        }

        case LayoutItemKind::FooterCard: {
            const bool isReconnecting = (item.value > 0.5f);
            const Color pillBg = isHovered && item.interactive ? theme.tileOffHoverBg : theme.cardElevatedBg;
            const Color dotCol = isReconnecting ? theme.accentSolid : (item.active ? theme.success : theme.warning);
            const Color borderCol = theme.highContrast ? dotCol : (isHovered ? theme.accentBorder : theme.cardBorder);
            out << "<path d=\"" << squircleSvgPath(r.x, r.y, r.w, r.h, item.radius) << "\" fill=\""
                << pillBg.toCssRgba() << "\" stroke=\"" << borderCol.toCssRgba() << "\" stroke-width=\""
                << (theme.highContrast ? "1.5" : "1") << "\"/>\n";
            const float dotCx = r.x + 16.0f;
            const float dotCy = r.y + r.h * 0.5f;
            out << "<circle cx=\"" << fmtF(dotCx) << "\" cy=\"" << fmtF(dotCy) << "\" r=\"7\" fill=\""
                << dotCol.withAlpha(0.22f).toCssRgba() << "\"/>\n";
            out << "<circle cx=\"" << fmtF(dotCx) << "\" cy=\"" << fmtF(dotCy) << "\" r=\"3.8\" fill=\""
                << dotCol.toCssRgba() << "\"/>\n";
            out << "<text x=\"" << fmtF(r.x + 28.0f) << "\" y=\"" << fmtF(r.y + 16.0f)
                << "\" font-size=\"11.5\" font-weight=\"600\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(item.title) << "</text>\n";
            out << "<text x=\"" << fmtF(r.x + 28.0f) << "\" y=\"" << fmtF(r.y + 30.0f) << "\" font-size=\"10\" fill=\""
                << theme.inkTertiary.toCssRgba() << "\">" << xmlEscape(item.subtitle) << "</text>\n";
            break;
        }

        case LayoutItemKind::ThemeSegment: {
            emitConnectedButtonGroup(out, item, isHovered, theme);
            break;
        }

        case LayoutItemKind::PageHeader: {
            out << "<text x=\"" << fmtF(r.x) << "\" y=\"" << fmtF(r.y + 24.0f)
                << "\" font-size=\"23\" font-weight=\"700\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(item.title) << "</text>\n";
            out << "<text x=\"" << fmtF(r.x) << "\" y=\"" << fmtF(r.y + 44.0f) << "\" font-size=\"12.5\" fill=\""
                << theme.inkSecondary.toCssRgba() << "\">" << xmlEscape(item.subtitle) << "</text>\n";
            if (!item.badge.empty()) {
                const float bw = 136.0f, bh = 28.0f;
                const float bx = r.right() - bw;
                const float by = r.y + 8.0f;
                const Color bg = item.danger ? theme.warningSoftBg : (item.active ? theme.accentSoftBg : theme.cardBg);
                const Color fg = item.danger ? theme.warning : (item.active ? theme.accentSolid : theme.inkSecondary);
                const Color dot = item.danger ? theme.warning : (item.active ? theme.accentSolid : theme.inkTertiary);
                out << "<path d=\"" << squircleSvgPath(bx, by, bw, bh, 14.0f) << "\" fill=\"" << bg.toCssRgba()
                    << "\" stroke=\""
                    << (item.danger ? theme.warning.withAlpha(0.50f).toCssRgba()
                                    : (item.active ? theme.accentBorder.toCssRgba() : theme.cardBorder.toCssRgba()))
                    << "\" stroke-width=\"1\"/>\n";
                out << "<circle cx=\"" << fmtF(bx + 15.0f) << "\" cy=\"" << fmtF(by + bh * 0.5f)
                    << "\" r=\"3.2\" fill=\"" << dot.toCssRgba() << "\"/>\n";
                out << "<text x=\"" << fmtF(bx + 25.0f) << "\" y=\"" << fmtF(by + 18.0f)
                    << "\" font-size=\"11.5\" font-weight=\"600\" fill=\"" << fg.toCssRgba() << "\">"
                    << xmlEscape(item.badge) << "</text>\n";
            }
            break;
        }

        case LayoutItemKind::GlobalStatusBanner: {
            const Color bg =
                item.danger ? theme.dangerSoftBg : (item.active ? theme.accentSoftBg : theme.warningSoftBg);
            const Color tone = item.danger ? theme.danger : (item.active ? theme.accentSolid : theme.warning);
            const Color borderCol =
                theme.highContrast
                    ? tone
                    : (item.danger ? theme.danger.withAlpha(0.45f)
                                   : (item.active ? theme.accentBorder : theme.warning.withAlpha(0.48f)));
            const std::string p = squircleSvgPath(r.x, r.y, r.w, r.h, item.radius);
            out << "<path d=\"" << p << "\" fill=\"" << bg.toCssRgba() << "\" stroke=\"" << borderCol.toCssRgba()
                << "\" stroke-width=\"" << (theme.highContrast ? "2" : "1") << "\"/>\n";
            const float badgeY = r.y + 14.0f;
            out << "<path d=\"" << squircleSvgPath(r.x + 14.0f, badgeY, 28.0f, 28.0f, 9.0f) << "\" fill=\""
                << (theme.highContrast ? theme.cardBg.toCssRgba() : tone.withAlpha(0.16f).toCssRgba()) << "\"/>\n";
            emitIcon(out, item.icon, r.x + 20.5f, badgeY + 6.5f, 15.0f, tone);
            out << "<text x=\"" << fmtF(r.x + 52.0f) << "\" y=\"" << fmtF(r.y + 25.0f)
                << "\" font-size=\"13\" font-weight=\"600\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(item.title) << "</text>\n";
            out << "<text x=\"" << fmtF(r.x + 52.0f) << "\" y=\"" << fmtF(r.y + 43.0f)
                << "\" font-size=\"11.5\" fill=\"" << theme.inkSecondary.toCssRgba() << "\">"
                << xmlEscape(item.subtitle) << "</text>\n";
            break;
        }

        case LayoutItemKind::HeroPreviewCard: {
            emitCardShell(out, r, item.radius, theme, false);
            // Ambient stage above the bottom bar
            const Rect stage{r.x + 14.0f, r.y + 14.0f, r.w - 28.0f, r.h - 74.0f};
            emitLiveIslandPreview(out, stage, state, theme, false);

            // Bottom-left status pill inside Hero Card
            const float barY = r.bottom() - 48.0f;
            out << "<circle cx=\"" << fmtF(r.x + 24.0f) << "\" cy=\"" << fmtF(barY + 18.0f) << "\" r=\"4\" fill=\""
                << theme.accentSolid.toCssRgba() << "\"/>\n";
            out << "<text x=\"" << fmtF(r.x + 36.0f) << "\" y=\"" << fmtF(barY + 22.5f)
                << "\" font-size=\"12.5\" font-weight=\"600\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(item.badge) << "</text>\n";
            break;
        }

        case LayoutItemKind::HeroActionButton: {
            const std::string p = squircleSvgPath(r.x, r.y, r.w, r.h, item.radius);
            if (item.danger && item.active) {
                out << "<path d=\"" << p << "\" fill=\"" << Color::fromHex(0xDC2626).toCssRgba() << "\"/>\n";
            } else if (item.active) {
                out << "<path d=\"" << p << "\" fill=\"url(#accentGrad)\" filter=\"url(#accentShadow)\"/>\n";
            } else {
                out << "<path d=\"" << p << "\" fill=\""
                    << (isHovered ? theme.tileOffHoverBg.toCssRgba() : theme.tileOffBg.toCssRgba()) << "\" stroke=\""
                    << (item.danger ? Color::fromHex(0xDC2626, 0.45f).toCssRgba() : theme.tileOffBorder.toCssRgba())
                    << "\" stroke-width=\"1\"/>\n";
            }
            const Color fg = item.active ? theme.inkOnAccent
                                         : (item.danger ? Color::fromHex(0xDC2626)
                                                        : (item.interactive ? theme.inkPrimary : theme.inkTertiary));
            emitIcon(out, item.icon, r.x + 14.0f, r.y + (r.h - 15.0f) * 0.5f, 15.0f, fg);
            out << "<text x=\"" << fmtF(r.x + 35.0f) << "\" y=\"" << fmtF(r.y + 22.5f)
                << "\" font-size=\"12.5\" font-weight=\"600\" fill=\"" << fg.toCssRgba() << "\">"
                << xmlEscape(item.title) << "</text>\n";
            break;
        }

        case LayoutItemKind::BentoCard: {
            emitCardShell(out, r, item.radius, theme, false);
            out << "<text x=\"" << fmtF(r.x + 18.0f) << "\" y=\"" << fmtF(r.y + 27.0f)
                << "\" font-size=\"15\" font-weight=\"700\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(item.title) << "</text>\n";
            if (!item.subtitle.empty()) {
                out << "<text x=\"" << fmtF(r.x + 18.0f) << "\" y=\"" << fmtF(r.y + 43.0f)
                    << "\" font-size=\"11.5\" fill=\"" << theme.inkTertiary.toCssRgba() << "\">"
                    << xmlEscape(item.subtitle) << "</text>\n";
            }
            break;
        }

        case LayoutItemKind::QuickToggleTile: {
            const std::string p = squircleSvgPath(r.x, r.y, r.w, r.h, item.radius);
            if (item.active) {
                out << "<path d=\"" << p << "\" fill=\"url(#accentGrad)\" filter=\"url(#accentShadow)\"/>\n";
                const std::string inner =
                    squircleSvgPath(r.x + 0.8f, r.y + 0.8f, r.w - 1.6f, r.h - 1.6f, std::max(0.0f, item.radius - 0.8f));
                out << "<path d=\"" << inner
                    << "\" fill=\"none\" stroke=\"rgba(255,255,255,0.28)\" stroke-width=\"1\"/>\n";
            } else {
                out << "<path d=\"" << p << "\" fill=\""
                    << (isHovered ? theme.tileOffHoverBg.toCssRgba() : theme.tileOffBg.toCssRgba()) << "\" stroke=\""
                    << theme.tileOffBorder.toCssRgba() << "\" stroke-width=\"1\"/>\n";
            }
            // Icon badge inside tile
            const float badgeSize = 36.0f;
            const float bx = r.x + 14.0f;
            const float by = r.y + (r.h - badgeSize) * 0.5f;
            const std::string badgeBg = item.active ? "rgba(255,255,255,0.20)" : theme.tileIconBadgeOffBg.toCssRgba();
            out << "<path d=\"" << squircleSvgPath(bx, by, badgeSize, badgeSize, 11.0f) << "\" fill=\"" << badgeBg
                << "\"/>\n";
            emitIcon(out, item.icon, bx + 9.0f, by + 9.0f, 18.0f, item.active ? theme.inkOnAccent : theme.accentSolid);

            const Color titleCol = item.active ? theme.inkOnAccent : theme.inkPrimary;
            const Color subCol = item.active ? theme.inkOnAccent.withAlpha(0.88f) : theme.inkSecondary;
            out << "<text x=\"" << fmtF(bx + badgeSize + 12.0f) << "\" y=\"" << fmtF(r.y + 37.0f)
                << "\" font-size=\"13.5\" font-weight=\"600\" fill=\"" << titleCol.toCssRgba() << "\">"
                << xmlEscape(item.title) << "</text>\n";
            out << "<text x=\"" << fmtF(bx + badgeSize + 12.0f) << "\" y=\"" << fmtF(r.y + 55.0f)
                << "\" font-size=\"11.5\" fill=\"" << subCol.toCssRgba() << "\">" << xmlEscape(item.subtitle)
                << "</text>\n";
            break;
        }

        case LayoutItemKind::StatusMiniCard: {
            emitCardShell(out, r, item.radius, theme, true);
            const float badgeSize = 30.0f;
            out << "<path d=\"" << squircleSvgPath(r.x + 14.0f, r.y + 13.0f, badgeSize, badgeSize, 10.0f)
                << "\" fill=\"" << theme.accentSoftBg.toCssRgba() << "\"/>\n";
            emitIcon(out, item.icon, r.x + 21.0f, r.y + 20.0f, 16.0f, theme.navPillActiveText);
            out << "<text x=\"" << fmtF(r.x + 14.0f) << "\" y=\"" << fmtF(r.y + 59.0f) << "\" font-size=\"11\" fill=\""
                << theme.inkTertiary.toCssRgba() << "\">" << xmlEscape(item.title) << "</text>\n";
            out << "<text class=\"tnum\" x=\"" << fmtF(r.x + 14.0f) << "\" y=\"" << fmtF(r.y + 77.0f)
                << "\" font-size=\"14\" font-weight=\"700\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(item.valueText) << "</text>\n";
            break;
        }

        case LayoutItemKind::ThickSlider: {
            const bool isFocused = (!state.focusedId.empty() && state.focusedId == item.id);
            emitExpressiveSlider(out, item, isHovered, isFocused, theme);
            break;
        }

        case LayoutItemKind::JumpCard: {
            emitCardShell(out, r, item.radius, theme, false);
            const float badgeSize = 42.0f;
            const float bx = r.x + 16.0f;
            const float by = r.y + (r.h - badgeSize) * 0.5f;
            out << "<path d=\"" << squircleSvgPath(bx, by, badgeSize, badgeSize, 13.0f) << "\" fill=\""
                << theme.accentSoftBg.toCssRgba() << "\"/>\n";
            emitIcon(out, item.icon, bx + 11.0f, by + 11.0f, 20.0f, theme.accentSolid);
            out << "<text x=\"" << fmtF(bx + badgeSize + 14.0f) << "\" y=\"" << fmtF(r.y + 39.0f)
                << "\" font-size=\"14.5\" font-weight=\"700\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(item.title) << "</text>\n";
            out << "<text x=\"" << fmtF(bx + badgeSize + 14.0f) << "\" y=\"" << fmtF(r.y + 58.0f)
                << "\" font-size=\"12\" fill=\"" << theme.inkSecondary.toCssRgba() << "\">" << xmlEscape(item.subtitle)
                << "</text>\n";
            emitIcon(out, IconId::ChevronRight, r.right() - 34.0f, r.y + (r.h - 18.0f) * 0.5f, 18.0f,
                     theme.inkTertiary);
            break;
        }

        case LayoutItemKind::CompactPreviewStrip: {
            emitCardShell(out, r, item.radius, theme, false);
            const Rect miniStage{r.x + 16.0f, r.y + 10.0f, 240.0f, r.h - 20.0f};
            emitLiveIslandPreview(out, miniStage, state, theme, true);
            const float textX = r.x + 258.0f;
            const std::string locale = i18n::resolveLocale(state.store.settings().language);
            out << "<text x=\"" << fmtF(textX) << "\" y=\"" << fmtF(r.y + 31.0f)
                << "\" font-size=\"13.5\" font-weight=\"600\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(i18n::trFor(locale, "cc.island.live_preview", "实时胶囊形态预览")) << "</text>\n";
            out << "<text x=\"" << fmtF(textX) << "\" y=\"" << fmtF(r.y + 50.0f) << "\" font-size=\"12\" fill=\""
                << theme.inkSecondary.toCssRgba() << "\">" << xmlEscape(item.subtitle) << "</text>\n";
            break;
        }

        case LayoutItemKind::SegmentedControl: {
            emitConnectedButtonGroup(out, item, isHovered, theme);
            break;
        }

        case LayoutItemKind::SwitchRow: {
            emitSegmentedListTileBg(out, r, item.segmentPosition, item.active, isHovered, item.danger, theme);
            float textX = r.x + 14.0f;
            if (item.icon != IconId::Overview) {
                const float badgeSize = std::min(30.0f, std::max(22.0f, r.h - 14.0f));
                const Rect ib{r.x + 12.0f, r.y + (r.h - badgeSize) * 0.5f, badgeSize, badgeSize};
                out << "<path d=\"" << squircleSvgPath(ib.x, ib.y, ib.w, ib.h, 10.0f) << "\" fill=\""
                    << (item.active ? theme.primaryFixed.toCssRgba() : theme.surfaceContainerLow.toCssRgba())
                    << "\"/>\n";
                emitIcon(out, item.icon, ib.x + (badgeSize - 15.0f) * 0.5f, ib.y + (badgeSize - 15.0f) * 0.5f, 15.0f,
                         item.active ? theme.navPillActiveText : theme.inkSecondary);
                textX = ib.right() + 10.0f;
            }

            out << "<text x=\"" << fmtF(textX) << "\" y=\"" << fmtF(r.y + r.h * 0.42f)
                << "\" font-size=\"13\" font-weight=\"600\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(item.title) << "</text>\n";
            out << "<text x=\"" << fmtF(textX) << "\" y=\"" << fmtF(r.y + r.h * 0.78f) << "\" font-size=\"11\" fill=\""
                << theme.inkTertiary.toCssRgba() << "\">" << xmlEscape(item.subtitle) << "</text>\n";
            emitCheckmarkSwitch(out, r, item.active, isHovered, theme);
            break;
        }

        case LayoutItemKind::MaterialCard: {
            const std::string p = squircleSvgPath(r.x, r.y, r.w, r.h, item.radius);
            out << "<path d=\"" << p << "\" fill=\""
                << (item.active ? theme.accentSoftBg.toCssRgba() : theme.tileOffBg.toCssRgba()) << "\"/>\n";
            out << "<path d=\"" << p << "\" fill=\"none\" stroke=\""
                << (item.active ? theme.accentSolid.toCssRgba() : theme.tileOffBorder.toCssRgba())
                << "\" stroke-width=\"" << (item.active ? "1.8" : "1") << "\"/>\n";

            // Optical material swatch preview
            const std::string swatchGrad = (item.materialId == "LightField")       ? "url(#islandLightField)"
                                           : (item.materialId == "AcrylicClassic") ? "url(#islandAcrylic)"
                                                                                   : "url(#islandSmoked)";
            const float swX = r.x + 14.0f, swY = r.y + 14.0f, swW = 54.0f, swH = 30.0f;
            out << "<path d=\"" << squircleSvgPath(swX, swY, swW, swH, 10.0f) << "\" fill=\"" << swatchGrad
                << "\" stroke=\""
                << (item.materialId == "LightField" ? "rgba(15,23,42,0.12)" : "rgba(255,255,255,0.16)")
                << "\" stroke-width=\"1\"/>\n";
            out << "<circle cx=\"" << fmtF(swX + 14.0f) << "\" cy=\"" << fmtF(swY + 15.0f)
                << "\" r=\"5\" fill=\"url(#albumGrad)\"/>\n";
            out << "<rect x=\"" << fmtF(swX + 24.0f) << "\" y=\"" << fmtF(swY + 13.0f)
                << "\" width=\"20\" height=\"4\" rx=\"2\" fill=\""
                << (item.materialId == "LightField" ? "#334155" : "#E2E8F0") << "\" opacity=\"0.75\"/>\n";

            if (item.active) {
                const float cx = r.right() - 22.0f;
                const float cy = r.y + 22.0f;
                out << "<circle cx=\"" << fmtF(cx) << "\" cy=\"" << fmtF(cy)
                    << "\" r=\"10\" fill=\"url(#accentGrad)\"/>\n";
                emitIcon(out, IconId::Check, cx - 6.5f, cy - 6.5f, 13.0f, theme.inkOnAccent);
            }

            out << "<text x=\"" << fmtF(r.x + 14.0f) << "\" y=\"" << fmtF(r.y + 58.0f)
                << "\" font-size=\"13.5\" font-weight=\"700\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(item.title) << "</text>\n";
            out << "<text x=\"" << fmtF(r.x + 14.0f) << "\" y=\"" << fmtF(r.y + 73.0f) << "\" font-size=\"11\" fill=\""
                << theme.inkSecondary.toCssRgba() << "\">" << xmlEscape(item.subtitle) << "</text>\n";
            break;
        }

        case LayoutItemKind::RoadmapCard: {
            emitCardShell(out, r, item.radius, theme, false);
            const float badgeSize = 44.0f;
            out << "<path d=\"" << squircleSvgPath(r.x + 20.0f, r.y + 20.0f, badgeSize, badgeSize, 13.0f)
                << "\" fill=\"" << theme.accentSoftBg.toCssRgba() << "\"/>\n";
            emitIcon(out, item.icon, r.x + 31.0f, r.y + 31.0f, 22.0f, theme.accentSolid);
            if (!item.badge.empty()) {
                const float bw = 96.0f, bh = 24.0f;
                out << "<path d=\"" << squircleSvgPath(r.right() - bw - 20.0f, r.y + 22.0f, bw, bh, 12.0f)
                    << "\" fill=\"" << theme.cardElevatedBg.toCssRgba() << "\" stroke=\""
                    << theme.cardBorder.toCssRgba() << "\"/>\n";
                out << "<text x=\"" << fmtF(r.right() - bw * 0.5f - 20.0f) << "\" y=\"" << fmtF(r.y + 38.0f)
                    << "\" text-anchor=\"middle\" font-size=\"11\" font-weight=\"600\" fill=\""
                    << theme.accentSolid.toCssRgba() << "\">" << xmlEscape(item.badge) << "</text>\n";
            }
            out << "<text x=\"" << fmtF(r.x + 20.0f) << "\" y=\"" << fmtF(r.y + 96.0f)
                << "\" font-size=\"16\" font-weight=\"700\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(item.title) << "</text>\n";
            out << "<text x=\"" << fmtF(r.x + 20.0f) << "\" y=\"" << fmtF(r.y + 122.0f)
                << "\" font-size=\"12.5\" fill=\"" << theme.inkSecondary.toCssRgba() << "\">"
                << xmlEscape(item.subtitle) << "</text>\n";
            break;
        }

        case LayoutItemKind::ActiveWidgetCard: {
            const std::string p = squircleSvgPath(r.x, r.y, r.w, r.h, item.radius);
            out << "<path d=\"" << p << "\" fill=\""
                << (item.active ? theme.accentSoftBg.toCssRgba()
                                : (isHovered ? theme.tileOffHoverBg.toCssRgba() : theme.tileOffBg.toCssRgba()))
                << "\"/>\n";
            out << "<path d=\"" << p << "\" fill=\"none\" stroke=\""
                << (item.active ? theme.accentSolid.toCssRgba() : theme.tileOffBorder.toCssRgba())
                << "\" stroke-width=\"" << (item.active ? "1.8" : "1") << "\"/>\n";

            const Rect thumb{r.x + 12.0f, r.y + (r.h - 48.0f) * 0.5f, 48.0f, 48.0f};
            if (item.materialId == "m3eLight" || item.materialId == "m3eDark") {
                const bool m3eL = (item.materialId == "m3eLight");
                const std::string outerBg = m3eL ? "#FFFFFF" : "#1B1D24";
                const std::string innerBg = m3eL ? "#DDE1FF" : "#283566";
                const Color accentFg = Color::fromHex(m3eL ? 0x2B59FFu : 0x6E8BFFu, 1.0f);
                out << "<path d=\"" << squircleSvgPath(thumb.x, thumb.y, thumb.w, thumb.h, 14.0f) << "\" fill=\""
                    << outerBg << "\" stroke=\"" << innerBg << "\" stroke-width=\"1.4\"/>\n";
                out << "<path d=\""
                    << squircleSvgPath(thumb.x + 6.0f, thumb.y + 6.0f, thumb.w - 12.0f, thumb.h - 12.0f, 10.0f)
                    << "\" fill=\"" << innerBg << "\"/>\n";
                emitIcon(out, item.icon, thumb.x + 14.0f, thumb.y + 14.0f, 20.0f, accentFg);
            } else {
                emitWidgetArchetypeThumb(out, thumb, item.archetype, item.active, theme);
            }

            const float tx = thumb.right() + 12.0f;
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 31.0f)
                << "\" font-size=\"14\" font-weight=\"700\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(item.title) << "</text>\n";
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 52.0f) << "\" font-size=\"11.5\" fill=\""
                << theme.inkSecondary.toCssRgba() << "\">" << xmlEscape(item.subtitle) << "</text>\n";

            // Status badge pill (left of icon buttons)
            if (!item.badge.empty()) {
                const bool hidden = (item.badge == "已隐藏");
                const float bw = 50.0f, bh = 22.0f;
                const float bx = r.right() - 88.0f - bw - 8.0f;
                const float by = r.y + 14.0f;
                const Color bg = hidden ? theme.warningSoftBg : theme.successSoftBg;
                const Color fg = hidden ? theme.warning : theme.success;
                out << "<path d=\"" << squircleSvgPath(bx, by, bw, bh, 11.0f) << "\" fill=\"" << bg.toCssRgba()
                    << "\"/>\n";
                out << "<text x=\"" << fmtF(bx + bw * 0.5f) << "\" y=\"" << fmtF(by + 14.5f)
                    << "\" text-anchor=\"middle\" font-size=\"10.5\" font-weight=\"600\" fill=\"" << fg.toCssRgba()
                    << "\">" << xmlEscape(item.badge) << "</text>\n";
            }
            break;
        }

        case LayoutItemKind::WidgetIconButton: {
            const std::string p = squircleSvgPath(r.x, r.y, r.w, r.h, item.radius);
            const Color bg = item.danger
                                 ? (isHovered ? Color::fromHex(0xEF4444, 0.18f) : Color::fromHex(0xEF4444, 0.10f))
                                 : (item.active ? theme.accentSoftBg : theme.cardElevatedBg);
            const Color fg =
                item.danger ? Color::fromHex(0xDC2626, 1.0f) : (item.active ? theme.accentSolid : theme.inkSecondary);
            out << "<path d=\"" << p << "\" fill=\"" << bg.toCssRgba() << "\"/>\n";
            emitIcon(out, item.icon, r.x + (r.w - 16.0f) * 0.5f, r.y + (r.h - 16.0f) * 0.5f, 16.0f, fg);
            break;
        }

        case LayoutItemKind::FilterChip: {
            const std::string p = squircleSvgPath(r.x, r.y, r.w, r.h, item.radius);
            if (item.active) {
                out << "<path d=\"" << p << "\" fill=\"url(#accentGrad)\" filter=\"url(#accentShadow)\"/>\n";
            } else {
                out << "<path d=\"" << p << "\" fill=\""
                    << (isHovered ? theme.tileOffHoverBg.toCssRgba() : theme.tileOffBg.toCssRgba()) << "\" stroke=\""
                    << theme.tileOffBorder.toCssRgba() << "\" stroke-width=\"1\"/>\n";
            }
            out << "<text x=\"" << fmtF(r.x + r.w * 0.5f) << "\" y=\"" << fmtF(r.y + r.h * 0.5f + 4.5f)
                << "\" text-anchor=\"middle\" font-size=\"12\" font-weight=\"" << (item.active ? "600" : "500")
                << "\" fill=\"" << (item.active ? theme.inkOnAccent.toCssRgba() : theme.inkPrimary.toCssRgba()) << "\">"
                << xmlEscape(item.title) << "</text>\n";
            break;
        }

        case LayoutItemKind::WidgetGalleryCard: {
            const std::string p = squircleSvgPath(r.x, r.y, r.w, r.h, item.radius);
            out << "<path d=\"" << p << "\" fill=\""
                << (isHovered ? theme.tileOffHoverBg.toCssRgba() : theme.tileOffBg.toCssRgba()) << "\"/>\n";
            out << "<path d=\"" << p << "\" fill=\"none\" stroke=\""
                << (item.active ? theme.accentBorder.toCssRgba() : theme.tileOffBorder.toCssRgba())
                << "\" stroke-width=\"" << (item.active ? "1.3" : "1") << "\"/>\n";

            const Rect thumb{r.x + 12.0f, r.y + 14.0f, 44.0f, 44.0f};
            emitWidgetArchetypeThumb(out, thumb, item.archetype, item.active, theme);

            // Size span badge on top-right
            if (!item.badge.empty()) {
                const float bw = 38.0f, bh = 20.0f;
                const float bx = r.right() - bw - 12.0f;
                const float by = r.y + 14.0f;
                out << "<path d=\"" << squircleSvgPath(bx, by, bw, bh, 8.0f) << "\" fill=\""
                    << theme.cardElevatedBg.toCssRgba() << "\" stroke=\"" << theme.cardBorder.toCssRgba()
                    << "\" stroke-width=\"0.8\"/>\n";
                out << "<text x=\"" << fmtF(bx + bw * 0.5f) << "\" y=\"" << fmtF(by + 13.5f)
                    << "\" text-anchor=\"middle\" font-size=\"10\" font-weight=\"600\" fill=\""
                    << theme.inkSecondary.toCssRgba() << "\">" << xmlEscape(item.badge) << "</text>\n";
            }

            // Title next to thumbnail
            out << "<text x=\"" << fmtF(thumb.right() + 10.0f) << "\" y=\"" << fmtF(r.y + 32.0f)
                << "\" font-size=\"13.5\" font-weight=\"700\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(item.title) << "</text>\n";
            const std::string& catLabel = item.options.empty() ? std::string("桌面组件") : item.options[0];
            out << "<text x=\"" << fmtF(thumb.right() + 10.0f) << "\" y=\"" << fmtF(r.y + 49.0f)
                << "\" font-size=\"10.5\" fill=\"" << theme.inkTertiary.toCssRgba() << "\">" << xmlEscape(catLabel)
                << "</text>\n";

            // 1-sentence description clipped inside card width
            const std::string descClip = "gdesc_" + item.id;
            out << "<clipPath id=\"" << descClip << "\"><rect x=\"" << fmtF(r.x + 12.0f) << "\" y=\""
                << fmtF(r.y + 62.0f) << "\" width=\"" << fmtF(r.w - 24.0f) << "\" height=\"20\"/></clipPath>\n";
            out << "<text clip-path=\"url(#" << descClip << ")\" x=\"" << fmtF(r.x + 12.0f) << "\" y=\""
                << fmtF(r.y + 76.0f) << "\" font-size=\"11\" fill=\"" << theme.inkSecondary.toCssRgba() << "\">"
                << xmlEscape(item.subtitle) << "</text>\n";

            // Bottom-right Add action pill
            const float pw = item.active ? 76.0f : 64.0f;
            const float ph = 24.0f;
            const float px = r.right() - pw - 12.0f;
            const float py = r.bottom() - ph - 10.0f;
            const std::string pillP = squircleSvgPath(px, py, pw, ph, 12.0f);
            if (!item.interactive) {
                out << "<path d=\"" << pillP << "\" fill=\"" << theme.segmentedBg.toCssRgba() << "\"/>\n";
                out << "<text x=\"" << fmtF(px + pw * 0.5f) << "\" y=\"" << fmtF(py + 15.5f)
                    << "\" text-anchor=\"middle\" font-size=\"10.5\" font-weight=\"600\" fill=\""
                    << theme.inkTertiary.toCssRgba() << "\">" << xmlEscape(item.valueText) << "</text>\n";
            } else if (item.active) {
                out << "<path d=\"" << pillP << "\" fill=\"" << theme.accentSoftBg.toCssRgba() << "\" stroke=\""
                    << theme.accentBorder.toCssRgba() << "\" stroke-width=\"0.9\"/>\n";
                out << "<text x=\"" << fmtF(px + pw * 0.5f) << "\" y=\"" << fmtF(py + 15.5f)
                    << "\" text-anchor=\"middle\" font-size=\"10.5\" font-weight=\"600\" fill=\""
                    << theme.accentSolid.toCssRgba() << "\">" << xmlEscape(item.valueText) << "</text>\n";
            } else {
                out << "<path d=\"" << pillP << "\" fill=\"url(#accentGrad)\"/>\n";
                emitIcon(out, IconId::Plus, px + 10.0f, py + 6.0f, 12.0f, theme.inkOnAccent);
                out << "<text x=\"" << fmtF(px + 26.0f) << "\" y=\"" << fmtF(py + 15.5f)
                    << "\" font-size=\"11\" font-weight=\"600\" fill=\"" << theme.inkOnAccent.toCssRgba() << "\">"
                    << xmlEscape(item.valueText) << "</text>\n";
            }
            break;
        }

        case LayoutItemKind::AppearanceHeroCard: {
            emitCardShell(out, r, item.radius, theme, false);
            const auto& s = state.store.settings();
            const uint32_t seedRgb = parseHexColor(s.islandDynamicSeedColor, 0xA9E6CDu);
            const MonetPalette pal = deriveMonetPalette(seedRgb, theme.mode, s.dynamicColorHighContrast);
            const auto& fontPreset = resolveFontPreset(s.islandFontFamily);

            // Inner ambient frosted stage
            const Rect stage{r.x + 14.0f, r.y + 14.0f, r.w - 28.0f, r.h - 74.0f};
            const float stageRad = dotisle::geometry::concentricInnerRadius(item.radius, 10.0f);
            const std::string stagePath = squircleSvgPath(stage.x, stage.y, stage.w, stage.h, stageRad);
            out << "<path d=\"" << stagePath << "\" fill=\"url(#heroStageBg)\"/>\n";
            out << "<path d=\"" << stagePath << "\" fill=\"url(#heroStageGlow)\"/>\n";

            // Monet radial aura behind island inside stage
            out << "<ellipse cx=\"" << fmtF(stage.x + stage.w * 0.5f) << "\" cy=\"" << fmtF(stage.y + stage.h * 0.44f)
                << "\" rx=\"" << fmtF(std::min(220.0f, stage.w * 0.34f)) << "\" ry=\"54\" fill=\""
                << pal.seed.withAlpha(theme.mode == ThemeMode::Light ? 0.24f : 0.28f).toCssRgba()
                << "\" filter=\"url(#softBlur)\"/>\n";
            out << "<path d=\"" << stagePath << "\" fill=\"none\" stroke=\"" << theme.heroStageBorder.toCssRgba()
                << "\" stroke-width=\"1\"/>\n";

            // Live Dynamic Island Preview reacting to material, frost, opacity, Monet, radius & font
            const float alpha = std::clamp(static_cast<float>(s.islandOpacity) / 100.0f, 0.30f, 1.0f);
            const bool isLightMat = (s.islandMaterial == "LightField");
            const bool isAcrylic = (s.islandMaterial == "AcrylicClassic");
            const std::string fillGrad = isLightMat  ? "url(#islandLightField)"
                                         : isAcrylic ? "url(#islandAcrylic)"
                                                     : "url(#islandSmoked)";
            const std::string fgPrimary = isLightMat ? "#111827" : "#F8FAFC";
            const std::string fgSecondary = isLightMat ? "#4B5563" : "#A6B5CB";
            const std::string lyricCol = s.lyricColorFromCover
                                             ? (isLightMat ? pal.primary.toCssHex() : pal.tertiary.toCssHex())
                                             : s.lyricProgressColor;
            const std::string islandBorder = s.musicGlowEnabled
                                                 ? pal.primaryEnd.withAlpha(0.62f).toCssRgba()
                                                 : (isLightMat ? "rgba(15,23,42,0.14)" : "rgba(255,255,255,0.18)");
            const float frostAlpha = std::clamp(static_cast<float>(s.acrylicCardFrost) / 100.0f, 0.0f, 1.0f) * 0.16f;
            const float lyricSize = std::clamp(static_cast<float>(s.fontSize) * 0.86f, 10.5f, 15.5f);

            out << "<g opacity=\"" << fmtF(alpha) << "\">\n";
            if (state.live.expanded) {
                const float iw = std::min(stage.w - 48.0f, 444.0f);
                const float ih = 114.0f;
                const float ix = stage.x + (stage.w - iw) * 0.5f;
                const float iy = stage.y + 16.0f;
                const float rad = std::clamp(static_cast<float>(s.expandedCornerRadius), 12.0f, 36.0f);
                const std::string p = squircleSvgPath(ix, iy, iw, ih, rad);

                if (s.musicGlowEnabled) {
                    out << "<path d=\"" << p << "\" fill=\"none\" stroke=\""
                        << pal.primaryEnd.withAlpha(0.32f).toCssRgba()
                        << "\" stroke-width=\"6\" filter=\"url(#softBlur)\"/>\n";
                }
                out << "<path d=\"" << p << "\" fill=\"" << fillGrad << "\" filter=\"url(#islandShadow)\"/>\n";
                if (s.expandedMonetEnabled) {
                    out << "<path d=\"" << p << "\" fill=\""
                        << pal.seed.withAlpha(isLightMat ? 0.14f : 0.18f).toCssRgba() << "\"/>\n";
                }
                if (s.expandedCoverOverlay || frostAlpha > 0.01f) {
                    out << "<path d=\"" << p << "\" fill=\""
                        << (isLightMat ? Color::fromHex(0xFFFFFF, frostAlpha).toCssRgba()
                                       : pal.surfaceTint.withAlpha(frostAlpha).toCssRgba())
                        << "\"/>\n";
                }
                out << "<path d=\"" << p << "\" fill=\"none\" stroke=\"" << islandBorder << "\" stroke-width=\""
                    << (s.musicGlowEnabled ? "1.5" : "1.1") << "\"/>\n";

                // Album Cover Art with Monet tint
                const std::string artP = squircleSvgPath(ix + 15.0f, iy + 15.0f, 56.0f, 56.0f, 14.0f);
                out << "<path d=\"" << artP << "\" fill=\"" << pal.primary.toCssHex() << "\"/>\n";
                out << "<circle cx=\"" << fmtF(ix + 43.0f) << "\" cy=\"" << fmtF(iy + 43.0f) << "\" r=\"16\" fill=\""
                    << pal.tertiary.withAlpha(0.55f).toCssRgba() << "\"/>\n";
                out << "<circle cx=\"" << fmtF(ix + 43.0f) << "\" cy=\"" << fmtF(iy + 43.0f)
                    << "\" r=\"5\" fill=\"rgba(255,255,255,0.92)\"/>\n";

                // Track title, artist, lyric with selected font family
                out << "<text x=\"" << fmtF(ix + 84.0f) << "\" y=\"" << fmtF(iy + 33.0f) << "\" font-family=\""
                    << fontPreset.cssFallback << "\" font-size=\"14.5\" font-weight=\"700\" fill=\"" << fgPrimary
                    << "\">" << xmlEscape(state.live.title) << "</text>\n";
                out << "<text x=\"" << fmtF(ix + 84.0f) << "\" y=\"" << fmtF(iy + 50.0f) << "\" font-family=\""
                    << fontPreset.cssFallback << "\" font-size=\"11.5\" fill=\"" << fgSecondary << "\">"
                    << xmlEscape(state.live.artist) << "</text>\n";
                out << "<text x=\"" << fmtF(ix + 84.0f) << "\" y=\"" << fmtF(iy + 69.0f) << "\" font-family=\""
                    << fontPreset.cssFallback << "\" font-size=\"" << fmtF(lyricSize)
                    << "\" font-weight=\"600\" fill=\"" << lyricCol << "\">" << xmlEscape(state.live.currentLine)
                    << "</text>\n";

                // Monet acoustic bars on right
                const float eqX = ix + iw - 40.0f;
                const float eqH[4] = {9.0f, 17.0f, 12.0f, 7.0f};
                for (int i = 0; i < 4; ++i) {
                    out << "<rect x=\"" << fmtF(eqX + static_cast<float>(i) * 5.2f) << "\" y=\""
                        << fmtF(iy + 32.0f - eqH[i] * 0.5f) << "\" width=\"2.8\" height=\"" << fmtF(eqH[i])
                        << "\" rx=\"1.4\" fill=\"" << pal.primaryEnd.toCssHex() << "\"/>\n";
                }

                // Progress bar at bottom
                const float pbX = ix + 15.0f;
                const float pbY = iy + ih - 20.0f;
                const float pbW = iw - 30.0f;
                out << "<rect x=\"" << fmtF(pbX) << "\" y=\"" << fmtF(pbY) << "\" width=\"" << fmtF(pbW)
                    << "\" height=\"4.5\" rx=\"2.25\" fill=\""
                    << (isLightMat ? "rgba(15,23,42,0.12)" : "rgba(255,255,255,0.15)") << "\"/>\n";
                out << "<rect x=\"" << fmtF(pbX) << "\" y=\"" << fmtF(pbY) << "\" width=\"" << fmtF(pbW * 0.44f)
                    << "\" height=\"4.5\" rx=\"2.25\" fill=\"" << pal.primaryEnd.toCssHex() << "\"/>\n";
            } else {
                const float iw =
                    std::clamp(static_cast<float>(s.compactWidth) * 1.15f, 236.0f, std::min(stage.w - 48.0f, 420.0f));
                const float ih = 54.0f;
                const float ix = stage.x + (stage.w - iw) * 0.5f;
                const float iy = stage.y + 42.0f;
                const float rad = std::clamp(static_cast<float>(s.capsuleCornerRadius), 8.0f, ih * 0.5f);
                const std::string p = squircleSvgPath(ix, iy, iw, ih, rad);

                out << "<path d=\"" << p << "\" fill=\"" << fillGrad << "\" filter=\"url(#islandShadow)\"/>\n";
                if (s.coverBackground) {
                    out << "<path d=\"" << p << "\" fill=\""
                        << pal.seed.withAlpha(isLightMat ? 0.16f : 0.22f).toCssRgba() << "\"/>\n";
                }
                out << "<path d=\"" << p << "\" fill=\"none\" stroke=\"" << islandBorder
                    << "\" stroke-width=\"1.1\"/>\n";
                const std::string artP =
                    squircleSvgPath(ix + 9.0f, iy + 9.0f, 36.0f, 36.0f, std::min(11.0f, rad * 0.55f));
                out << "<path d=\"" << artP << "\" fill=\"" << pal.primary.toCssHex() << "\"/>\n";
                out << "<text x=\"" << fmtF(ix + 54.0f) << "\" y=\"" << fmtF(iy + 24.5f) << "\" font-family=\""
                    << fontPreset.cssFallback << "\" font-size=\"13\" font-weight=\"600\" fill=\"" << fgPrimary << "\">"
                    << xmlEscape(state.live.title) << "</text>\n";
                out << "<text x=\"" << fmtF(ix + 54.0f) << "\" y=\"" << fmtF(iy + 40.5f) << "\" font-family=\""
                    << fontPreset.cssFallback << "\" font-size=\"11\" fill=\"" << lyricCol << "\">"
                    << xmlEscape(state.live.currentLine) << "</text>\n";
            }
            out << "</g>\n";

            // Centered Live Monet 5-Tone Palette Strip at bottom of stage
            const float stripW = std::min(stage.w - 36.0f, 380.0f);
            const float stripH = 30.0f;
            const float stripX = stage.x + (stage.w - stripW) * 0.5f;
            const float stripY = stage.bottom() - stripH - 10.0f;
            out << "<path d=\"" << squircleSvgPath(stripX, stripY, stripW, stripH, 15.0f) << "\" fill=\""
                << theme.cardBg.withAlpha(0.86f).toCssRgba() << "\" stroke=\"" << theme.cardBorder.toCssRgba()
                << "\" stroke-width=\"1\"/>\n";

            const Color tones[5] = {pal.seed, pal.primary, pal.primaryEnd, pal.secondary, pal.tertiary};
            for (int i = 0; i < 5; ++i) {
                out << "<circle cx=\"" << fmtF(stripX + 18.0f + static_cast<float>(i) * 20.0f) << "\" cy=\""
                    << fmtF(stripY + stripH * 0.5f) << "\" r=\"6.2\" fill=\"" << tones[i].toCssHex() << "\" stroke=\""
                    << theme.cardBg.toCssHex() << "\" stroke-width=\"1.4\"/>\n";
            }
            out << "<text x=\"" << fmtF(stripX + 122.0f) << "\" y=\"" << fmtF(stripY + 19.0f)
                << "\" font-size=\"11\" font-weight=\"600\" fill=\"" << theme.inkPrimary.toCssRgba()
                << "\">Monet 色板 · " << xmlEscape(s.islandDynamicSeedColor) << "</text>\n";
            out << "<text x=\"" << fmtF(stripX + stripW - 14.0f) << "\" y=\"" << fmtF(stripY + 19.0f)
                << "\" text-anchor=\"end\" font-size=\"10.5\" fill=\"" << theme.inkSecondary.toCssRgba() << "\">磨砂 "
                << s.acrylicCardFrost << "% · 圆角 " << s.capsuleCornerRadius << "px</text>\n";

            // Bottom-left summary caption aligned with right action buttons
            const float capY = r.bottom() - 32.0f;
            out << "<circle cx=\"" << fmtF(r.x + 24.0f) << "\" cy=\"" << fmtF(capY) << "\" r=\"4.5\" fill=\""
                << pal.primary.toCssHex() << "\"/>\n";
            out << "<text x=\"" << fmtF(r.x + 36.0f) << "\" y=\"" << fmtF(capY + 4.0f)
                << "\" font-size=\"12.5\" font-weight=\"600\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(item.badge) << "</text>\n";
            break;
        }

        case LayoutItemKind::ColorSwatch: {
            const uint32_t swRgb = parseHexColor(item.colorHex, 0x2563EBu);
            const Color swCol = Color::fromHex(swRgb);
            const std::string p = squircleSvgPath(r.x, r.y, r.w, r.h, item.radius);
            out << "<path d=\"" << p << "\" fill=\""
                << (item.active ? theme.accentSoftBg.toCssRgba()
                                : (isHovered ? theme.tileOffHoverBg.toCssRgba() : theme.tileOffBg.toCssRgba()))
                << "\"/>\n";
            out << "<path d=\"" << p << "\" fill=\"none\" stroke=\""
                << (item.active ? theme.accentSolid.toCssRgba() : theme.tileOffBorder.toCssRgba())
                << "\" stroke-width=\"" << (item.active ? "1.8" : "1") << "\"/>\n";

            const float cx = r.x + r.w * 0.5f;
            const float cy = r.y + 21.0f;
            out << "<circle cx=\"" << fmtF(cx) << "\" cy=\"" << fmtF(cy) << "\" r=\"11.5\" fill=\"" << swCol.toCssHex()
                << "\" stroke=\"" << (theme.mode == ThemeMode::Light ? "rgba(15,23,42,0.12)" : "rgba(255,255,255,0.20)")
                << "\" stroke-width=\"1\"/>\n";
            if (item.active) {
                const Color chkCol =
                    (relativeLuminance(swCol) > 0.52f) ? Color::fromHex(0x111827u) : Color::fromHex(0xFFFFFFu);
                emitIcon(out, IconId::Check, cx - 6.0f, cy - 6.0f, 12.0f, chkCol);
            }
            out << "<text x=\"" << fmtF(cx) << "\" y=\"" << fmtF(r.y + 47.0f)
                << "\" text-anchor=\"middle\" font-size=\"10.5\" font-weight=\"" << (item.active ? "700" : "500")
                << "\" fill=\"" << (item.active ? theme.accentSolid.toCssRgba() : theme.inkSecondary.toCssRgba())
                << "\">" << xmlEscape(item.title) << "</text>\n";
            break;
        }

        case LayoutItemKind::FontOptionCard: {
            const auto& fp = resolveFontPreset(item.fontFamily);
            const std::string p = squircleSvgPath(r.x, r.y, r.w, r.h, item.radius);
            out << "<path d=\"" << p << "\" fill=\""
                << (item.active ? theme.accentSoftBg.toCssRgba()
                                : (isHovered ? theme.tileOffHoverBg.toCssRgba() : theme.tileOffBg.toCssRgba()))
                << "\"/>\n";
            out << "<path d=\"" << p << "\" fill=\"none\" stroke=\""
                << (item.active ? theme.accentSolid.toCssRgba() : theme.tileOffBorder.toCssRgba())
                << "\" stroke-width=\"" << (item.active ? "1.8" : "1") << "\"/>\n";

            // Left specimen tile
            const Rect specBox{r.x + 11.0f, r.y + (r.h - 46.0f) * 0.5f, 54.0f, 46.0f};
            out << "<path d=\"" << squircleSvgPath(specBox.x, specBox.y, specBox.w, specBox.h, 11.0f) << "\" fill=\""
                << (item.active ? "url(#accentGrad)" : theme.cardBg.toCssRgba()) << "\"/>\n";
            out << "<text x=\"" << fmtF(specBox.x + specBox.w * 0.5f) << "\" y=\"" << fmtF(specBox.y + 28.5f)
                << "\" text-anchor=\"middle\" font-family=\"" << fp.cssFallback
                << "\" font-size=\"13.5\" font-weight=\"700\" fill=\""
                << (item.active ? theme.inkOnAccent.toCssRgba() : theme.inkPrimary.toCssRgba()) << "\">"
                << xmlEscape(item.badge) << "</text>\n";

            const float tx = specBox.right() + 11.0f;
            const std::string clipId = "fclip_" + item.id;
            out << "<clipPath id=\"" << clipId << "\"><rect x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 8.0f)
                << "\" width=\"" << fmtF(std::max(40.0f, r.right() - tx - 28.0f)) << "\" height=\"" << fmtF(r.h - 16.0f)
                << "\"/></clipPath>\n";
            out << "<g clip-path=\"url(#" << clipId << ")\">\n";
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 31.0f) << "\" font-family=\"" << fp.cssFallback
                << "\" font-size=\"13\" font-weight=\"700\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(item.title) << "</text>\n";
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 50.0f) << "\" font-size=\"10.5\" fill=\""
                << theme.inkSecondary.toCssRgba() << "\">" << xmlEscape(item.subtitle) << "</text>\n";
            out << "</g>\n";

            if (item.active) {
                const float cx = r.right() - 18.0f;
                const float cy = r.y + 18.0f;
                out << "<circle cx=\"" << fmtF(cx) << "\" cy=\"" << fmtF(cy)
                    << "\" r=\"8.5\" fill=\"url(#accentGrad)\"/>\n";
                emitIcon(out, IconId::Check, cx - 5.2f, cy - 5.2f, 10.4f, theme.inkOnAccent);
            }
            break;
        }

        case LayoutItemKind::TypographyPreviewCard: {
            const auto& fp = resolveFontPreset(item.fontFamily);
            const std::string p = squircleSvgPath(r.x, r.y, r.w, r.h, item.radius);
            out << "<path d=\"" << p << "\" fill=\"" << theme.cardElevatedBg.toCssRgba() << "\" stroke=\""
                << theme.cardBorder.toCssRgba() << "\" stroke-width=\"1\"/>\n";

            // Left icon badge
            const Rect ib{r.x + 14.0f, r.y + (r.h - 40.0f) * 0.5f, 40.0f, 40.0f};
            out << "<path d=\"" << squircleSvgPath(ib.x, ib.y, ib.w, ib.h, 11.0f) << "\" fill=\""
                << theme.accentSoftBg.toCssRgba() << "\"/>\n";
            emitIcon(out, IconId::TypeFont, ib.x + 10.0f, ib.y + 10.0f, 20.0f, theme.navPillActiveText);

            const float tx = ib.right() + 14.0f;
            const float mainSize = std::clamp(item.value, 11.0f, 20.0f);
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 36.0f) << "\" font-family=\"" << fp.cssFallback
                << "\" font-size=\"" << fmtF(mainSize) << "\" font-weight=\"700\" fill=\""
                << (item.active ? theme.navPillActiveText.toCssRgba() : theme.inkPrimary.toCssRgba()) << "\">"
                << xmlEscape(item.title) << "</text>\n";
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 59.0f) << "\" font-family=\"" << fp.cssFallback
                << "\" font-size=\"12\" fill=\"" << theme.inkSecondary.toCssRgba() << "\">" << xmlEscape(item.subtitle)
                << "</text>\n";

            // Right metadata pill + mono timer
            out << "<text x=\"" << fmtF(r.right() - 16.0f) << "\" y=\"" << fmtF(r.y + 33.0f)
                << "\" text-anchor=\"end\" font-size=\"11.5\" font-weight=\"600\" fill=\""
                << theme.inkPrimary.toCssRgba() << "\">" << xmlEscape(item.badge) << "</text>\n";
            out << "<text x=\"" << fmtF(r.right() - 16.0f) << "\" y=\"" << fmtF(r.y + 54.0f)
                << "\" text-anchor=\"end\" font-family=\"'Space Mono', monospace\" font-size=\"11\" fill=\""
                << theme.inkTertiary.toCssRgba() << "\">" << xmlEscape(item.valueText) << "</text>\n";
            break;
        }

        case LayoutItemKind::QuotaSourceRow: {
            emitSegmentedListTileBg(out, r, item.segmentPosition, item.active, isHovered, item.danger, theme);

            const Rect ib{r.x + 10.0f, r.y + (r.h - 32.0f) * 0.5f, 32.0f, 32.0f};
            const Color ibBg = item.danger ? Color::fromHex(0xEF4444, 0.14f)
                                           : (item.active ? theme.accentSoftBg : theme.cardElevatedBg);
            const Color ibFg =
                item.danger ? Color::fromHex(0xDC2626, 1.0f) : (item.active ? theme.accentSolid : theme.inkSecondary);
            out << "<path d=\"" << squircleSvgPath(ib.x, ib.y, ib.w, ib.h, 9.0f) << "\" fill=\"" << ibBg.toCssRgba()
                << "\"/>\n";
            emitIcon(out, item.icon, ib.x + 7.5f, ib.y + 7.5f, 17.0f, ibFg);

            const float badgeW = 58.0f;
            const float badgeH = 22.0f;
            const float bx = r.right() - badgeW - 12.0f;
            const float by = r.y + 9.0f;
            const Color bBg = item.danger ? Color::fromHex(0xEF4444, 0.14f)
                                          : (item.active ? theme.successSoftBg : theme.warningSoftBg);
            const Color bFg =
                item.danger ? Color::fromHex(0xDC2626, 1.0f) : (item.active ? theme.success : theme.warning);
            out << "<path d=\"" << squircleSvgPath(bx, by, badgeW, badgeH, 11.0f) << "\" fill=\"" << bBg.toCssRgba()
                << "\"/>\n";
            out << "<text x=\"" << fmtF(bx + badgeW * 0.5f) << "\" y=\"" << fmtF(by + 14.5f)
                << "\" text-anchor=\"middle\" font-size=\"10.5\" font-weight=\"600\" fill=\"" << bFg.toCssRgba()
                << "\">" << xmlEscape(item.badge) << "</text>\n";

            // Compact remaining quota progress bar below badge
            const float barW = badgeW;
            const float barH = 4.0f;
            const float barY = by + badgeH + 6.0f;
            const float pct = std::clamp(item.value / 100.0f, 0.0f, 1.0f);
            out << "<rect x=\"" << fmtF(bx) << "\" y=\"" << fmtF(barY) << "\" width=\"" << fmtF(barW) << "\" height=\""
                << fmtF(barH) << "\" rx=\"2\" fill=\"" << theme.sliderTrackBg.toCssRgba() << "\"/>\n";
            if (pct > 0.01f) {
                out << "<rect x=\"" << fmtF(bx) << "\" y=\"" << fmtF(barY) << "\" width=\"" << fmtF(barW * pct)
                    << "\" height=\"" << fmtF(barH) << "\" rx=\"2\" fill=\"" << bFg.toCssRgba() << "\"/>\n";
            }

            const float tx = ib.right() + 10.0f;
            const float maxTextW = std::max(60.0f, bx - tx - 10.0f);
            const std::string clipId = "qclip_" + item.id;
            out << "<clipPath id=\"" << clipId << "\"><rect x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 4.0f)
                << "\" width=\"" << fmtF(maxTextW) << "\" height=\"" << fmtF(r.h - 8.0f) << "\"/></clipPath>\n";
            out << "<g clip-path=\"url(#" << clipId << ")\">\n";
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 22.0f)
                << "\" font-size=\"12.5\" font-weight=\"700\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(item.title) << "</text>\n";
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 40.0f) << "\" font-size=\"10.5\" fill=\""
                << theme.inkSecondary.toCssRgba() << "\">" << xmlEscape(item.subtitle) << "</text>\n";
            out << "</g>\n";
            break;
        }

        case LayoutItemKind::InboxMessageRow: {
            emitSegmentedListTileBg(out, r, item.segmentPosition, item.active, isHovered, item.danger, theme);

            // Unread dot indicator
            if (item.active) {
                out << "<circle cx=\"" << fmtF(r.x + 12.0f) << "\" cy=\"" << fmtF(r.y + r.h * 0.5f)
                    << "\" r=\"3.5\" fill=\"" << theme.accentSolid.toCssRgba() << "\"/>\n";
            }

            // Category icon badge
            const Rect ib{r.x + 22.0f, r.y + (r.h - 38.0f) * 0.5f, 38.0f, 38.0f};
            out << "<path d=\"" << squircleSvgPath(ib.x, ib.y, ib.w, ib.h, 11.0f) << "\" fill=\""
                << (item.active ? theme.accentSoftBg.toCssRgba() : theme.cardElevatedBg.toCssRgba()) << "\"/>\n";
            emitIcon(out, item.icon, ib.x + 10.0f, ib.y + 10.0f, 18.0f,
                     item.active ? theme.accentSolid : theme.inkSecondary);

            // Reserve right space for inline action buttons + badge
            const float rightReserve = item.widgetId.empty() ? 86.0f : (item.active ? 160.0f : 120.0f);
            const float tx = ib.right() + 12.0f;
            const float maxTextW = std::max(100.0f, r.right() - rightReserve - tx);
            const std::string clipId = "iclip_" + item.id;
            out << "<clipPath id=\"" << clipId << "\"><rect x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 4.0f)
                << "\" width=\"" << fmtF(maxTextW) << "\" height=\"" << fmtF(r.h - 8.0f) << "\"/></clipPath>\n";
            out << "<g clip-path=\"url(#" << clipId << ")\">\n";
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 24.0f)
                << "\" font-size=\"13\" font-weight=\"700\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(item.title) << "</text>\n";
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 42.5f) << "\" font-size=\"11.5\" fill=\""
                << theme.inkSecondary.toCssRgba() << "\">" << xmlEscape(item.subtitle) << "</text>\n";
            if (!item.valueText.empty()) {
                out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 58.0f) << "\" font-size=\"10\" fill=\""
                    << theme.inkTertiary.toCssRgba() << "\">" << xmlEscape(item.valueText) << "</text>\n";
            }
            out << "</g>\n";

            // Status / category pill positioned left of action buttons
            if (!item.badge.empty()) {
                const float bw = 56.0f;
                const float bh = 22.0f;
                const float bx = r.right() - (item.widgetId.empty() ? 14.0f : (item.active ? 92.0f : 52.0f)) - bw;
                const float by = r.y + (r.h - bh) * 0.5f;
                out << "<path d=\"" << squircleSvgPath(bx, by, bw, bh, 11.0f) << "\" fill=\""
                    << (item.active ? theme.accentSoftBg.toCssRgba() : theme.cardElevatedBg.toCssRgba()) << "\"/>\n";
                out << "<text x=\"" << fmtF(bx + bw * 0.5f) << "\" y=\"" << fmtF(by + 14.5f)
                    << "\" text-anchor=\"middle\" font-size=\"10.5\" font-weight=\"600\" fill=\""
                    << (item.active ? theme.accentSolid.toCssRgba() : theme.inkSecondary.toCssRgba()) << "\">"
                    << xmlEscape(item.badge) << "</text>\n";
            }
            break;
        }

        case LayoutItemKind::SystemHeroCard: {
            emitCardShell(out, r, item.radius, theme, true);
            // Soft ambient accent gradient wash on the right edge
            const std::string heroClip = "shclip_" + item.id;
            out << "<clipPath id=\"" << heroClip << "\"><path d=\"" << squircleSvgPath(r.x, r.y, r.w, r.h, item.radius)
                << "\"/></clipPath>\n";
            out << "<g clip-path=\"url(#" << heroClip << ")\">\n";
            out << "<circle cx=\"" << fmtF(r.right() - 48.0f) << "\" cy=\"" << fmtF(r.y + 34.0f)
                << "\" r=\"132\" fill=\""
                << theme.accentSolid.withAlpha(theme.mode == ThemeMode::Light ? 0.08f : 0.14f).toCssRgba() << "\"/>\n";
            out << "</g>\n";

            // Brand icon badge
            const float ibSize = 46.0f;
            const Rect ib{r.x + 22.0f, r.y + 20.0f, ibSize, ibSize};
            out << "<path d=\"" << squircleSvgPath(ib.x, ib.y, ib.w, ib.h, 14.0f) << "\" fill=\"url(#accentGrad)\"/>\n";
            emitIcon(out, item.icon, ib.x + 11.0f, ib.y + 11.0f, 24.0f, theme.inkOnAccent);

            // Status pill top-right
            if (!item.badge.empty()) {
                const float pw = 166.0f;
                const float ph = 24.0f;
                const float px = r.right() - pw - 22.0f;
                const float py = r.y + 22.0f;
                out << "<path d=\"" << squircleSvgPath(px, py, pw, ph, 12.0f) << "\" fill=\""
                    << (item.active ? theme.successSoftBg.toCssRgba() : theme.warningSoftBg.toCssRgba()) << "\"/>\n";
                out << "<circle cx=\"" << fmtF(px + 12.0f) << "\" cy=\"" << fmtF(py + ph * 0.5f)
                    << "\" r=\"3.5\" fill=\"" << (item.active ? theme.success.toCssRgba() : theme.warning.toCssRgba())
                    << "\"/>\n";
                out << "<text x=\"" << fmtF(px + 22.0f) << "\" y=\"" << fmtF(py + 15.5f)
                    << "\" font-size=\"11\" font-weight=\"600\" fill=\""
                    << (item.active ? theme.success.toCssRgba() : theme.warning.toCssRgba()) << "\">"
                    << xmlEscape(item.badge) << "</text>\n";
            }

            // Title, Engine stack & IPC/Data dir lines
            const float tx = ib.right() + 16.0f;
            const float maxTitleW = std::max(140.0f, r.right() - 200.0f - tx);
            const std::string tClip = "shtclip_" + item.id;
            out << "<clipPath id=\"" << tClip << "\"><rect x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 14.0f)
                << "\" width=\"" << fmtF(r.right() - 24.0f - tx) << "\" height=\"84\"/></clipPath>\n";
            out << "<g clip-path=\"url(#" << tClip << ")\">\n";
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 39.0f)
                << "\" font-size=\"18\" font-weight=\"700\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(item.title) << "</text>\n";
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 60.0f)
                << "\" font-size=\"12\" font-weight=\"500\" fill=\"" << theme.inkSecondary.toCssRgba() << "\">"
                << xmlEscape(item.subtitle) << "</text>\n";
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 79.0f) << "\" font-size=\"11\" fill=\""
                << theme.inkTertiary.toCssRgba() << "\">" << xmlEscape(item.valueText) << "</text>\n";
            out << "</g>\n";
            (void)maxTitleW;
            break;
        }

        case LayoutItemKind::UpdateStatusCard: {
            const std::string p = squircleSvgPath(r.x, r.y, r.w, r.h, item.radius);
            const Color bg =
                item.danger ? Color::fromHex(0xEF4444, 0.08f)
                            : (item.active ? theme.accentSolid.withAlpha(theme.mode == ThemeMode::Light ? 0.07f : 0.14f)
                                           : theme.tileOffBg);
            const Color border = item.danger ? Color::fromHex(0xEF4444, 0.45f)
                                             : (item.active ? theme.accentBorder : theme.tileOffBorder);
            out << "<path d=\"" << p << "\" fill=\"" << bg.toCssRgba() << "\" stroke=\"" << border.toCssRgba()
                << "\" stroke-width=\"1\"/>\n";

            // Channel badge top-right
            if (!item.badge.empty()) {
                const float bw = 54.0f;
                const float bh = 22.0f;
                const float bx = r.right() - bw - 14.0f;
                const float by = r.y + 12.0f;
                out << "<path d=\"" << squircleSvgPath(bx, by, bw, bh, 11.0f) << "\" fill=\""
                    << theme.accentSoftBg.toCssRgba() << "\"/>\n";
                out << "<text x=\"" << fmtF(bx + bw * 0.5f) << "\" y=\"" << fmtF(by + 14.5f)
                    << "\" text-anchor=\"middle\" font-size=\"10.5\" font-weight=\"600\" fill=\""
                    << theme.accentSolid.toCssRgba() << "\">" << xmlEscape(item.badge) << "</text>\n";
            }

            // Title & subtitle
            const float tx = r.x + 14.0f;
            const float maxTextW = std::max(100.0f, r.w - 86.0f);
            const std::string uClip = "uclip_" + item.id;
            out << "<clipPath id=\"" << uClip << "\"><rect x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 8.0f)
                << "\" width=\"" << fmtF(maxTextW) << "\" height=\"48\"/></clipPath>\n";
            out << "<g clip-path=\"url(#" << uClip << ")\">\n";
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 27.0f)
                << "\" font-size=\"13.5\" font-weight=\"700\" fill=\""
                << (item.danger ? Color::fromHex(0xDC2626, 1.0f).toCssRgba() : theme.inkPrimary.toCssRgba()) << "\">"
                << xmlEscape(item.title) << "</text>\n";
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 46.0f) << "\" font-size=\"11\" fill=\""
                << theme.inkSecondary.toCssRgba() << "\">" << xmlEscape(item.subtitle) << "</text>\n";
            out << "</g>\n";

            // Progress bar above action button
            const float barX = r.x + 14.0f;
            const float barY = r.y + 62.0f;
            const float barW = std::max(40.0f, r.w - 28.0f);
            const float pct = std::clamp(item.value, 0.0f, 1.0f);
            out << "<rect x=\"" << fmtF(barX) << "\" y=\"" << fmtF(barY) << "\" width=\"" << fmtF(barW)
                << "\" height=\"5\" rx=\"2.5\" fill=\"" << theme.sliderTrackBg.toCssRgba() << "\"/>\n";
            if (pct > 0.01f) {
                out << "<rect x=\"" << fmtF(barX) << "\" y=\"" << fmtF(barY) << "\" width=\"" << fmtF(barW * pct)
                    << "\" height=\"5\" rx=\"2.5\" fill=\"url(#accentGrad)\"/>\n";
            }
            break;
        }

        case LayoutItemKind::AboutCard: {
            emitCardShell(out, r, item.radius, theme, false);
            const Rect ib{r.x + 18.0f, r.y + 20.0f, 38.0f, 38.0f};
            out << "<path d=\"" << squircleSvgPath(ib.x, ib.y, ib.w, ib.h, 11.0f) << "\" fill=\""
                << theme.accentSoftBg.toCssRgba() << "\"/>\n";
            emitIcon(out, item.icon, ib.x + 10.0f, ib.y + 10.0f, 18.0f, theme.accentSolid);

            if (!item.badge.empty()) {
                const float bw = 58.0f;
                const float bh = 22.0f;
                const float bx = r.right() - bw - 18.0f;
                const float by = r.y + 20.0f;
                out << "<path d=\"" << squircleSvgPath(bx, by, bw, bh, 11.0f) << "\" fill=\""
                    << theme.accentSoftBg.toCssRgba() << "\"/>\n";
                out << "<text x=\"" << fmtF(bx + bw * 0.5f) << "\" y=\"" << fmtF(by + 14.5f)
                    << "\" text-anchor=\"middle\" font-size=\"10.5\" font-weight=\"600\" fill=\""
                    << theme.accentSolid.toCssRgba() << "\">" << xmlEscape(item.badge) << "</text>\n";
            }

            const float tx = ib.right() + 12.0f;
            const float maxTextW = std::max(100.0f, r.right() - 20.0f - tx);
            const std::string aClip = "aclip_" + item.id;
            out << "<clipPath id=\"" << aClip << "\"><rect x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 12.0f)
                << "\" width=\"" << fmtF(maxTextW) << "\" height=\"" << fmtF(r.h - 20.0f) << "\"/></clipPath>\n";
            out << "<g clip-path=\"url(#" << aClip << ")\">\n";
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 36.0f)
                << "\" font-size=\"14.5\" font-weight=\"700\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(item.title) << "</text>\n";
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 62.0f) << "\" font-size=\"11.5\" fill=\""
                << theme.inkSecondary.toCssRgba() << "\">" << xmlEscape(item.subtitle) << "</text>\n";
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 84.0f) << "\" font-size=\"10.5\" fill=\""
                << theme.inkTertiary.toCssRgba() << "\">" << xmlEscape(item.valueText) << "</text>\n";
            out << "</g>\n";
            break;
        }

        case LayoutItemKind::HotkeyRow: {
            const bool isRecording = (state.recordingHotkeyKey == item.widgetId);
            const CornerRadii corners =
                segmentedTileCorners(item.segmentPosition, theme.radii.innerTile, theme.radii.segmentedInnerCorner);
            const std::string p = asymmetricRoundedRectSvgPath(r, corners);
            const Color bg =
                isRecording ? theme.primaryFixed
                            : (item.danger ? theme.dangerSoftBg
                                           : (isHovered ? theme.surfaceContainerHigh
                                                        : (theme.mode == ThemeMode::Light ? theme.surfaceContainerLowest
                                                                                          : theme.surfaceContainer)));
            out << "<path d=\"" << p << "\" fill=\"" << bg.toCssRgba() << "\"";
            if (isRecording || item.danger || theme.highContrast) {
                const Color stroke =
                    isRecording ? theme.primaryContainer : (item.danger ? theme.danger : theme.borderStrong);
                out << " stroke=\"" << stroke.toCssRgba() << "\" stroke-width=\"" << (isRecording ? "1.6" : "1.2")
                    << "\"";
            }
            out << "/>\n";

            // Left keyboard icon badge
            const Rect ib{r.x + 12.0f, r.y + (r.h - 36.0f) * 0.5f, 36.0f, 36.0f};
            out << "<path d=\"" << squircleSvgPath(ib.x, ib.y, ib.w, ib.h, 10.0f) << "\" fill=\""
                << (isRecording ? theme.accentSolid.toCssRgba() : theme.accentSoftBg.toCssRgba()) << "\"/>\n";
            emitIcon(out, item.icon, ib.x + 9.0f, ib.y + 9.0f, 18.0f,
                     isRecording ? theme.inkOnAccent : theme.accentSolid);

            // Right-side layout: [keycap pill] [status badge] [optional clear btn 32px]
            const bool hasClear = (item.valueText != "尚未设置" && item.valueText != "Not set" && !isRecording);
            const float clearReserve = hasClear ? 44.0f : 12.0f;
            const float statusW = 54.0f;
            const float statusH = 22.0f;
            const float statusX = r.right() - clearReserve - statusW - 8.0f;
            const float statusY = r.y + (r.h - statusH) * 0.5f;

            const float capW = 122.0f;
            const float capH = 28.0f;
            const float capX = statusX - capW - 10.0f;
            const float capY = r.y + (r.h - capH) * 0.5f;

            // Keycap pill
            out << "<path d=\"" << squircleSvgPath(capX, capY, capW, capH, 9.0f) << "\" fill=\""
                << (isRecording ? theme.accentSoftBg.toCssRgba() : theme.cardElevatedBg.toCssRgba()) << "\" stroke=\""
                << (isRecording ? theme.accentSolid.toCssRgba() : theme.cardBorder.toCssRgba())
                << "\" stroke-width=\"1\"/>\n";
            out << "<text x=\"" << fmtF(capX + capW * 0.5f) << "\" y=\"" << fmtF(capY + 18.0f)
                << "\" text-anchor=\"middle\" font-size=\"11.5\" font-weight=\"600\" fill=\""
                << (isRecording ? theme.accentSolid.toCssRgba() : theme.inkPrimary.toCssRgba()) << "\">"
                << xmlEscape(item.valueText) << "</text>\n";

            // Status badge
            const Color bBg = item.danger ? Color::fromHex(0xEF4444, 0.14f)
                                          : (isRecording ? theme.accentSoftBg
                                                         : (item.active ? theme.successSoftBg : theme.cardElevatedBg));
            const Color bFg =
                item.danger ? Color::fromHex(0xDC2626, 1.0f)
                            : (isRecording ? theme.accentSolid : (item.active ? theme.success : theme.inkTertiary));
            out << "<path d=\"" << squircleSvgPath(statusX, statusY, statusW, statusH, 11.0f) << "\" fill=\""
                << bBg.toCssRgba() << "\"/>\n";
            out << "<text x=\"" << fmtF(statusX + statusW * 0.5f) << "\" y=\"" << fmtF(statusY + 14.5f)
                << "\" text-anchor=\"middle\" font-size=\"10.5\" font-weight=\"600\" fill=\"" << bFg.toCssRgba()
                << "\">" << xmlEscape(item.badge) << "</text>\n";

            // Title & subtitle clipped cleanly before keycap pill
            const float tx = ib.right() + 12.0f;
            const float maxTextW = std::max(80.0f, capX - tx - 12.0f);
            const std::string hkClip = "hkclip_" + item.id;
            out << "<clipPath id=\"" << hkClip << "\"><rect x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 4.0f)
                << "\" width=\"" << fmtF(maxTextW) << "\" height=\"" << fmtF(r.h - 8.0f) << "\"/></clipPath>\n";
            out << "<g clip-path=\"url(#" << hkClip << ")\">\n";
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 25.0f)
                << "\" font-size=\"13\" font-weight=\"700\" fill=\"" << theme.inkPrimary.toCssRgba() << "\">"
                << xmlEscape(item.title) << "</text>\n";
            out << "<text x=\"" << fmtF(tx) << "\" y=\"" << fmtF(r.y + 44.0f) << "\" font-size=\"11\" fill=\""
                << theme.inkSecondary.toCssRgba() << "\">" << xmlEscape(item.subtitle) << "</text>\n";
            out << "</g>\n";
            break;
        }

        case LayoutItemKind::TextInput: {
            const bool isFocused = (!state.focusedId.empty() && state.focusedId == item.id);
            const std::string p = squircleSvgPath(r.x, r.y, r.w, r.h, item.radius);
            const Color bg =
                theme.highContrast
                    ? theme.cardBg
                    : (isFocused ? theme.surfaceContainerLowest
                                 : (isHovered ? theme.surfaceContainerHigh
                                              : (theme.mode == ThemeMode::Light ? theme.surfaceContainerLowest
                                                                                : theme.surfaceContainer)));
            const Color border =
                isFocused ? theme.focusRing : (theme.highContrast ? theme.borderStrong : theme.outlineVariant);
            out << "<path d=\"" << p << "\" fill=\"" << bg.toCssRgba() << "\" stroke=\"" << border.toCssRgba()
                << "\" stroke-width=\"" << (isFocused ? "1.8" : (theme.highContrast ? "1.5" : "1")) << "\"/>\n";

            const float textX = r.x + 32.0f;
            const float textW = std::max(24.0f, r.right() - 12.0f - textX);
            emitIcon(out, item.icon, r.x + 10.0f, r.y + (r.h - 15.0f) * 0.5f, 15.0f,
                     isFocused ? theme.accentSolid : theme.inkSecondary);

            const bool isEmpty = item.title.empty();
            std::string displayText;
            if (isEmpty) {
                displayText = item.placeholder;
            } else if (item.password) {
                const std::size_t cpCount = utf8CodePointCount(item.title);
                displayText.reserve(cpCount * 3);
                for (std::size_t k = 0; k < cpCount; ++k)
                    displayText += "\xE2\x80\xA2";
            } else {
                displayText = item.title;
            }

            const std::string clipId = "inclip_" + item.id;
            out << "<clipPath id=\"" << clipId << "\"><rect x=\"" << fmtF(textX) << "\" y=\"" << fmtF(r.y + 2.0f)
                << "\" width=\"" << fmtF(textW) << "\" height=\"" << fmtF(r.h - 4.0f) << "\"/></clipPath>\n";
            out << "<g clip-path=\"url(#" << clipId << ")\">\n";
            if (isFocused && item.textSelected && !isEmpty) {
                out << "<rect x=\"" << fmtF(textX) << "\" y=\"" << fmtF(r.y + 6.0f) << "\" width=\""
                    << fmtF(std::min(textW, static_cast<float>(utf8CodePointCount(displayText)) * 8.0f))
                    << "\" height=\"" << fmtF(std::max(12.0f, r.h - 12.0f)) << "\" rx=\"4\" fill=\""
                    << theme.accentSoftBg.toCssRgba() << "\"/>\n";
            }
            const Color textColor =
                isEmpty ? (theme.highContrast ? theme.inkSecondary : theme.inkTertiary) : theme.inkPrimary;
            out << "<text x=\"" << fmtF(textX) << "\" y=\"" << fmtF(r.y + r.h * 0.5f + 4.5f)
                << "\" font-size=\"12.5\" fill=\"" << textColor.toCssRgba() << "\">" << xmlEscape(displayText)
                << "</text>\n";
            if (isFocused) {
                const std::size_t prefixBytes = std::min(item.cursorByte, item.title.size());
                const std::size_t prefixCps = utf8CodePointCount(std::string_view(item.title).substr(0, prefixBytes));
                const float caretX =
                    std::clamp(textX + static_cast<float>(prefixCps) * 7.5f, textX, textX + textW - 2.0f);
                out << "<rect x=\"" << fmtF(caretX) << "\" y=\"" << fmtF(r.y + 7.0f) << "\" width=\"1.6\" height=\""
                    << fmtF(std::max(12.0f, r.h - 14.0f)) << "\" rx=\"0.8\" fill=\"" << theme.focusRing.toCssRgba()
                    << "\"/>\n";
            }
            out << "</g>\n";
            break;
        }

        case LayoutItemKind::SplitButton: {
            emitSplitButton(out, item, isHovered, theme);
            break;
        }

        case LayoutItemKind::CircularProgressRing: {
            const float norm =
                std::clamp((item.value - item.minValue) / std::max(1.0f, item.maxValue - item.minValue), 0.0f, 1.0f);
            emitCircularProgressRing(out, r, norm, item.valueText, item.subtitle, theme, 12.0f);
            break;
        }
        }

        if (!state.focusedId.empty() && state.focusedId == item.id && item.interactive) {
            const float baseRad = (item.radius > 0.0f) ? item.radius : 8.0f;
            const float outset = theme.highContrast ? 3.0f : 2.0f;
            const float strokeW = theme.highContrast ? 3.0f : 2.2f;
            if (theme.highContrast) {
                out << "<path d=\"" << squircleSvgPath(r.x - 1.0f, r.y - 1.0f, r.w + 2.0f, r.h + 2.0f, baseRad + 1.0f)
                    << "\" fill=\"none\" stroke=\"" << theme.canvasBg.toCssRgba() << "\" stroke-width=\"1.5\"/>\n";
            }
            out << "<path d=\""
                << squircleSvgPath(r.x - outset, r.y - outset, r.w + outset * 2.0f, r.h + outset * 2.0f,
                                   baseRad + outset)
                << "\" fill=\"none\" stroke=\"" << theme.focusRing.toCssRgba() << "\" stroke-width=\"" << fmtF(strokeW)
                << "\"/>\n";
        }
    };

    // Draw fixed nav rail items
    for (const auto& item : tree.items) {
        if (!item.scrollable) renderItem(item);
    }

    // Draw scrollable content items inside clipPath
    out << "<g clip-path=\"url(#contentClip)\">\n";
    for (const auto& item : tree.items) {
        if (item.scrollable) renderItem(item);
    }
    out << "</g>\n";

    out << "</svg>\n";
    return out.str();
}

} // namespace dotisle::cc
