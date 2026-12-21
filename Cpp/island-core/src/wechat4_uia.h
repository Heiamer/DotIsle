#pragma once

#ifdef _WIN32

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <tlhelp32.h>
#include <oleacc.h>
#include <uiautomation.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace island::im::wechat4 {

// 微信 4.x（Weixin.exe / Weixin.dll）Qt 无障碍开关单字节门控：
// 1:1 参考 nodelane-island-plugin/libs/island-wechat/src/gate.rs：
// 仅在用户确认风控警告并开启微信提醒后，扫描 Weixin.dll PE 节区中
// "qt.accessibility.core" 附近的固定指令形状，核对进程内指令一致后将单字节 0 -> 1，
// 失败立即写回 0，监听停止或进程退出时 RAII 自动恢复为 0；不注入代码、不修改磁盘文件。
class AccessibilityGate {
public:
    static AccessibilityGate& instance() {
        static AccessibilityGate g;
        return g;
    }

    ~AccessibilityGate() {
        restore();
    }

    template <typename TreeOpenFn>
    bool ensureOpen(DWORD pid, TreeOpenFn&& treeOpen) {
        if (pid == 0) return false;
        if (treeOpen()) return true;

        std::lock_guard<std::mutex> lock(mu_);
        const ULONGLONG now = GetTickCount64();
        if (lastFailedPid_ == pid && now - lastFailedTick_ < 30000) {
            return false;
        }

        uintptr_t base = 0;
        std::wstring dllPath;
        if (!findWeixinModule(pid, base, dllPath)) {
            lastFailedPid_ = pid;
            lastFailedTick_ = now;
            return false;
        }

        auto sites = scanSitesCached(dllPath);
        if (sites.empty()) {
            lastFailedPid_ = pid;
            lastFailedTick_ = now;
            return false;
        }

        HANDLE proc = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE, FALSE, pid);
        if (!proc) {
            lastFailedPid_ = pid;
            lastFailedTick_ = now;
            return false;
        }

        bool opened = false;
        for (const auto& site : sites) {
            if (!verifyCodeShape(proc, base, site)) continue;
            uint8_t cur = 0;
            if (!readByte(proc, base + site.flagRva, cur) || cur != 0) continue;
            if (!writeByte(proc, base + site.flagRva, 1)) continue;

            const ULONGLONG waitStart = GetTickCount64();
            while (GetTickCount64() - waitStart < 2500) {
                if (treeOpen()) {
                    written_.erase(
                        std::remove_if(written_.begin(), written_.end(),
                                       [pid](const WrittenSite& w) { return w.pid == pid; }),
                        written_.end());
                    written_.push_back(WrittenSite{pid, dllPath, site.checkRva, site.flagRva});
                    lastFailedPid_ = 0;
                    opened = true;
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(120));
            }
            if (opened) break;
            writeByte(proc, base + site.flagRva, 0);
        }

        CloseHandle(proc);
        if (!opened) {
            lastFailedPid_ = pid;
            lastFailedTick_ = now;
        }
        return opened;
    }

    void restore() {
        std::lock_guard<std::mutex> lock(mu_);
        auto items = std::move(written_);
        written_.clear();
        for (const auto& item : items) {
            uintptr_t base = 0;
            std::wstring path;
            if (!findWeixinModule(item.pid, base, path)) continue;
            if (_wcsicmp(path.c_str(), item.path.c_str()) != 0) continue;
            HANDLE proc = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE, FALSE, item.pid);
            if (!proc) continue;
            Site s{item.checkRva, item.flagRva};
            uint8_t cur = 0;
            if (verifyCodeShape(proc, base, s) && readByte(proc, base + s.flagRva, cur) && cur == 1) {
                writeByte(proc, base + s.flagRva, 0);
            }
            CloseHandle(proc);
        }
    }

private:
    struct Site {
        uint32_t checkRva = 0;
        uint32_t flagRva = 0;
    };
    struct Section {
        uint32_t rva = 0;
        uint32_t virtualSize = 0;
        uint32_t rawSize = 0;
        uint32_t rawAt = 0;
        uint32_t flags = 0;
        bool holdsRva(uint32_t v) const noexcept {
            return v >= rva && (v - rva) < std::max(virtualSize, rawSize);
        }
    };
    struct WrittenSite {
        DWORD pid = 0;
        std::wstring path;
        uint32_t checkRva = 0;
        uint32_t flagRva = 0;
    };

    static constexpr size_t kShapeLen = 18;
    static constexpr size_t kCompareAt = 9;
    static constexpr size_t kMaxSites = 4;
    static constexpr uint32_t kNear = 0x20000u;
    static constexpr uint32_t kExec = 0x20000000u;
    static constexpr uint32_t kWrite = 0x80000000u;
    static constexpr size_t kBlock = 1u << 20;
    static constexpr size_t kOverlap = 32;

    std::mutex mu_;
    std::vector<WrittenSite> written_;
    std::wstring cachedPath_;
    uint64_t cachedLen_ = 0;
    std::vector<Site> cachedSites_;
    DWORD lastFailedPid_ = 0;
    ULONGLONG lastFailedTick_ = 0;

    static std::optional<int64_t> matchShape(const uint8_t* code, size_t avail) noexcept {
        if (avail < kShapeLen) return std::nullopt;
        if (code[0] != 0x48 || code[1] != 0x85 || code[2] != 0xC9 ||
            code[3] != 0x0F || code[4] != 0x84) return std::nullopt;
        if (code[9] != 0x80 || code[10] != 0x3D || code[15] != 0x00 ||
            code[16] != 0x0F || code[17] != 0x84) return std::nullopt;
        int32_t disp = 0;
        std::memcpy(&disp, code + 11, sizeof(disp));
        return static_cast<int64_t>(kCompareAt) + 7 + static_cast<int64_t>(disp);
    }

    static bool findWeixinModule(DWORD pid, uintptr_t& outBase, std::wstring& outPath) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snap == INVALID_HANDLE_VALUE) return false;
        MODULEENTRY32W me{};
        me.dwSize = sizeof(me);
        bool ok = false;
        if (Module32FirstW(snap, &me)) {
            do {
                if (_wcsicmp(me.szModule, L"Weixin.dll") == 0 && me.szExePath[0] != L'\0') {
                    outBase = reinterpret_cast<uintptr_t>(me.modBaseAddr);
                    outPath = me.szExePath;
                    ok = true;
                    break;
                }
            } while (Module32NextW(snap, &me));
        }
        CloseHandle(snap);
        return ok;
    }

    static bool readByte(HANDLE proc, uintptr_t addr, uint8_t& out) {
        SIZE_T n = 0;
        return ReadProcessMemory(proc, reinterpret_cast<LPCVOID>(addr), &out, 1, &n) && n == 1;
    }

    static bool writeByte(HANDLE proc, uintptr_t addr, uint8_t val) {
        SIZE_T n = 0;
        return WriteProcessMemory(proc, reinterpret_cast<LPVOID>(addr), &val, 1, &n) && n == 1;
    }

    static bool verifyCodeShape(HANDLE proc, uintptr_t base, const Site& site) {
        uint8_t code[kShapeLen]{};
        SIZE_T n = 0;
        if (!ReadProcessMemory(proc, reinterpret_cast<LPCVOID>(base + site.checkRva), code, kShapeLen, &n) || n != kShapeLen) {
            return false;
        }
        auto target = matchShape(code, kShapeLen);
        return target.has_value() && (static_cast<int64_t>(site.checkRva) + *target == static_cast<int64_t>(site.flagRva));
    }

    std::vector<Site> scanSitesCached(const std::wstring& path) {
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) return {};
        uint64_t len = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        if (path == cachedPath_ && len == cachedLen_) return cachedSites_;

        auto sites = scanPeFile(path, len);
        cachedPath_ = path;
        cachedLen_ = len;
        cachedSites_ = sites;
        return sites;
    }

    static std::vector<Site> scanPeFile(const std::wstring& path, uint64_t fileLen) {
        std::ifstream f(path, std::ios::binary);
        if (!f) return {};

        uint8_t head[4096]{};
        f.read(reinterpret_cast<char*>(head), sizeof(head));
        const size_t headRead = static_cast<size_t>(f.gcount());
        if (headRead < 0x40 || head[0] != 'M' || head[1] != 'Z') return {};

        uint32_t pe = 0;
        std::memcpy(&pe, head + 0x3C, sizeof(pe));
        if (pe + 26 > headRead || std::memcmp(head + pe, "PE\0\0", 4) != 0) return {};

        uint16_t count = 0, optional = 0, magic = 0;
        std::memcpy(&count, head + pe + 6, sizeof(count));
        std::memcpy(&optional, head + pe + 20, sizeof(optional));
        std::memcpy(&magic, head + pe + 24, sizeof(magic));
        if (magic != 0x20B) return {}; // 仅支持 x64 PE32+

        const size_t table = static_cast<size_t>(pe) + 24 + optional;
        std::vector<Section> secs;
        secs.reserve(count);
        for (uint16_t i = 0; i < count; ++i) {
            const size_t off = table + static_cast<size_t>(i) * 40;
            if (off + 40 > headRead) break;
            Section s{};
            std::memcpy(&s.virtualSize, head + off + 8, 4);
            std::memcpy(&s.rva, head + off + 12, 4);
            std::memcpy(&s.rawSize, head + off + 16, 4);
            std::memcpy(&s.rawAt, head + off + 20, 4);
            std::memcpy(&s.flags, head + off + 36, 4);
            if (s.rawSize > 0) secs.push_back(s);
        }
        if (secs.empty()) return {};

        constexpr char kCoreStr[] = "qt.accessibility.core";
        constexpr size_t kCoreLen = sizeof(kCoreStr) - 1;
        std::optional<uint32_t> coreRva;

        std::vector<uint8_t> buf(kBlock + kOverlap);
        auto scanSec = [&](const Section& sec, auto&& fn) {
            const uint64_t end = std::min<uint64_t>(fileLen, static_cast<uint64_t>(sec.rawAt) + sec.rawSize);
            uint64_t at = sec.rawAt;
            while (at < end) {
                const size_t want = static_cast<size_t>(std::min<uint64_t>(buf.size(), end - at));
                f.clear();
                f.seekg(static_cast<std::streamoff>(at), std::ios::beg);
                f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(want));
                const size_t got = static_cast<size_t>(f.gcount());
                if (got == 0) break;
                fn(buf.data(), got, at);
                at += kBlock;
            }
        };

        for (const auto& sec : secs) {
            if ((sec.flags & kExec) != 0 || coreRva.has_value()) continue;
            scanSec(sec, [&](const uint8_t* data, size_t got, uint64_t at) {
                if (coreRva.has_value() || got < kCoreLen) return;
                for (size_t i = 0; i + kCoreLen <= got; ++i) {
                    if (std::memcmp(data + i, kCoreStr, kCoreLen) == 0) {
                        int64_t rva = static_cast<int64_t>(sec.rva) + (static_cast<int64_t>(at + i) - sec.rawAt);
                        if (rva >= 0 && rva <= UINT32_MAX) {
                            coreRva = static_cast<uint32_t>(rva);
                            return;
                        }
                    }
                }
            });
        }

        std::vector<Site> shapes;
        std::vector<uint32_t> uses;
        for (const auto& sec : secs) {
            if ((sec.flags & kExec) == 0) continue;
            scanSec(sec, [&](const uint8_t* data, size_t got, uint64_t at) {
                const size_t limit = std::min(got, kBlock);
                for (size_t i = 0; i < limit; ++i) {
                    const uint8_t b = data[i];
                    if (b != 0x48 && b != 0x8D) continue;
                    const int64_t rva64 = static_cast<int64_t>(sec.rva) + (static_cast<int64_t>(at + i) - sec.rawAt);
                    if (rva64 < 0 || rva64 > UINT32_MAX) continue;
                    const uint32_t rva = static_cast<uint32_t>(rva64);
                    if (b == 0x48) {
                        if (auto target = matchShape(data + i, got - i)) {
                            const int64_t flag64 = static_cast<int64_t>(rva) + *target;
                            if (flag64 > 0 && flag64 <= UINT32_MAX) {
                                const uint32_t flagRva = static_cast<uint32_t>(flag64);
                                bool inWritable = std::any_of(secs.begin(), secs.end(), [&](const Section& s) {
                                    return (s.flags & kWrite) != 0 && s.holdsRva(flagRva);
                                });
                                if (inWritable) shapes.push_back(Site{rva, flagRva});
                            }
                        }
                    } else if (coreRva.has_value() && i + 6 <= got && (data[i + 1] & 0xC7) == 0x05) {
                        int32_t disp = 0;
                        std::memcpy(&disp, data + i + 2, sizeof(disp));
                        const int64_t target = static_cast<int64_t>(rva) + 6 + disp;
                        if (target >= 0 && static_cast<uint64_t>(target) == *coreRva) {
                            uses.push_back(rva);
                        }
                    }
                }
            });
        }

        if (shapes.empty()) return {};

        auto distOf = [&](const Site& s) -> uint32_t {
            uint32_t best = UINT32_MAX;
            for (uint32_t u : uses) {
                uint32_t d = (u > s.checkRva) ? (u - s.checkRva) : (s.checkRva - u);
                if (d < best) best = d;
            }
            return best;
        };

        std::vector<Site> unique;
        for (const auto& s : shapes) {
            bool dup = std::any_of(unique.begin(), unique.end(), [&](const Site& x) { return x.flagRva == s.flagRva; });
            if (!dup) unique.push_back(s);
        }
        std::sort(unique.begin(), unique.end(), [&](const Site& a, const Site& b) {
            return distOf(a) < distOf(b);
        });

        std::vector<Site> nearSites;
        for (const auto& s : unique) {
            if (distOf(s) <= kNear) nearSites.push_back(s);
        }
        auto& out = nearSites.empty() ? unique : nearSites;
        if (out.size() > kMaxSites) out.resize(kMaxSites);
        return out;
    }
};

struct ParsedWeChatSession {
    std::wstring key;
    std::wstring title;
    std::wstring sender;
    std::wstring body;
    uint32_t unread = 0;
    bool hasUnread = false;
    bool muted = false;
    bool mention = false;
    bool isSelected = false;
};

inline std::wstring trimWs(std::wstring_view sv) {
    size_t a = 0;
    while (a < sv.size() && (sv[a] == L' ' || sv[a] == L'\t' || sv[a] == L'\r' || sv[a] == L'\n')) ++a;
    size_t b = sv.size();
    while (b > a && (sv[b - 1] == L' ' || sv[b - 1] == L'\t' || sv[b - 1] == L'\r' || sv[b - 1] == L'\n')) --b;
    return std::wstring(sv.substr(a, b - a));
}

inline std::optional<uint32_t> parseUnreadCount(std::wstring_view line) {
    std::wstring s = trimWs(line);
    if (s.size() >= 2 && s.front() == L'[' && s.back() == L']') {
        s = trimWs(std::wstring_view(s).substr(1, s.size() - 2));
    }
    auto stripSuffix = [](std::wstring_view v, std::wstring_view suf) -> std::optional<std::wstring_view> {
        if (v.size() >= suf.size() && v.substr(v.size() - suf.size()) == suf) {
            return v.substr(0, v.size() - suf.size());
        }
        return std::nullopt;
    };
    std::wstring_view num = s;
    bool hadUnit = false;
    for (auto suf : {L"条未读消息", L"条未读", L"条新消息", L"条"}) {
        if (auto r = stripSuffix(num, suf)) {
            num = *r;
            hadUnit = true;
            break;
        }
    }
    if (!hadUnit && !(line.size() >= 2 && line.front() == L'[' && line.back() == L']')) {
        return std::nullopt;
    }
    std::wstring n = trimWs(num);
    if (!n.empty() && n.back() == L'+') n.pop_back();
    if (n.empty() || n.size() > 5) return std::nullopt;
    uint32_t val = 0;
    for (wchar_t ch : n) {
        if (ch < L'0' || ch > L'9') return std::nullopt;
        val = val * 10 + static_cast<uint32_t>(ch - L'0');
    }
    return val;
}

inline bool isWeChatTimestamp(std::wstring_view s) {
    if (s == L"刚刚" || s == L"昨天" || s == L"前天") return true;
    if (s.starts_with(L"昨天") || s.starts_with(L"星期")) return true;
    int digits = 0;
    bool hasSep = false;
    for (wchar_t ch : s) {
        if (ch >= L'0' && ch <= L'9') ++digits;
        else if (ch == L':' || ch == L'/' || ch == L'-' || ch == L' ') hasSep = true;
        else return false;
    }
    return digits >= 3 && hasSep && s.size() <= 16;
}

inline std::optional<ParsedWeChatSession> parseWeChat4SessionRow(std::wstring_view rawName, std::wstring_view autoId) {
    std::vector<std::wstring> lines;
    size_t start = 0;
    while (start <= rawName.size()) {
        size_t nl = rawName.find(L'\n', start);
        std::wstring_view part = (nl == std::wstring_view::npos) ? rawName.substr(start) : rawName.substr(start, nl - start);
        std::wstring t = trimWs(part);
        if (!t.empty()) lines.push_back(std::move(t));
        if (nl == std::wstring_view::npos) break;
        start = nl + 1;
    }
    if (lines.size() < 2) return std::nullopt;
    if (lines[0] == L"折叠的聊天") return std::nullopt;

    ParsedWeChatSession out;
    out.title = lines[0];
    if (autoId.starts_with(L"session_item_") && autoId.size() > 13) {
        out.key = std::wstring(autoId.substr(13));
    } else {
        out.key = out.title;
    }

    std::vector<std::wstring> bodyParts;
    for (size_t i = 1; i < lines.size(); ++i) {
        const auto& ln = lines[i];
        if (auto c = parseUnreadCount(ln)) {
            out.unread = *c;
            out.hasUnread = true;
            continue;
        }
        if (ln == L"消息免打扰" || ln == L"免打扰" || ln == L"静音") {
            out.muted = true;
            continue;
        }
        if (ln == L"有人@我" || ln == L"@我" || ln == L"[有人@我]") {
            out.mention = true;
            continue;
        }
        if (ln == L"已置顶" || ln == L"置顶聊天" || ln == L"有新消息" || ln == L"以下为新消息" ||
            ln == L"群聊" || ln == L"服务号" || ln == L"服务通知" || ln == L"公众号" || ln == L"订阅号") {
            continue;
        }
        if (isWeChatTimestamp(ln)) continue;
        bodyParts.push_back(ln);
    }

    std::wstring preview;
    for (const auto& p : bodyParts) {
        if (!preview.empty()) preview += L' ';
        preview += p;
    }
    // 清理行首内嵌 [N条] / [有人@我]
    while (!preview.empty() && preview.front() == L'[') {
        size_t close = preview.find(L']');
        if (close == std::wstring::npos || close > 12) break;
        std::wstring_view tag(preview.data(), close + 1);
        if (tag == L"[有人@我]" || tag == L"[有人@你]") {
            out.mention = true;
            preview = trimWs(std::wstring_view(preview).substr(close + 1));
            continue;
        }
        if (auto c = parseUnreadCount(tag)) {
            if (!out.hasUnread) {
                out.unread = *c;
                out.hasUnread = true;
            }
            preview = trimWs(std::wstring_view(preview).substr(close + 1));
            continue;
        }
        break;
    }

    // 过滤自发消息
    if (preview.starts_with(L"我:") || preview.starts_with(L"我：") ||
        preview.starts_with(L"You:") || preview.starts_with(L"You：")) {
        return std::nullopt;
    }

    out.sender = out.title;
    out.body = preview;
    return out;
}

// 采样微信 4.x 会话列表，返回最新一条非免打扰（或被 @我）且有未读的消息（带联系人名与完整正文）
inline bool probeWeChat4SessionList(IUIAutomation* automation, HWND hwnd,
                                    std::wstring& outSender, std::wstring& outBody) {
    if (!automation || !hwnd || !IsWindow(hwnd) || IsHungAppWindow(hwnd)) return false;

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) return false;

    // 1. 先尝试标准 MSAA OBJID_CLIENT 轻触 Qt 无障碍桥
    {
        void* acc = nullptr;
        if (SUCCEEDED(AccessibleObjectFromWindow(hwnd, static_cast<DWORD>(OBJID_CLIENT), IID_IAccessible, &acc)) && acc) {
            reinterpret_cast<IUnknown*>(acc)->Release();
        }
    }

    auto isTreeOpen = [&]() -> bool {
        IUIAutomationElement* root = nullptr;
        if (FAILED(automation->ElementFromHandle(hwnd, &root)) || !root) return false;
        BSTR cls = nullptr;
        bool open = false;
        if (SUCCEEDED(root->get_CurrentClassName(&cls)) && cls) {
            open = wcsncmp(cls, L"mmui::", 6) == 0;
            SysFreeString(cls);
        }
        root->Release();
        return open;
    };

    // 2. 若控件树未打开，按 nodelane-island gate.rs 方案打开 Weixin.dll Qt 无障碍标志字节（退出自动恢复 0）
    if (!isTreeOpen()) {
        if (!AccessibilityGate::instance().ensureOpen(pid, isTreeOpen)) {
            return false;
        }
    }

    IUIAutomationElement* root = nullptr;
    if (FAILED(automation->ElementFromHandle(hwnd, &root)) || !root) return false;

    VARIANT vList{}; vList.vt = VT_I4; vList.lVal = UIA_ListControlTypeId;
    VARIANT vItem{}; vItem.vt = VT_I4; vItem.lVal = UIA_ListItemControlTypeId;
    IUIAutomationCondition* listCond = nullptr;
    IUIAutomationCondition* itemCond = nullptr;
    IUIAutomationCacheRequest* cache = nullptr;

    bool found = false;
    if (SUCCEEDED(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, vList, &listCond)) &&
        SUCCEEDED(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, vItem, &itemCond)) &&
        SUCCEEDED(automation->CreateCacheRequest(&cache)) &&
        listCond && itemCond && cache) {
        cache->AddProperty(UIA_NamePropertyId);
        cache->AddProperty(UIA_AutomationIdPropertyId);
        cache->AddProperty(UIA_ClassNamePropertyId);
        cache->AddProperty(UIA_SelectionItemIsSelectedPropertyId);

        IUIAutomationElementArray* lists = nullptr;
        if (SUCCEEDED(root->FindAll(TreeScope_Descendants, listCond, &lists)) && lists) {
            int listCount = 0;
            lists->get_Length(&listCount);
            const int maxLists = std::min(listCount, 12);
            for (int li = 0; li < maxLists && !found; ++li) {
                IUIAutomationElement* listEl = nullptr;
                if (FAILED(lists->GetElement(li, &listEl)) || !listEl) continue;

                BSTR bAid = nullptr, bCls = nullptr, bName = nullptr;
                listEl->get_CurrentAutomationId(&bAid);
                listEl->get_CurrentClassName(&bCls);
                listEl->get_CurrentName(&bName);
                std::wstring aid = bAid ? bAid : L"";
                std::wstring cls = bCls ? bCls : L"";
                std::wstring lname = bName ? bName : L"";
                if (bAid) SysFreeString(bAid);
                if (bCls) SysFreeString(bCls);
                if (bName) SysFreeString(bName);

                // 明确跳过右侧聊天气泡列表，只读左侧会话列表
                const bool skipList = (aid == L"chat_message_list" || cls == L"mmui::RecyclerListView");
                const bool isSession = (aid == L"session_list" || lname == L"会话" || cls == L"mmui::XTableView");
                if (!skipList && isSession) {
                    IUIAutomationElementArray* items = nullptr;
                    if (SUCCEEDED(listEl->FindAllBuildCache(TreeScope_Children, itemCond, cache, &items)) && items) {
                        int itemCount = 0;
                        items->get_Length(&itemCount);
                        const int scanMax = std::min(itemCount, 30);
                        for (int ii = 0; ii < scanMax; ++ii) {
                            IUIAutomationElement* itEl = nullptr;
                            if (FAILED(items->GetElement(ii, &itEl)) || !itEl) continue;

                            BSTR iName = nullptr, iAid = nullptr, iCls = nullptr;
                            itEl->get_CachedName(&iName);
                            itEl->get_CachedAutomationId(&iAid);
                            itEl->get_CachedClassName(&iCls);
                            std::wstring sName = iName ? iName : L"";
                            std::wstring sAid = iAid ? iAid : L"";
                            std::wstring sCls = iCls ? iCls : L"";
                            if (iName) SysFreeString(iName);
                            if (iAid) SysFreeString(iAid);
                            if (iCls) SysFreeString(iCls);
                            itEl->Release();

                            if (sCls != L"mmui::ChatSessionCell" && !sAid.starts_with(L"session_item_")) {
                                continue;
                            }
                            auto parsed = parseWeChat4SessionRow(sName, sAid);
                            if (!parsed) continue;
                            // 严格忽略免打扰会话（除非有人 @我）
                            if (parsed->muted && !parsed->mention) continue;
                            if (parsed->unread == 0 && !parsed->mention) continue;
                            if (parsed->body.empty()) continue;

                            outSender = parsed->title;
                            outBody = parsed->mention ? (L"[有人@我] " + parsed->body) : parsed->body;
                            found = true;
                            break;
                        }
                        items->Release();
                    }
                }
                listEl->Release();
            }
            lists->Release();
        }
    }

    if (cache) cache->Release();
    if (itemCond) itemCond->Release();
    if (listCond) listCond->Release();
    root->Release();
    return found;
}

} // namespace island::im::wechat4

#endif // _WIN32
