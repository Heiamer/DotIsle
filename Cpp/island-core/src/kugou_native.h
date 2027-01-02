#pragma once
#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace island {

/// 酷狗播放器进程目标描述。
struct KuGouTarget {
    DWORD pid = 0;
    std::filesystem::path executable;
    bool operator==(const KuGouTarget& other) const = default;
};

/// 酷狗只读原生内存时间轴采样结果。
struct KuGouNativeSample {
    std::wstring title;
    std::wstring artist;
    uint32_t mixSongId = 0;
    double position = 0.0;
    double duration = 0.0;
    std::optional<bool> playing;
    ULONGLONG capturedMs = 0;
};

/// 酷狗免注入只读原生时间轴解析器（支持已知构建 PE 指纹档案 + x64 签名自适配与防撕裂双读）。
/// 仅申请 PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ，不向目标进程写入或注入代码。
class KuGouNative {
public:
    /// 枚举当前会话内运行中的酷狗客户端进程。
    static std::vector<KuGouTarget> findPlayers();

    /// 对指定酷狗进程执行一次只读内存采样；失败返回 std::nullopt。
    static std::optional<KuGouNativeSample> read(const KuGouTarget& target, std::string* errorOut = nullptr);
};

} // namespace island
