#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace island::startup {

inline constexpr double kTotalDurationMs = 1400.0;

// Verbatim viewBox from docs/brand/dotisle-wordmark.svg & dotisle-wordmark-light.svg
struct ViewBox {
    float x = -20.0f;
    float y = -16.0f;
    float w = 368.0f;
    float h = 197.8876f;
};

inline constexpr ViewBox kWordmarkViewBox{};
inline constexpr size_t kWordmarkPathCount = 7;

// Returns the exact 7 verbatim Rossela SVG path strings from docs/brand/dotisle-wordmark.svg.
const std::array<std::string_view, kWordmarkPathCount>& wordmarkSvgPaths() noexcept;

// Canonical 9-glyph atlas shared across background, scramble wave, and glyph-locked mode:
// 0:'·' 1:'+' 2:':' 3:'-' 4:'#' 5:'D' 6:'□' 7:'▲' 8:'■'
inline constexpr size_t kAtlasGlyphCount = 9;
inline constexpr std::array<char32_t, kAtlasGlyphCount> kAtlasGlyphs = {
    U'\u00B7', // 0: ·
    U'+',      // 1: +
    U':',      // 2: :
    U'-',      // 3: -
    U'#',      // 4: #
    U'D',      // 5: D
    U'\u25A1', // 6: □
    U'\u25B2', // 7: ▲
    U'\u25A0', // 8: ■
};

// Static background glyph table: ['·', '·', '·', '+', ':', '·', '·', '-']
inline constexpr std::array<uint8_t, 8> kBgGlyphIndices = {0, 0, 0, 1, 2, 0, 0, 3};

// Scramble wave glyph table: ['#', 'D', '□', '▲', ':', '+', '·']
inline constexpr std::array<uint8_t, 7> kScrambleGlyphIndices = {4, 5, 6, 7, 2, 1, 0};

enum class Phase : uint8_t {
    Decode = 0,     // [0.00, 0.40)  0.00s - 0.56s
    GlyphHold = 1,  // [0.40, 0.53)  0.56s - 0.74s
    Morph = 2,      // [0.53, 0.74)  0.74s - 1.04s
    VectorHold = 3, // [0.74, 0.84)  1.04s - 1.18s
    FadeOut = 4,    // [0.84, 1.00)  1.18s - 1.40s
    Finished = 5,   // >= 1.00
};

enum class LockStyle : uint8_t {
    Block = 0, // Crisp solid square with pad = max(0.7, cell * 0.14)
    Glyph = 1, // Monochrome 'D' / '#' / '■'
};

enum class ThemeMode : uint8_t {
    Auto = 0,   // Follow system/app dark/light theme
    Dark = 1,   // Smoked dark (#111214)
    Light = 2,  // Cool paper light (#F4F5F7)
    Accent = 3, // Fullscreen solid accent
};

enum class AccentPreset : uint8_t {
    ElectricBlue = 0, // #0066FF (default)
    SignalOrange = 1, // #EA580C
    MossGreen = 2,    // #16A34A
};

struct ColorRgba {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;

    bool operator==(const ColorRgba&) const = default;
};

struct PaletteTokens {
    ThemeMode resolvedTheme = ThemeMode::Dark;
    ColorRgba bg{};
    ColorRgba bgGlyph{};
    ColorRgba logo{};
    ColorRgba accent{};
    ColorRgba scrambleHighlight{};
};

struct TargetRect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    float scale = 1.0f;
    float tx = 0.0f;
    float ty = 0.0f;
};

struct MonitorBoundsPx {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

struct OverlayRectPx {
    int left = 0;
    int top = 0;
    int width = 0;
    int height = 0;
};

// Computes a compact, non-fullscreen floating overlay window rectangle anchored near the top-center
// Dynamic Island region of the monitor work area, scaled cleanly by monitor DPI.
OverlayRectPx computeCompactOverlayRect(const MonitorBoundsPx& workArea, uint32_t dpi) noexcept;

struct GridMetrics {
    float width = 0.0f;
    float height = 0.0f;
    float cell = 6.0f;
    int cols = 0;
    int rows = 0;
    float offsetX = 0.0f;
    float offsetY = 0.0f;
    float fontSize = 6.0f;
    float blockPad = 0.84f;
};

struct CellMeta {
    int col = 0;
    int row = 0;
    float cx = 0.0f;
    float cy = 0.0f;
    double seed = 0.0;
    double revealThreshold = 0.0;
    uint8_t bgGlyphIdx = 0;
    uint8_t lockedGlyphIdx = 8; // 5:'D', 4:'#', 8:'■'
    uint8_t inside = 0;
};

struct TimelineState {
    double t = 0.0;
    Phase phase = Phase::Decode;
    double lockStep = 0.0;
    double morph = 0.0;
    double exitStep = 0.0;
    float globalAlpha = 1.0f;
    float glyphAlpha = 1.0f;
    float vectorAlpha = 0.0f;
    bool finished = false;
};

enum class CellColorSlot : uint8_t {
    BgGlyph = 0,
    Logo = 1,
    ScrambleHighlight = 2,
};

struct CellRenderOp {
    bool drawBlock = false;
    uint8_t glyphIdx = 0; // index into kAtlasGlyphs when !drawBlock
    CellColorSlot color = CellColorSlot::BgGlyph;
};

// Parsed SVG path representation (M / L / C / Z) shared by Direct2D & software rasterizer.
struct PathSegment {
    enum class Kind : uint8_t {
        Line = 0,
        Cubic = 1,
    };
    Kind kind = Kind::Line;
    float x1 = 0.0f, y1 = 0.0f;
    float x2 = 0.0f, y2 = 0.0f;
    float x3 = 0.0f, y3 = 0.0f;
};

struct SubPath {
    float startX = 0.0f;
    float startY = 0.0f;
    std::vector<PathSegment> segments;
    bool closed = false;
};

struct ParsedPath {
    std::vector<SubPath> subpaths;
};

struct StartupSignatureConfig {
    bool enabled = true;
    bool animationEnabled = true;
    bool reduceMotionEnabled = false;
    bool persistentReducedMotion = false;
    ThemeMode themeMode = ThemeMode::Auto;
    LockStyle lockStyle = LockStyle::Block;
    AccentPreset accentPreset = AccentPreset::ElectricBlue;
};

struct LaunchContext {
    bool standalone = false;
    bool isTestPipe = false;
    bool warmLaunch = false;
    bool moduleCheck = false;
    bool skipEnvSet = false;
};

enum class LifecycleState : uint8_t {
    Idle = 0,
    Playing = 1,
    Completed = 2,
    Skipped = 3,
    Destroyed = 4,
};

// Deterministic hash matching prototype: frac(sin(c * 127.1 + r * 311.7) * 43758.5453123)
double hashCell(int col, int row) noexcept;

double clamp01(double value) noexcept;
double easeInOutCubic(double x) noexcept;

TargetRect computeTargetRect(float width, float height) noexcept;
GridMetrics computeGridMetrics(float width, float height) noexcept;

TimelineState evaluateTimeline(double normalizedT) noexcept;
CellRenderOp evaluateCell(const CellMeta& cell, const TimelineState& timeline, LockStyle style) noexcept;

PaletteTokens resolvePalette(ThemeMode mode, AccentPreset accent, bool systemDark) noexcept;

// Parses SVG path data supporting M/L/C/Z commands.
ParsedPath parseSvgPath(std::string_view d);
std::vector<ParsedPath> parseWordmarkGeometry();

// Software nonzero-winding Bezier rasterizer producing an 8-bit alpha mask (maskW * maskH).
std::vector<uint8_t> rasterizeWordmarkMask(int maskW, int maskH, const TargetRect& target);

// 5-point supersampling alpha check (center + 4 corners at d = cell * 0.28, threshold > 0.32).
bool sampleMask5PointAlpha(const uint8_t* alphaMask, int maskW, int maskH, float cx, float cy, float cell) noexcept;
bool sampleMask5PointBgra(const uint8_t* bgraMask, int maskW, int maskH, int strideBytes, float cx, float cy,
                          float cell) noexcept;

// Builds precomputed grid cell metadata from an 8-bit alpha mask or 32-bit BGRA mask.
std::vector<CellMeta> buildCellGridFromAlphaMask(const GridMetrics& grid, const uint8_t* alphaMask, int maskW,
                                                 int maskH);
std::vector<CellMeta> buildCellGridFromBgraMask(const GridMetrics& grid, const uint8_t* bgraMask, int maskW, int maskH,
                                                int strideBytes);

// Lightweight JSON parser for DotIsle Data/settings.json (backward compatible with older configs).
StartupSignatureConfig parseStartupConfigJson(std::string_view json) noexcept;

// Evaluates whether startup signature is allowed by app motion policy (uses a11y::isAppMotionAllowed).
bool isStartupMotionAllowed(const StartupSignatureConfig& config) noexcept;

class StartupSignatureController {
public:
    bool shouldTrigger(const LaunchContext& launch, const StartupSignatureConfig& config) const noexcept;
    bool start(uint64_t nowMs, const LaunchContext& launch, const StartupSignatureConfig& config) noexcept;
    TimelineState tick(uint64_t nowMs) noexcept;
    void skip() noexcept;
    void markDestroyed() noexcept;

    LifecycleState state() const noexcept { return state_; }
    bool active() const noexcept { return state_ == LifecycleState::Playing; }
    bool shouldDestroy() const noexcept {
        return state_ == LifecycleState::Completed || state_ == LifecycleState::Skipped;
    }
    bool triggeredOnce() const noexcept { return triggeredOnce_; }
    double progress() const noexcept { return lastTimeline_.t; }

private:
    LifecycleState state_ = LifecycleState::Idle;
    bool triggeredOnce_ = false;
    uint64_t startMs_ = 0;
    TimelineState lastTimeline_{};
};

} // namespace island::startup
