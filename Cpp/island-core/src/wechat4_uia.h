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
#include <oleauto.h>
#include <uiautomation.h>
#include <wincrypt.h>
#include <wintrust.h>
#include <softpub.h>
#include <aclapi.h>
#include <sddl.h>

#include "wechat4_logic.h"
#include "pe_and_int_guard.h"
#include "system_library_loader.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cwchar>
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

        uint64_t myEpoch = 0;
        const ULONGLONG now = GetTickCount64();
        {
            std::lock_guard<std::mutex> lock(stateMu_);
            if (inProgress_) {
                return false;
            }
            if (lastFailedPid_ == pid && now - lastFailedTick_ < 30000) {
                return false;
            }
            inProgress_ = true;
            myEpoch = waitCtrl_.beginWait();
        }
        struct InProgressGuard {
            std::mutex& mu;
            bool& flag;
            ~InProgressGuard() {
                std::lock_guard<std::mutex> lk(mu);
                flag = false;
            }
        } guard{stateMu_, inProgress_};

        if (waitCtrl_.isCancelled(myEpoch)) {
            return false;
        }

        uintptr_t base = 0;
        std::wstring dllPath;
        if (!findWeixinModule(pid, base, dllPath)) {
            if (!waitCtrl_.isCancelled(myEpoch)) {
                std::lock_guard<std::mutex> lock(stateMu_);
                lastFailedPid_ = pid;
                lastFailedTick_ = now;
            }
            return false;
        }

        auto sites = scanSitesCached(dllPath);
        if (sites.empty()) {
            if (!waitCtrl_.isCancelled(myEpoch)) {
                std::lock_guard<std::mutex> lock(stateMu_);
                lastFailedPid_ = pid;
                lastFailedTick_ = now;
            }
            return false;
        }

        if (waitCtrl_.isCancelled(myEpoch)) {
            return false;
        }

        HANDLE proc = OpenProcess(PROCESS_VM_OPERATION | PROCESS_VM_READ | PROCESS_VM_WRITE, FALSE, pid);
        if (!proc) {
            if (!waitCtrl_.isCancelled(myEpoch)) {
                std::lock_guard<std::mutex> lock(stateMu_);
                lastFailedPid_ = pid;
                lastFailedTick_ = now;
            }
            return false;
        }

        bool opened = false;
        bool cancelled = false;
        for (const auto& site : sites) {
            if (waitCtrl_.isCancelled(myEpoch)) {
                cancelled = true;
                break;
            }
            if (!verifyCodeShape(proc, base, site)) continue;
            uint8_t cur = 0;
            if (!readByte(proc, base + site.flagRva, cur) || cur != 0) continue;
            if (!writeByte(proc, base + site.flagRva, 1)) continue;

            const bool becameOpen = waitCtrl_.waitUntil(
                myEpoch,
                std::chrono::milliseconds(2500),
                std::chrono::milliseconds(120),
                [&]() { return treeOpen(); });

            if (becameOpen) {
                std::lock_guard<std::mutex> lock(stateMu_);
                if (waitCtrl_.isCancelled(myEpoch)) {
                    cancelled = true;
                } else {
                    written_.erase(
                        std::remove_if(written_.begin(), written_.end(),
                                       [pid](const WrittenSite& w) { return w.pid == pid; }),
                        written_.end());
                    written_.push_back(WrittenSite{pid, dllPath, site.checkRva, site.flagRva});
                    lastFailedPid_ = 0;
                    opened = true;
                }
            } else if (waitCtrl_.isCancelled(myEpoch)) {
                cancelled = true;
            }

            if (opened) {
                break;
            }
            writeByte(proc, base + site.flagRva, 0);
            if (cancelled) {
                break;
            }
        }

        CloseHandle(proc);
        if (!opened && !cancelled) {
            std::lock_guard<std::mutex> lock(stateMu_);
            lastFailedPid_ = pid;
            lastFailedTick_ = now;
        }
        return opened;
    }

    void cancelPending() noexcept {
        waitCtrl_.cancel();
    }

    void restore() {
        waitCtrl_.cancel();
        std::vector<WrittenSite> items;
        {
            std::lock_guard<std::mutex> lock(stateMu_);
            items = std::move(written_);
            written_.clear();
        }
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

    GateWaitController waitCtrl_;
    std::mutex stateMu_;
    bool inProgress_ = false;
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
        {
            std::lock_guard<std::mutex> lock(stateMu_);
            if (path == cachedPath_ && len == cachedLen_) return cachedSites_;
        }

        auto sites = scanPeFile(path, len);
        {
            std::lock_guard<std::mutex> lock(stateMu_);
            cachedPath_ = path;
            cachedLen_ = len;
            cachedSites_ = sites;
        }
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
        if (!island::pe_int_guard::isValidPeHeaderOffset(pe, headRead) ||
            std::memcmp(head + static_cast<size_t>(pe), "PE\0\0", 4) != 0) return {};

        const size_t peOff = static_cast<size_t>(pe);
        uint16_t count = 0, optional = 0, magic = 0;
        std::memcpy(&count, head + peOff + 6, sizeof(count));
        std::memcpy(&optional, head + peOff + 20, sizeof(optional));
        std::memcpy(&magic, head + peOff + 24, sizeof(magic));
        if (magic != 0x20B) return {}; // 仅支持 x64 PE32+

        std::vector<Section> secs;
        secs.reserve(count);
        for (uint16_t i = 0; i < count; ++i) {
            const auto offOpt = island::pe_int_guard::checkedPeSectionEntryOffset(pe, optional, i, headRead);
            if (!offOpt) break;
            const size_t off = *offOpt;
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

// 采样微信 4.x 会话列表快照（包含免打扰、折叠聊天、公众号与有效会话），供闪烁交叉验证与正文读取共用
inline WeChatSessionSnapshot captureWeChat4SessionSnapshot(IUIAutomation* automation, HWND hwnd) {
    WeChatSessionSnapshot snap;
    if (!automation || !hwnd || !IsWindow(hwnd) || IsHungAppWindow(hwnd)) {
        return snap;
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!pid) {
        return snap;
    }

    // 1. 先尝试标准 MSAA OBJID_CLIENT 轻触 Qt 无障碍桥
    {
        void* acc = nullptr;
        if (SUCCEEDED(AccessibleObjectFromWindow(hwnd, static_cast<DWORD>(OBJID_CLIENT), IID_IAccessible, &acc)) && acc) {
            reinterpret_cast<IUnknown*>(acc)->Release();
        }
    }

    IUIAutomationCacheRequest* rootCache = nullptr;
    if (SUCCEEDED(automation->CreateCacheRequest(&rootCache)) && rootCache) {
        rootCache->AddProperty(UIA_ClassNamePropertyId);
    }

    IUIAutomationElement* root = nullptr;
    auto probeRootTreeOpen = [&](IUIAutomationElement** outRoot) -> bool {
        IUIAutomationElement* candidate = nullptr;
        HRESULT hr = rootCache
                         ? automation->ElementFromHandleBuildCache(hwnd, rootCache, &candidate)
                         : automation->ElementFromHandle(hwnd, &candidate);
        if (FAILED(hr) || !candidate) return false;
        BSTR cls = nullptr;
        bool open = false;
        HRESULT clsHr = rootCache ? candidate->get_CachedClassName(&cls) : candidate->get_CurrentClassName(&cls);
        if (SUCCEEDED(clsHr) && cls) {
            open = wcsncmp(cls, L"mmui::", 6) == 0;
            SysFreeString(cls);
        }
        if (open && outRoot) {
            if (*outRoot) (*outRoot)->Release();
            *outRoot = candidate;
            return true;
        }
        candidate->Release();
        return open;
    };

    // 2. 若控件树未打开，按微信 4.x 无障碍门控安全开启（停止/退出自动恢复 0）
    if (!probeRootTreeOpen(&root)) {
        if (!AccessibilityGate::instance().ensureOpen(pid, [&]() { return probeRootTreeOpen(&root); })) {
            if (root) root->Release();
            if (rootCache) rootCache->Release();
            return snap;
        }
    }
    if (rootCache) {
        rootCache->Release();
        rootCache = nullptr;
    }

    if (!root && (FAILED(automation->ElementFromHandle(hwnd, &root)) || !root)) {
        return snap;
    }

    VARIANT vList{};
    vList.vt = VT_I4;
    vList.lVal = UIA_ListControlTypeId;
    VARIANT vItem{};
    vItem.vt = VT_I4;
    vItem.lVal = UIA_ListItemControlTypeId;
    IUIAutomationCondition* listCond = nullptr;
    IUIAutomationCondition* itemCond = nullptr;
    IUIAutomationCondition* trueCond = nullptr;
    IUIAutomationCacheRequest* listCache = nullptr;
    IUIAutomationCacheRequest* cache = nullptr;
    IUIAutomationCacheRequest* childCache = nullptr;

    if (SUCCEEDED(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, vList, &listCond)) &&
        SUCCEEDED(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, vItem, &itemCond)) &&
        SUCCEEDED(automation->CreateTrueCondition(&trueCond)) &&
        SUCCEEDED(automation->CreateCacheRequest(&listCache)) &&
        SUCCEEDED(automation->CreateCacheRequest(&cache)) &&
        SUCCEEDED(automation->CreateCacheRequest(&childCache)) &&
        listCond && itemCond && trueCond && listCache && cache && childCache) {
        listCache->AddProperty(UIA_AutomationIdPropertyId);
        listCache->AddProperty(UIA_ClassNamePropertyId);
        listCache->AddProperty(UIA_NamePropertyId);

        cache->AddProperty(UIA_NamePropertyId);
        cache->AddProperty(UIA_AutomationIdPropertyId);
        cache->AddProperty(UIA_ClassNamePropertyId);
        cache->AddProperty(UIA_HelpTextPropertyId);
        cache->AddProperty(UIA_ItemStatusPropertyId);
        cache->AddProperty(UIA_SelectionItemIsSelectedPropertyId);

        childCache->AddProperty(UIA_ControlTypePropertyId);
        childCache->AddProperty(UIA_NamePropertyId);
        childCache->AddProperty(UIA_AutomationIdPropertyId);
        childCache->AddProperty(UIA_ClassNamePropertyId);

        IUIAutomationElementArray* lists = nullptr;
        if (SUCCEEDED(root->FindAllBuildCache(TreeScope_Descendants, listCond, listCache, &lists)) && lists) {
            int listCount = 0;
            lists->get_Length(&listCount);
            const int maxLists = std::min(listCount, 12);
            for (int li = 0; li < maxLists && !snap.available; ++li) {
                IUIAutomationElement* listEl = nullptr;
                if (FAILED(lists->GetElement(li, &listEl)) || !listEl) continue;

                BSTR bAid = nullptr, bCls = nullptr, bName = nullptr;
                listEl->get_CachedAutomationId(&bAid);
                listEl->get_CachedClassName(&bCls);
                listEl->get_CachedName(&bName);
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
                        snap.available = true;
                        int itemCount = 0;
                        items->get_Length(&itemCount);
                        const int scanMax = std::min(itemCount, 30);
                        snap.sessions.reserve(static_cast<size_t>(scanMax));
                        for (int ii = 0; ii < scanMax; ++ii) {
                            IUIAutomationElement* itEl = nullptr;
                            if (FAILED(items->GetElement(ii, &itEl)) || !itEl) continue;

                            BSTR iName = nullptr, iAid = nullptr, iCls = nullptr, iHelp = nullptr, iStatus = nullptr;
                            itEl->get_CachedName(&iName);
                            itEl->get_CachedAutomationId(&iAid);
                            itEl->get_CachedClassName(&iCls);
                            itEl->get_CachedHelpText(&iHelp);
                            itEl->get_CachedItemStatus(&iStatus);
                            VARIANT vSel{};
                            VariantInit(&vSel);
                            bool isSelected = false;
                            if (SUCCEEDED(itEl->GetCachedPropertyValue(UIA_SelectionItemIsSelectedPropertyId, &vSel))) {
                                if (vSel.vt == VT_BOOL && vSel.boolVal == VARIANT_TRUE) {
                                    isSelected = true;
                                }
                                VariantClear(&vSel);
                            }
                            std::wstring sName = iName ? iName : L"";
                            std::wstring sAid = iAid ? iAid : L"";
                            std::wstring sCls = iCls ? iCls : L"";
                            std::wstring sHelp = iHelp ? iHelp : L"";
                            std::wstring sStatus = iStatus ? iStatus : L"";
                            if (iName) SysFreeString(iName);
                            if (iAid) SysFreeString(iAid);
                            if (iCls) SysFreeString(iCls);
                            if (iHelp) SysFreeString(iHelp);
                            if (iStatus) SysFreeString(iStatus);

                            if (sCls != L"mmui::ChatSessionCell" && !sAid.starts_with(L"session_item_")) {
                                itEl->Release();
                                continue;
                            }

                            // 按 UIA 子控件角色采集结构化元数据与正文，隔离聊天正文与状态标签
                            std::vector<WeChatUiaChildElement> childElements;
                            IUIAutomationElementArray* childArr = nullptr;
                            if (SUCCEEDED(itEl->FindAllBuildCache(TreeScope_Children, trueCond, childCache, &childArr)) &&
                                childArr) {
                                int childCount = 0;
                                childArr->get_Length(&childCount);
                                const int maxChildren = std::min(childCount, 16);
                                childElements.reserve(static_cast<size_t>(maxChildren));
                                for (int ci = 0; ci < maxChildren; ++ci) {
                                    IUIAutomationElement* cEl = nullptr;
                                    if (FAILED(childArr->GetElement(ci, &cEl)) || !cEl) continue;
                                    CONTROLTYPEID cType = 0;
                                    cEl->get_CachedControlType(&cType);
                                    BSTR cName = nullptr, cAid = nullptr, cCls = nullptr;
                                    cEl->get_CachedName(&cName);
                                    cEl->get_CachedAutomationId(&cAid);
                                    cEl->get_CachedClassName(&cCls);
                                    WeChatUiaChildElement child;
                                    child.controlType = static_cast<int>(cType);
                                    child.name = cName ? cName : L"";
                                    child.automationId = cAid ? cAid : L"";
                                    child.className = cCls ? cCls : L"";
                                    if (cName) SysFreeString(cName);
                                    if (cAid) SysFreeString(cAid);
                                    if (cCls) SysFreeString(cCls);
                                    cEl->Release();
                                    if (!child.name.empty()) {
                                        childElements.push_back(std::move(child));
                                    }
                                }
                                childArr->Release();
                            }
                            itEl->Release();

                            auto rowInput = buildWeChatSessionRowInputFromUia(
                                sName, sAid, sHelp, sStatus, isSelected, childElements);
                            if (!rowInput) continue;
                            auto parsed = parseWeChat4SessionRowStructured(*rowInput);
                            if (!parsed) continue;
                            parsed->isSelected = isSelected;
                            snap.sessions.push_back(SessionDigest::fromParsed(*parsed));
                        }
                        items->Release();
                    }
                }
                listEl->Release();
            }
            lists->Release();
        }
    }

    if (childCache) childCache->Release();
    if (cache) cache->Release();
    if (listCache) listCache->Release();
    if (trueCond) trueCond->Release();
    if (itemCond) itemCond->Release();
    if (listCond) listCond->Release();
    root->Release();
    return snap;
}

// 采样微信 4.x 会话列表，返回最新一条非免打扰（或被 @我）且非公众号/折叠聊天的有效未读消息
inline bool probeWeChat4SessionList(IUIAutomation* automation, HWND hwnd,
                                    std::wstring& outSender, std::wstring& outBody,
                                    std::wstring* outSessionKey = nullptr) {
    auto snap = captureWeChat4SessionSnapshot(automation, hwnd);
    if (!snap.available) {
        return false;
    }
    for (const auto& s : snap.sessions) {
        if (!s.eligible) {
            continue;
        }
        outSender = s.title;
        outBody = s.mention ? (L"[有人@我] " + s.body) : s.body;
        if (outSessionKey) {
            *outSessionKey = s.key;
        }
        return true;
    }
    return false;
}

// 动态查询注册表 HKCR\weixin\shell\open\command（不引入额外静态链接依赖）
inline std::wstring readRegisteredWeixinProtocolCommand() {
    using RegGetValueWFn = LONG(WINAPI*)(HKEY, LPCWSTR, LPCWSTR, DWORD, LPDWORD, PVOID, LPDWORD);
    HMODULE advapi = island::system_loader::loadSystemLibraryW(L"advapi32.dll");
    if (!advapi) {
        return {};
    }
    auto regGetValue = reinterpret_cast<RegGetValueWFn>(GetProcAddress(advapi, "RegGetValueW"));
    std::wstring result;
    if (regGetValue) {
        wchar_t buf[1024]{};
        DWORD bytes = sizeof(buf);
        constexpr DWORD kRrfRtRegSz = 0x00000002u;
        constexpr DWORD kRrfRtRegExpandSz = 0x00000004u;
        LONG st = regGetValue(
            HKEY_CLASSES_ROOT,
            L"weixin\\shell\\open\\command",
            nullptr,
            kRrfRtRegSz | kRrfRtRegExpandSz,
            nullptr,
            buf,
            &bytes);
        if (st == ERROR_SUCCESS && buf[0] != L'\0') {
            result = buf;
        }
    }
    FreeLibrary(advapi);
    return result;
}

// 获取 Windows 系统盘盘符（默认 'c'），用于受保护 Program Files 目录白名单校验
inline wchar_t detectProtectedSystemDrive() {
    wchar_t winDir[MAX_PATH]{};
    if (GetSystemWindowsDirectoryW(winDir, static_cast<UINT>(std::size(winDir))) >= 2 &&
        winDir[1] == L':') {
        return winDir[0];
    }
    return L'c';
}

// 动态加载 version.dll 读取已锁定可执行文件的 PE VS_VERSION_INFO（用于阻止 QQ/WeMeet 等非微信腾讯程序改名绕过）
inline bool readExecutableVersionInfo(const std::wstring& canonicalExePath, WeChatExecutableVersionInfo& outInfo) {
    outInfo = {};
    if (canonicalExePath.empty()) {
        return false;
    }
    using GetFileVersionInfoSizeWFn = DWORD(WINAPI*)(LPCWSTR, LPDWORD);
    using GetFileVersionInfoWFn = BOOL(WINAPI*)(LPCWSTR, DWORD, DWORD, LPVOID);
    using VerQueryValueWFn = BOOL(WINAPI*)(LPCVOID, LPCWSTR, LPVOID*, PUINT);

    HMODULE verMod = island::system_loader::loadSystemLibraryW(L"version.dll");
    if (!verMod) {
        return false;
    }
    auto getSize = reinterpret_cast<GetFileVersionInfoSizeWFn>(GetProcAddress(verMod, "GetFileVersionInfoSizeW"));
    auto getInfo = reinterpret_cast<GetFileVersionInfoWFn>(GetProcAddress(verMod, "GetFileVersionInfoW"));
    auto queryVal = reinterpret_cast<VerQueryValueWFn>(GetProcAddress(verMod, "VerQueryValueW"));

    bool ok = false;
    if (getSize && getInfo && queryVal) {
        DWORD handle = 0;
        const DWORD sz = getSize(canonicalExePath.c_str(), &handle);
        if (sz > 0 && sz <= 4u * 1024u * 1024u) {
            std::vector<BYTE> buf(sz);
            if (getInfo(canonicalExePath.c_str(), 0, sz, buf.data())) {
                struct LangAndCodePage {
                    WORD language;
                    WORD codePage;
                };
                LPVOID transPtr = nullptr;
                UINT transLen = 0;
                std::vector<std::wstring> prefixes;
                if (queryVal(buf.data(), L"\\VarFileInfo\\Translation", &transPtr, &transLen) &&
                    transPtr && transLen >= sizeof(LangAndCodePage)) {
                    const auto* pairs = static_cast<const LangAndCodePage*>(transPtr);
                    const size_t count = std::min<size_t>(transLen / sizeof(LangAndCodePage), 8);
                    for (size_t i = 0; i < count; ++i) {
                        wchar_t pfx[48]{};
                        std::swprintf(pfx, std::size(pfx), L"\\StringFileInfo\\%04x%04x\\",
                                      pairs[i].language, pairs[i].codePage);
                        prefixes.emplace_back(pfx);
                    }
                }
                // 常见中英文兜底代码页
                prefixes.emplace_back(L"\\StringFileInfo\\080404b0\\");
                prefixes.emplace_back(L"\\StringFileInfo\\040904b0\\");

                auto queryField = [&](const wchar_t* field) -> std::wstring {
                    for (const auto& pfx : prefixes) {
                        const std::wstring sub = pfx + field;
                        LPVOID valPtr = nullptr;
                        UINT valLen = 0;
                        if (queryVal(buf.data(), sub.c_str(), &valPtr, &valLen) && valPtr && valLen > 0) {
                            const auto* wstr = static_cast<const wchar_t*>(valPtr);
                            size_t len = wcsnlen(wstr, valLen);
                            if (len > 0) {
                                return std::wstring(wstr, len);
                            }
                        }
                    }
                    return {};
                };

                outInfo.originalFilename = queryField(L"OriginalFilename");
                outInfo.productName = queryField(L"ProductName");
                outInfo.companyName = queryField(L"CompanyName");
                outInfo.internalName = queryField(L"InternalName");
                outInfo.fileDescription = queryField(L"FileDescription");
                // 真实官方 Weixin.exe 的 PE OriginalFilename 为空，而 ProductName=Weixin、CompanyName=Tencent
                ok = !outInfo.productName.empty() && !outInfo.companyName.empty();
            }
        }
    }
    FreeLibrary(verMod);
    return ok;
}

// 校验已以只读非写非删共享模式打开的文件句柄：
// 1) 通过 GetFinalPathNameByHandleW 规范化真实最终路径，校验本地固定磁盘（DRIVE_FIXED）及可信微信安装目录；
// 2) 通过 WinVerifyTrust(hFile) 校验完整 PE 镜像 Authenticode 信任链；
// 3) 校验叶子证书 Code Signing EKU（1.3.6.1.5.5.7.3.3）、SHA-256 指纹（接入生产受控 pin 名单）与腾讯官方签发主体；
// 4) 校验受签名保护的 PE VersionInfo（兼容官方 Weixin.exe 空 OriginalFilename，核验 ProductName / CompanyName），拒绝 QQ/WeMeet 等非微信程序。
inline bool verifyOpenWeChatExecutableHandle(HANDLE hFile,
                                             std::wstring& outCanonicalPath,
                                             const WeChatCertPinPolicy* pinPolicyOverride = nullptr,
                                             std::wstring* outLeafSha256 = nullptr) {
    outCanonicalPath.clear();
    if (outLeafSha256) {
        outLeafSha256->clear();
    }
    if (hFile == nullptr || hFile == INVALID_HANDLE_VALUE) {
        return false;
    }

    wchar_t finalBuf[MAX_PATH * 4]{};
    const DWORD finalLen = GetFinalPathNameByHandleW(
        hFile,
        finalBuf,
        static_cast<DWORD>(std::size(finalBuf)),
        FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (finalLen == 0 || finalLen >= std::size(finalBuf)) {
        return false;
    }
    std::wstring canonical(finalBuf, finalLen);
    if (canonical.starts_with(L"\\\\?\\UNC\\") || canonical.starts_with(L"\\\\.\\")) {
        return false;
    }
    if (canonical.starts_with(L"\\\\?\\")) {
        canonical.erase(0, 4);
    }
    const wchar_t protectedDrive = detectProtectedSystemDrive();
    if (!isTrustedWeChatInstallPath(canonical, protectedDrive)) {
        return false;
    }
    // 仅允许本地固定磁盘（拒绝可移动 U 盘或网络映射盘）
    if (canonical.size() >= 3 && canonical[1] == L':') {
        const wchar_t driveRoot[4] = {canonical[0], L':', L'\\', L'\0'};
        if (GetDriveTypeW(driveRoot) != DRIVE_FIXED) {
            return false;
        }
    }

    // 校验可执行文件与所在目录树的受保护性：
    // 1) 拒绝文件本体及任意祖先目录存在重解析点（符号链接/联接点）；
    // 2) 校验目标目录与文件句柄的属主必须为 SYSTEM/Administrators/TrustedInstaller，
    //    且显式 DACL 拒绝普通用户写入/修改（防可写自定义目录与 DLL 侧载）。
    auto verifyProtectedDirectoryAndFile = [&](HANDLE targetHandle, const std::wstring& canonicalPath) -> bool {
        const size_t lastSlash = canonicalPath.find_last_of(L'\\');
        if (lastSlash == std::wstring::npos || lastSlash <= 2) {
            return false;
        }
        const std::wstring exeDir = canonicalPath.substr(0, lastSlash);

        // 逐级检查目标文件及所有祖先目录无重解析点
        const DWORD fileAttrs = GetFileAttributesW(canonicalPath.c_str());
        if (fileAttrs == INVALID_FILE_ATTRIBUTES || (fileAttrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            return false;
        }
        std::wstring walk = exeDir;
        while (walk.size() > 3) {
            const DWORD dirAttrs = GetFileAttributesW(walk.c_str());
            if (dirAttrs == INVALID_FILE_ATTRIBUTES || (dirAttrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                return false;
            }
            const size_t sep = walk.find_last_of(L'\\');
            if (sep == std::wstring::npos || sep <= 2) {
                break;
            }
            walk.resize(sep);
        }

        using GetNamedSecurityInfoWFn = DWORD(WINAPI*)(
            LPCWSTR, SE_OBJECT_TYPE, SECURITY_INFORMATION, PSID*, PSID*, PACL*, PACL*, PSECURITY_DESCRIPTOR*);
        using GetSecurityInfoFn = DWORD(WINAPI*)(
            HANDLE, SE_OBJECT_TYPE, SECURITY_INFORMATION, PSID*, PSID*, PACL*, PACL*, PSECURITY_DESCRIPTOR*);
        using CreateWellKnownSidFn = BOOL(WINAPI*)(WELL_KNOWN_SID_TYPE, PSID, PSID, DWORD*);
        using ConvertStringSidToSidWFn = BOOL(WINAPI*)(LPCWSTR, PSID*);
        using EqualSidFn = BOOL(WINAPI*)(PSID, PSID);
        using GetAclInformationFn = BOOL(WINAPI*)(PACL, LPVOID, DWORD, ACL_INFORMATION_CLASS);
        using GetAceFn = BOOL(WINAPI*)(PACL, DWORD, LPVOID*);

        HMODULE advapi = island::system_loader::loadSystemLibraryW(L"advapi32.dll");
        if (!advapi) {
            return false;
        }
        auto getNamedSecInfo =
            reinterpret_cast<GetNamedSecurityInfoWFn>(GetProcAddress(advapi, "GetNamedSecurityInfoW"));
        auto getSecInfo = reinterpret_cast<GetSecurityInfoFn>(GetProcAddress(advapi, "GetSecurityInfo"));
        auto createWellKnownSid =
            reinterpret_cast<CreateWellKnownSidFn>(GetProcAddress(advapi, "CreateWellKnownSid"));
        auto convertStringSid =
            reinterpret_cast<ConvertStringSidToSidWFn>(GetProcAddress(advapi, "ConvertStringSidToSidW"));
        auto equalSid = reinterpret_cast<EqualSidFn>(GetProcAddress(advapi, "EqualSid"));
        auto getAclInfo = reinterpret_cast<GetAclInformationFn>(GetProcAddress(advapi, "GetAclInformation"));
        auto getAce = reinterpret_cast<GetAceFn>(GetProcAddress(advapi, "GetAce"));

        bool protectedOk = false;
        if (getNamedSecInfo && getSecInfo && createWellKnownSid && equalSid && getAclInfo && getAce) {
            BYTE systemSidBuf[SECURITY_MAX_SID_SIZE]{};
            DWORD systemSidSize = sizeof(systemSidBuf);
            BYTE adminSidBuf[SECURITY_MAX_SID_SIZE]{};
            DWORD adminSidSize = sizeof(adminSidBuf);
            const bool hasSys =
                createWellKnownSid(WinLocalSystemSid, nullptr, systemSidBuf, &systemSidSize) != FALSE;
            const bool hasAdmin =
                createWellKnownSid(WinBuiltinAdministratorsSid, nullptr, adminSidBuf, &adminSidSize) != FALSE;
            PSID trustedInstallerSid = nullptr;
            if (convertStringSid) {
                convertStringSid(L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464",
                                 &trustedInstallerSid);
            }

            auto isPrivilegedSid = [&](PSID sid) -> bool {
                if (!sid) return false;
                if (hasSys && equalSid(sid, systemSidBuf)) return true;
                if (hasAdmin && equalSid(sid, adminSidBuf)) return true;
                if (trustedInstallerSid && equalSid(sid, trustedInstallerSid)) return true;
                return false;
            };

            auto checkDescriptor = [&](PSID pOwner, PACL pDacl) -> bool {
                WeChatDirectorySecuritySnapshot sec;
                sec.hasReparsePoint = false;
                sec.ownerIsPrivileged = (pOwner != nullptr && isPrivilegedSid(pOwner));
                sec.hasDacl = (pDacl != nullptr);
                if (pDacl != nullptr) {
                    ACL_SIZE_INFORMATION aclInfo{};
                    if (!getAclInfo(pDacl, &aclInfo, sizeof(aclInfo), AclSizeInformation)) {
                        return false;
                    }
                    constexpr DWORD kWriteMask =
                        FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES |
                        FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY | FILE_DELETE_CHILD | DELETE |
                        WRITE_DAC | WRITE_OWNER | GENERIC_WRITE | GENERIC_ALL;
                    for (DWORD ai = 0; ai < aclInfo.AceCount; ++ai) {
                        LPVOID acePtr = nullptr;
                        if (!getAce(pDacl, ai, &acePtr) || !acePtr) {
                            return false;
                        }
                        auto* hdr = static_cast<PACE_HEADER>(acePtr);
                        if ((hdr->AceFlags & INHERIT_ONLY_ACE) != 0) {
                            continue;
                        }
                        if (hdr->AceType == ACCESS_ALLOWED_ACE_TYPE) {
                            auto* allowed = static_cast<PACCESS_ALLOWED_ACE>(acePtr);
                            if ((allowed->Mask & kWriteMask) != 0) {
                                PSID aceSid = reinterpret_cast<PSID>(&allowed->SidStart);
                                if (!isPrivilegedSid(aceSid)) {
                                    sec.nonPrivilegedCanWrite = true;
                                    break;
                                }
                            }
                        }
                    }
                }
                return isProtectedInstallDirectorySecurity(sec);
            };

            PSID dirOwner = nullptr;
            PACL dirDacl = nullptr;
            PSECURITY_DESCRIPTOR dirSd = nullptr;
            const DWORD dirErr = getNamedSecInfo(
                exeDir.c_str(),
                SE_FILE_OBJECT,
                OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                &dirOwner,
                nullptr,
                &dirDacl,
                nullptr,
                &dirSd);
            const bool dirOk = (dirErr == ERROR_SUCCESS) && checkDescriptor(dirOwner, dirDacl);
            if (dirSd) {
                LocalFree(dirSd);
            }

            bool fileOk = false;
            if (dirOk) {
                PSID fileOwner = nullptr;
                PACL fileDacl = nullptr;
                PSECURITY_DESCRIPTOR fileSd = nullptr;
                const DWORD fileErr = getSecInfo(
                    targetHandle,
                    SE_FILE_OBJECT,
                    OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                    &fileOwner,
                    nullptr,
                    &fileDacl,
                    nullptr,
                    &fileSd);
                fileOk = (fileErr == ERROR_SUCCESS) && checkDescriptor(fileOwner, fileDacl);
                if (fileSd) {
                    LocalFree(fileSd);
                }
            }

            if (trustedInstallerSid) {
                LocalFree(trustedInstallerSid);
            }
            protectedOk = dirOk && fileOk;
        }
        FreeLibrary(advapi);
        return protectedOk;
    };

    if (!verifyProtectedDirectoryAndFile(hFile, canonical)) {
        return false;
    }

    using WinVerifyTrustFn = LONG(WINAPI*)(HWND, GUID*, LPVOID);
    using ProvDataFromStateDataFn = CRYPT_PROVIDER_DATA*(WINAPI*)(HANDLE);
    using GetProvSignerFromChainFn = CRYPT_PROVIDER_SGNR*(WINAPI*)(CRYPT_PROVIDER_DATA*, DWORD, BOOL, DWORD);
    using GetProvCertFromChainFn = CRYPT_PROVIDER_CERT*(WINAPI*)(CRYPT_PROVIDER_SGNR*, DWORD);
    using CertGetNameStringWFn = DWORD(WINAPI*)(PCCERT_CONTEXT, DWORD, DWORD, void*, LPWSTR, DWORD);
    using CertGetEnhancedKeyUsageFn = BOOL(WINAPI*)(PCCERT_CONTEXT, DWORD, PCERT_ENHKEY_USAGE, DWORD*);
    using CertGetCertPropFn = BOOL(WINAPI*)(PCCERT_CONTEXT, DWORD, void*, DWORD*);

    HMODULE wintrust = island::system_loader::loadSystemLibraryW(L"wintrust.dll");
    if (!wintrust) {
        return false;
    }
    HMODULE crypt32 = island::system_loader::loadSystemLibraryW(L"crypt32.dll");
    auto verifyTrust = reinterpret_cast<WinVerifyTrustFn>(GetProcAddress(wintrust, "WinVerifyTrust"));
    auto provDataFromState =
        reinterpret_cast<ProvDataFromStateDataFn>(GetProcAddress(wintrust, "WTHelperProvDataFromStateData"));
    auto getProvSigner =
        reinterpret_cast<GetProvSignerFromChainFn>(GetProcAddress(wintrust, "WTHelperGetProvSignerFromChain"));
    auto getProvCert =
        reinterpret_cast<GetProvCertFromChainFn>(GetProcAddress(wintrust, "WTHelperGetProvCertFromChain"));
    auto certGetNameString =
        crypt32 ? reinterpret_cast<CertGetNameStringWFn>(GetProcAddress(crypt32, "CertGetNameStringW")) : nullptr;
    auto certGetEku =
        crypt32 ? reinterpret_cast<CertGetEnhancedKeyUsageFn>(GetProcAddress(crypt32, "CertGetEnhancedKeyUsage"))
                : nullptr;
    auto certGetProp =
        crypt32 ? reinterpret_cast<CertGetCertPropFn>(GetProcAddress(crypt32, "CertGetCertificateContextProperty"))
                : nullptr;

    bool trusted = false;
    if (verifyTrust && provDataFromState && getProvSigner && getProvCert &&
        certGetNameString && certGetEku && certGetProp) {
        WINTRUST_FILE_INFO fileInfo{};
        fileInfo.cbStruct = sizeof(fileInfo);
        fileInfo.pcwszFilePath = canonical.c_str();
        fileInfo.hFile = hFile;

        WINTRUST_DATA trustData{};
        trustData.cbStruct = sizeof(trustData);
        trustData.dwUIChoice = WTD_UI_NONE;
        trustData.fdwRevocationChecks = WTD_REVOKE_NONE;
        trustData.dwUnionChoice = WTD_CHOICE_FILE;
        trustData.pFile = &fileInfo;
        trustData.dwStateAction = WTD_STATEACTION_VERIFY;
        trustData.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;

        GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
        const LONG status = verifyTrust(nullptr, &action, &trustData);
        if (status == ERROR_SUCCESS && trustData.hWVTStateData != nullptr) {
            if (auto* provData = provDataFromState(trustData.hWVTStateData)) {
                if (auto* signer = getProvSigner(provData, 0, FALSE, 0);
                    signer && signer->dwError == 0 && signer->csCertChain >= 2) {
                    if (auto* provCert = getProvCert(signer, 0);
                        provCert && provCert->pCert && provCert->dwError == 0) {
                        WeChatSignerPolicyInput policy;
                        wchar_t subjectBuf[256]{};
                        wchar_t orgBuf[256]{};
                        certGetNameString(
                            provCert->pCert,
                            CERT_NAME_SIMPLE_DISPLAY_TYPE,
                            0,
                            nullptr,
                            subjectBuf,
                            static_cast<DWORD>(std::size(subjectBuf)));
                        certGetNameString(
                            provCert->pCert,
                            CERT_NAME_ATTR_TYPE,
                            0,
                            const_cast<void*>(static_cast<const void*>(szOID_ORGANIZATION_NAME)),
                            orgBuf,
                            static_cast<DWORD>(std::size(orgBuf)));
                        policy.subjectName = subjectBuf;
                        policy.organizationName = orgBuf;

                        // 验证证书增强密钥用法（必须明确包含 Code Signing EKU 1.3.6.1.5.5.7.3.3）
                        DWORD ekuBytes = 0;
                        if (certGetEku(provCert->pCert, 0, nullptr, &ekuBytes) && ekuBytes >= sizeof(CERT_ENHKEY_USAGE)) {
                            std::vector<BYTE> ekuBuf(ekuBytes);
                            auto* eku = reinterpret_cast<PCERT_ENHKEY_USAGE>(ekuBuf.data());
                            if (certGetEku(provCert->pCert, 0, eku, &ekuBytes)) {
                                for (DWORD i = 0; i < eku->cUsageIdentifier; ++i) {
                                    if (eku->rgpszUsageIdentifier[i] &&
                                        std::strcmp(eku->rgpszUsageIdentifier[i], szOID_PKIX_KP_CODE_SIGNING) == 0) {
                                        policy.hasCodeSigningEku = true;
                                        break;
                                    }
                                }
                            }
                        }

                        // 提取已验证签名链所有证书（叶子 + 中间 CA + 根 CA）的 SHA-256 指纹，并要求链上每个节点均无错误
                        auto readCertSha256 = [&](PCCERT_CONTEXT certCtx) -> std::wstring {
                            BYTE hashBytes[32]{};
                            DWORD hashLen = static_cast<DWORD>(sizeof(hashBytes));
                            if (!certGetProp(certCtx, CERT_SHA256_HASH_PROP_ID, hashBytes, &hashLen) ||
                                hashLen != 32) {
                                return {};
                            }
                            static constexpr wchar_t kHex[] = L"0123456789ABCDEF";
                            std::wstring out;
                            out.reserve(64);
                            for (DWORD bi = 0; bi < hashLen; ++bi) {
                                out.push_back(kHex[(hashBytes[bi] >> 4) & 0x0F]);
                                out.push_back(kHex[hashBytes[bi] & 0x0F]);
                            }
                            return out;
                        };

                        bool chainHealthy = true;
                        for (DWORD ci = 0; ci < signer->csCertChain; ++ci) {
                            auto* chainNode = getProvCert(signer, ci);
                            if (!chainNode || !chainNode->pCert || chainNode->dwError != 0) {
                                chainHealthy = false;
                                break;
                            }
                            std::wstring certSha = readCertSha256(chainNode->pCert);
                            if (certSha.empty()) {
                                chainHealthy = false;
                                break;
                            }
                            if (ci == 0) {
                                policy.sha256Thumbprint = certSha;
                            }
                            policy.chainSha256Thumbprints.push_back(std::move(certSha));
                        }

                        const WeChatCertPinPolicy activePinPolicy =
                            pinPolicyOverride ? *pinPolicyOverride : getProductionWeChatCertPinPolicy();
                        if (chainHealthy && readExecutableVersionInfo(canonical, policy.versionInfo)) {
                            trusted = isTrustedWeChatSignerPolicy(policy, activePinPolicy);
                            if (trusted && outLeafSha256) {
                                *outLeafSha256 = policy.sha256Thumbprint;
                            }
                        }
                    }
                }
            }
        }

        trustData.dwStateAction = WTD_STATEACTION_CLOSE;
        verifyTrust(nullptr, &action, &trustData);
    }
    if (crypt32) {
        FreeLibrary(crypt32);
    }
    FreeLibrary(wintrust);
    if (trusted) {
        outCanonicalPath = std::move(canonical);
    }
    return trusted;
}

// 以只读共享（拒绝写/删）打开目标可执行文件并执行完整规范化路径 + Authenticode + EKU + 受控 pin + 产品信息校验
inline bool verifyAuthenticodeSignature(const std::wstring& exePath,
                                        const WeChatCertPinPolicy* pinPolicyOverride = nullptr,
                                        std::wstring* outLeafSha256 = nullptr) {
    if (exePath.empty()) {
        return false;
    }
    HANDLE hFile = CreateFileW(
        exePath.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return false;
    }
    std::wstring canonical;
    const bool trusted = verifyOpenWeChatExecutableHandle(hFile, canonical, pinPolicyOverride, outLeafSha256);
    CloseHandle(hFile);
    return trusted;
}

// 消除校验与启动间 TOCTOU：
// 单次读取 HKCR\weixin\shell\open\command -> 以 FILE_SHARE_READ（拒绝写/删）打开并锁定目标 exe 句柄 ->
// 对该句柄完成最终路径规范化 + 可信安装目录 + WinVerifyTrust(hFile) + EKU + 受控证书 pin + 产品信息校验 ->
// 在句柄保持锁定期间直接 CreateProcessW 拉起已验 canonicalPath 并传入 "weixin://"，不再二次调用 ShellExecuteW。
inline bool invokeWeixinProtocolSafely(const WeChatCertPinPolicy* pinPolicyOverride = nullptr) {
    const std::wstring rawCmd = readRegisteredWeixinProtocolCommand();
    const wchar_t protectedDrive = detectProtectedSystemDrive();
    const auto validation = validateWeixinProtocolCommand(rawCmd, protectedDrive);
    if (!validation.valid) {
        return false;
    }

    HANDLE hFile = CreateFileW(
        validation.executablePath.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return false;
    }

    bool ok = false;
    std::wstring canonicalPath;
    if (verifyOpenWeChatExecutableHandle(hFile, canonicalPath, pinPolicyOverride)) {
        std::wstring cmdLine = buildDirectWeixinProtocolCommandLine(canonicalPath, protectedDrive);
        if (!cmdLine.empty()) {
            std::wstring workDir;
            const size_t slash = canonicalPath.find_last_of(L'\\');
            if (slash != std::wstring::npos && slash > 0) {
                workDir = canonicalPath.substr(0, slash);
            }
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            PROCESS_INFORMATION pi{};
            if (CreateProcessW(
                    canonicalPath.c_str(),
                    cmdLine.data(),
                    nullptr,
                    nullptr,
                    FALSE,
                    CREATE_DEFAULT_ERROR_MODE,
                    nullptr,
                    workDir.empty() ? nullptr : workDir.c_str(),
                    &si,
                    &pi)) {
                CloseHandle(pi.hThread);
                CloseHandle(pi.hProcess);
                ok = true;
            }
        }
    }
    CloseHandle(hFile);
    return ok;
}

// 安全唤起微信主窗口：可见窗口直接恢复/置前，隐藏窗口单次解析、锁定并校验目标 exe 后直接拉起；
// 若已持有运行中微信窗口句柄，额外提取并固定该已验微信进程的叶子证书 SHA-256 指纹，确保拉起目标与运行中微信同证书。
inline bool activateWeChatWindowSafely(HWND hwnd) {
    WeChatWindowState state;
    if (hwnd && IsWindow(hwnd)) {
        state.hasWindow = true;
        state.isVisible = IsWindowVisible(hwnd) != FALSE;
        state.isMinimized = IsIconic(hwnd) != FALSE;
        state.isHung = IsHungAppWindow(hwnd) != FALSE;
    }
    if (state.hasWindow && state.isHung) {
        return false;
    }
    if (state.hasWindow && state.isVisible) {
        if (state.isMinimized) {
            ShowWindow(hwnd, SW_RESTORE);
        }
        SetForegroundWindow(hwnd);
        return true;
    }
    if (state.hasWindow) {
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid != 0) {
            HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (hProc) {
                wchar_t procPath[MAX_PATH * 4]{};
                DWORD procPathLen = static_cast<DWORD>(std::size(procPath));
                const BOOL gotPath = QueryFullProcessImageNameW(hProc, 0, procPath, &procPathLen);
                CloseHandle(hProc);
                if (gotPath && procPathLen > 0) {
                    std::wstring runningThumb;
                    if (verifyAuthenticodeSignature(std::wstring(procPath, procPathLen), nullptr, &runningThumb) &&
                        isValidSha256Hex(runningThumb)) {
                        WeChatCertPinPolicy boundPin;
                        boundPin.pinnedSha256Thumbprints.push_back(std::move(runningThumb));
                        boundPin.requirePin = true;
                        boundPin.matchLeafOnly = true;
                        return invokeWeixinProtocolSafely(&boundPin);
                    }
                }
            }
        }
    }
    return invokeWeixinProtocolSafely();
}

// 通过 UIA session_item_* 安全跳转到指定微信会话：
// 先执行 ScrollIntoView 将目标行滚动到可见区域，再检查 UIA_SelectionItemIsSelectedPropertyId，
// 若目标会话行已处于选中状态则避免重复点击/切换导致会话异常。
inline bool jumpToWeChat4Session(IUIAutomation* automation, HWND hwnd, std::wstring_view targetKeyOrTitle) {
    if (!automation || !hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd) || IsHungAppWindow(hwnd)) {
        return false;
    }
    const std::wstring needle = trimWs(targetKeyOrTitle);
    if (needle.empty()) {
        return false;
    }
    const std::wstring needleLow = toLowerAsciiAndWide(needle);

    IUIAutomationElement* root = nullptr;
    if (FAILED(automation->ElementFromHandle(hwnd, &root)) || !root) {
        return false;
    }

    VARIANT vList{};
    vList.vt = VT_I4;
    vList.lVal = UIA_ListControlTypeId;
    VARIANT vItem{};
    vItem.vt = VT_I4;
    vItem.lVal = UIA_ListItemControlTypeId;
    IUIAutomationCondition* listCond = nullptr;
    IUIAutomationCondition* itemCond = nullptr;
    IUIAutomationCacheRequest* cache = nullptr;

    bool jumped = false;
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
            for (int li = 0; li < maxLists && !jumped; ++li) {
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

                const bool skipList = (aid == L"chat_message_list" || cls == L"mmui::RecyclerListView");
                const bool isSession = (aid == L"session_list" || lname == L"会话" || cls == L"mmui::XTableView");
                if (!skipList && isSession) {
                    IUIAutomationElementArray* items = nullptr;
                    if (SUCCEEDED(listEl->FindAllBuildCache(TreeScope_Children, itemCond, cache, &items)) && items) {
                        int itemCount = 0;
                        items->get_Length(&itemCount);
                        const int scanMax = std::min(itemCount, 60);
                        for (int ii = 0; ii < scanMax && !jumped; ++ii) {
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

                            if (sCls != L"mmui::ChatSessionCell" && !sAid.starts_with(L"session_item_")) {
                                itEl->Release();
                                continue;
                            }

                            const std::wstring rowKey = extractWeChatSessionKey(sAid, L"");
                            const auto parsed = parseWeChat4SessionRow(sName, sAid);
                            const std::wstring rowTitle = parsed ? parsed->title : L"";

                            const bool matched =
                                (!rowKey.empty() && toLowerAsciiAndWide(rowKey) == needleLow) ||
                                (!sAid.empty() && toLowerAsciiAndWide(sAid) == needleLow) ||
                                (!rowTitle.empty() && toLowerAsciiAndWide(rowTitle) == needleLow);
                            if (!matched) {
                                itEl->Release();
                                continue;
                            }

                            SessionRowState rowState;
                            rowState.found = true;

                            VARIANT vSel{};
                            VariantInit(&vSel);
                            if (SUCCEEDED(itEl->GetCachedPropertyValue(UIA_SelectionItemIsSelectedPropertyId, &vSel))) {
                                if (vSel.vt == VT_BOOL && vSel.boolVal == VARIANT_TRUE) {
                                    rowState.isSelected = true;
                                }
                                VariantClear(&vSel);
                            }

                            IUIAutomationScrollItemPattern* scrollPat = nullptr;
                            IUIAutomationSelectionItemPattern* selPat = nullptr;
                            IUIAutomationInvokePattern* invPat = nullptr;
                            if (SUCCEEDED(itEl->GetCurrentPatternAs(UIA_ScrollItemPatternId, IID_PPV_ARGS(&scrollPat))) && scrollPat) {
                                rowState.supportsScrollItem = true;
                            }
                            if (SUCCEEDED(itEl->GetCurrentPatternAs(UIA_SelectionItemPatternId, IID_PPV_ARGS(&selPat))) && selPat) {
                                rowState.supportsSelectionItem = true;
                            }
                            if (SUCCEEDED(itEl->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&invPat))) && invPat) {
                                rowState.supportsInvoke = true;
                            }

                            // 无论是否已选中，先滚动到可见区域
                            if (scrollPat) {
                                scrollPat->ScrollIntoView();
                            }

                            const auto action = planSessionRowJump(rowState);
                            if (action == SessionJumpAction::ScrollOnlyAlreadySelected) {
                                jumped = true;
                            } else if (action == SessionJumpAction::ScrollAndSelect && selPat) {
                                jumped = SUCCEEDED(selPat->Select());
                            } else if (action == SessionJumpAction::ScrollAndInvoke && invPat) {
                                jumped = SUCCEEDED(invPat->Invoke());
                            }

                            if (invPat) invPat->Release();
                            if (selPat) selPat->Release();
                            if (scrollPat) scrollPat->Release();
                            itEl->Release();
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
    return jumped;
}

} // namespace island::im::wechat4

#endif // _WIN32
