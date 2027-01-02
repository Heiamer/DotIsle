#pragma once
#include "activity.h"
#include "async_telemetry.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <vector>

namespace island::workbench_audio {
struct Edit { std::wstring id; int level = 0; };
struct Request {
    uint64_t nowMs = 0;
    std::wstring endpointId;
    std::vector<Edit> edits;
    bool hideSessionNames = false;
};
struct Snapshot {
    std::wstring endpointId, error;
    std::vector<WorkbenchAudioRow> rows;
};
inline Request coalesce(const Request& before, const Request& after) {
    Request merged = after;
    if (merged.endpointId.empty()) merged.endpointId = before.endpointId;
    if (!before.endpointId.empty() && !after.endpointId.empty() && before.endpointId!=after.endpointId) return merged;
    for (const auto& edit : before.edits) {
        if (std::ranges::find(merged.edits,edit.id,&Edit::id)==merged.edits.end()) merged.edits.push_back(edit);
    }
    return merged;
}
inline std::wstring friendlyAppName(std::wstring_view rawStem) {
    if (rawStem.empty()) return L"音频会话";
    std::wstring lower;
    lower.reserve(rawStem.size());
    for (wchar_t ch : rawStem) lower.push_back((ch >= L'A' && ch <= L'Z') ? static_cast<wchar_t>(ch - L'A' + L'a') : ch);
    if (lower == L"cloudmusic") return L"网易云音乐";
    if (lower == L"qqmusic") return L"QQ 音乐";
    if (lower == L"kugou") return L"酷狗音乐";
    if (lower == L"kuwomusic" || lower == L"kwmusic") return L"酷我音乐";
    if (lower == L"lx-music-desktop") return L"洛雪音乐";
    if (lower == L"applemusic") return L"Apple Music";
    if (lower == L"spotify") return L"Spotify";
    if (lower == L"msedge") return L"Edge";
    if (lower == L"chrome") return L"Chrome";
    if (lower == L"firefox") return L"Firefox";
    if (lower == L"bilibili") return L"哔哩哔哩";
    if (lower == L"potplayermini64" || lower == L"potplayermini") return L"PotPlayer";
    if (lower == L"vlc") return L"VLC";
    if (lower == L"wechat" || lower == L"weixin") return L"微信";
    if (lower == L"qq") return L"QQ";
    if (lower == L"discord") return L"Discord";
    if (lower == L"obs64" || lower == L"obs32") return L"OBS";
    if (lower == L"wemeetapp") return L"腾讯会议";
    if (lower == L"dingtalk") return L"钉钉";
    if (lower == L"feishu" || lower == L"lark") return L"飞书";
    if (lower == L"steam" || lower == L"steamwebhelper") return L"Steam";
    std::wstring out(rawStem);
    if (!out.empty() && out.front() >= L'a' && out.front() <= L'z') {
        const bool allLowerAscii = std::ranges::all_of(out, [](wchar_t ch) {
            return ch < 128 && !(ch >= L'A' && ch <= L'Z');
        });
        if (allLowerAscii) out.front() = static_cast<wchar_t>(out.front() - L'a' + L'A');
    }
    return out;
}
void sample(const Request& request,const std::atomic<bool>& cancelled,Snapshot& result);
}
