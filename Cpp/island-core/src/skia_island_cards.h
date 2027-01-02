#pragma once

#include "renderer.h"

#include <cstdint>
#include <vector>

namespace island::skia_island {

/// 灵动岛 Skia + Yoga 透明内容层输出缓冲（Premultiplied BGRA，叠加在 DComp/HLSL 光学玻璃外壳之上）
struct RenderedLayer {
    uint32_t widthPx = 0;
    uint32_t heightPx = 0;
    std::vector<uint8_t> bgra;
};

// 当前行使用原生逐字特效时，排版仍由同一个歌词视窗给出。
struct LyricPass {
    float progress = 1.f;
    float lineAge = 0.f; // 当前句切入后的已停留秒数，驱动超长歌词平滑横向自动滚动
    bool overlay = false;
    float center = 0.f;
};

uint64_t hashWorkbench(const Frame& frame, float dpiScale) noexcept;
bool renderWorkbench(const Frame& frame, float dpiScale, RenderedLayer& out);

/// 计算当前双栏音乐展开卡的内容签名（用于 60/120fps 帧间零拷贝复用）
uint64_t hashMusicDualCard(const Frame& frame, unsigned accentRgb, float dpiScale, const LyricPass& lyrics) noexcept;

/// 使用 Skia + Meta Yoga Flexbox 渲染灵动岛双栏音乐展开大卡（560×192 透明前景层，严格对齐 MusicLayout 交互热区）
bool renderMusicDualCard(
    const Frame& frame,
    unsigned accentRgb,
    float dpiScale,
    RenderedLayer& out, LyricPass& lyrics);

/// 判断展开活动卡片是否由 Skia + Yoga 管线渲染（不含 shelf:main 系统图标拖拽面板）
bool supportsExpandedActivity(const Activity& card) noexcept;

/// 计算展开活动卡片内容签名（用于帧间位图缓存）
uint64_t hashExpandedActivity(const Frame& frame, unsigned tintRgb, float dpiScale) noexcept;

/// 使用 Skia + Meta Yoga Flexbox 渲染灵动岛 6 类核心展开活动卡片（404×168 透明前景层，严格对齐 ActivityLayout 命中坐标）
bool renderExpandedActivity(
    const Frame& frame,
    unsigned tintRgb,
    float dpiScale,
    RenderedLayer& out);

/// 计算常驻自由拼接胶囊长条内容签名
uint64_t hashInlineStrip(const Frame& frame, float dpiScale) noexcept;

/// 使用 Skia 渲染常驻自由拼接胶囊长条（TierS_Strip Inline 34dp / Classic 42dp，严格对齐 frame.stripTiles 坐标）
bool renderInlineStrip(
    const Frame& frame,
    float dpiScale,
    float& outDipW,
    float& outDipH,
    RenderedLayer& out);

} // namespace island::skia_island
