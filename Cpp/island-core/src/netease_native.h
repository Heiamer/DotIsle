#pragma once
#include <windows.h>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace island {

/// 网易云播放器进程目标描述（对应原版 netease_control::Target）。
struct NeteaseTarget {
    DWORD pid = 0;
    std::filesystem::path executable;
    bool backgroundAvailable = false;
    bool operator==(const NeteaseTarget& other) const = default;
};

/// 网易云只读原生时间轴采样结果（对应原版 netease::TimingSample）。
struct NeteaseNativeSample {
    std::wstring songId;
    std::wstring title;
    std::wstring artist;
    double position = 0.0;
    double duration = 0.0;
    bool playing = false;
    bool controlReady = true;
    ULONGLONG capturedMs = 0;
};

/// 网易云免参数只读原生时间轴解析器（支持 x86 与 x64 cloudmusic.dll）。
/// 通过 PE/RTTI 与有界指令数据流分析动态定位 AudioPlayer / AudioPlayInfo 与全局时钟，
/// 仅使用 PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ 进行只读采样。
class NeteaseNative {
public:
    /// 枚举当前运行且拥有主界面窗口的网易云进程（窗口优先，零全局进程快照）。
    static std::vector<NeteaseTarget> findPlayers();

    /// O(1) 检测是否存在网易云主界面窗口（OrpheusBrowserHost）。
    static bool hasPlayerWindow();

    /// 查询指定 PID 当前原生连接失败负缓存/退避冷却截止时间戳（GetTickCount64 毫秒；0 表示无冷却）。
    static ULONGLONG failureCooldownUntilMs(DWORD pid);

    /// 对指定网易云进程进行一次双读一致性原生采样；失败返回 std::nullopt。
    static std::optional<NeteaseNativeSample> read(const NeteaseTarget& target, std::string* errorOut = nullptr);

    /// 静态分析指定 cloudmusic.dll 的 RTTI 与数据流布局（用于单测与诊断）。
    static bool inspectImage(const std::filesystem::path& dllPath, std::string* summaryOut = nullptr);
};

} // namespace island
