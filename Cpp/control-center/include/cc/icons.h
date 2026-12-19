#pragma once

#include <vector>

namespace dotisle::cc {

enum class IconId {
    BrandMark,
    Overview,
    Island,
    Widgets,
    Palette,
    Integrations,
    System,
    Eye,
    Pin,
    Fullscreen,
    Sparkles,
    Opacity,
    Width,
    Radius,
    FontSize,
    Dock,
    Expand,
    Sun,
    Moon,
    Music,
    Check,
    ChevronRight,
    Clock,
    Calendar,
    Cpu,
    CloudSun,
    Plus,
    Trash,
    Refresh,
    Monitor,
    Lock,
    EyeOff,
    Droplet,
    Layers,
    TypeFont,
    Contrast,
    Bell,
    BellOff,
    Mail,
    Shield,
    Inbox,
    SparkGauge,
    Keyboard,
    Download,
    FolderOpen,
    RotateCcw,
    Info,
    Terminal,
    Search,
    ChevronDown,
    Heart,
    Play,
    Pause,
    SkipBack,
    SkipForward,
};

enum class VectorCmdType {
    MoveTo,
    LineTo,
    CubicTo,
    Close,
    Circle,
    RoundedRect,
};

struct VectorCmd {
    VectorCmdType type = VectorCmdType::MoveTo;
    float x1 = 0.0f;
    float y1 = 0.0f;
    float x2 = 0.0f;
    float y2 = 0.0f;
    float x3 = 0.0f;
    float y3 = 0.0f;
    bool filled = false;
    float strokeWidth = 1.85f;
};

struct IconDefinition {
    float viewBox = 24.0f;
    std::vector<VectorCmd> commands;
};

[[nodiscard]] const IconDefinition& getIcon(IconId id);

} // namespace dotisle::cc
