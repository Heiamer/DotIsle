#include "netease_window.h"
#include "handles.h"
#include "media_fallback.h"
#include <objbase.h>
#include <ole2.h>
#include <uiautomation.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

namespace island {
namespace {

using Microsoft::WRL::ComPtr;

bool isOwnedBy(HWND hwnd, DWORD pid) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    DWORD owner = 0;
    GetWindowThreadProcessId(hwnd, &owner);
    return owner == pid;
}

bool hasClass(HWND hwnd, const wchar_t* expected) {
    if (!hwnd) return false;
    wchar_t cls[128]{};
    return GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) > 0 && std::wcscmp(cls, expected) == 0;
}

HWND findChildByClass(HWND parent, DWORD pid, const wchar_t* cls) {
    struct Ctx {
        DWORD pid;
        const wchar_t* cls;
        HWND found = nullptr;
    } ctx{pid, cls, nullptr};
    EnumChildWindows(
        parent,
        [](HWND child, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            if (isOwnedBy(child, c->pid) && hasClass(child, c->cls)) {
                c->found = child;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

struct WindowTree {
    HWND root = nullptr;
    HWND host = nullptr;
    HWND widget = nullptr;
    HWND renderer = nullptr;
};

std::optional<WindowTree> findWindowTree(DWORD pid) {
    struct Ctx {
        DWORD pid;
        HWND root = nullptr;
    } ctx{pid, nullptr};
    EnumWindows(
        [](HWND hwnd, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            if (isOwnedBy(hwnd, c->pid) && hasClass(hwnd, L"OrpheusBrowserHost")) {
                c->root = hwnd;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    if (!ctx.root) return std::nullopt;
    HWND host = findChildByClass(ctx.root, pid, L"CefBrowserWindow");
    if (!host) return std::nullopt;
    HWND widget = findChildByClass(host, pid, L"Chrome_WidgetWin_0");
    if (!widget) return std::nullopt;
    HWND renderer = findChildByClass(widget, pid, L"Chrome_RenderWidgetHostHWND");
    return WindowTree{ctx.root, host, widget, renderer};
}

// ---------- 任务栏闪烁抑制器（对应 netease_attention.rs） ----------

struct AttentionState {
    std::atomic<intptr_t> root{0};
    std::atomic<DWORD> pid{0};
    std::atomic<ULONGLONG> untilMs{0};
    std::atomic<UINT> shellMsg{0};
    std::atomic<bool> stopRequested{false};
};

LRESULT CALLBACK attentionWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    if (msg == WM_NCDESTROY) {
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    auto* s = reinterpret_cast<AttentionState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (s) {
        const UINT shell = s->shellMsg.load(std::memory_order_acquire);
        if (shell != 0 && msg == shell && wp == 0x8006) { // HSHELL_FLASH
            HWND target = reinterpret_cast<HWND>(lp);
            DWORD owner = 0;
            GetWindowThreadProcessId(target, &owner);
            const intptr_t expRoot = s->root.load(std::memory_order_acquire);
            const DWORD expPid = s->pid.load(std::memory_order_acquire);
            const ULONGLONG until = s->untilMs.load(std::memory_order_acquire);
            if (expRoot != 0 && reinterpret_cast<intptr_t>(target) == expRoot && expPid != 0 && owner == expPid &&
                GetTickCount64() <= until) {
                FLASHWINFO fi{};
                fi.cbSize = sizeof(fi);
                fi.hwnd = target;
                fi.dwFlags = FLASHW_STOP;
                FlashWindowEx(&fi);
            }
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

class AttentionGuardThread {
public:
    static AttentionGuardThread& instance() {
        static AttentionGuardThread guard;
        return guard;
    }

    void arm(HWND root, DWORD pid, ULONGLONG durationMs = 600) {
        std::lock_guard lock(lifecycleMutex_);
        state_->root.store(reinterpret_cast<intptr_t>(root), std::memory_order_release);
        state_->pid.store(pid, std::memory_order_release);
        const ULONGLONG clampedDuration = std::max<ULONGLONG>(durationMs, 1ULL);
        state_->untilMs.store(GetTickCount64() + clampedDuration, std::memory_order_release);

        if (worker_.joinable()) {
            if (active_.load(std::memory_order_acquire)) {
                return;
            }
            worker_.join();
        }
        if (!stopEvent_) {
            stopEvent_.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
            if (!stopEvent_) return;
        } else {
            ResetEvent(stopEvent_.get());
        }
        state_->stopRequested.store(false, std::memory_order_release);
        active_.store(true, std::memory_order_release);
        worker_ = std::jthread([state = state_, stopEvent = stopEvent_.get(), active = &active_,
                                lifecycleMutex = &lifecycleMutex_](std::stop_token st) {
            HWND hwnd = nullptr;
            bool hooked = false;
            try {
                if (!st.stop_requested() && !state->stopRequested.load(std::memory_order_acquire)) {
                    WNDCLASSW wc{};
                    wc.lpfnWndProc = attentionWndProc;
                    wc.hInstance = GetModuleHandleW(nullptr);
                    wc.lpszClassName = L"DotIsle.NetEase.SeekAttention.v1";
                    if (RegisterClassW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
                        hwnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance,
                                               state.get());
                        if (hwnd) {
                            const UINT shell = RegisterWindowMessageW(L"SHELLHOOK");
                            hooked = (shell != 0 && RegisterShellHookWindow(hwnd));
                            if (hooked) {
                                state->shellMsg.store(shell, std::memory_order_release);
                            }
                        }
                    }
                }

                if (hooked && hwnd) {
                    while (!st.stop_requested() && !state->stopRequested.load(std::memory_order_acquire)) {
                        MSG msg{};
                        bool gotQuit = false;
                        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                            if (msg.message == WM_QUIT) {
                                gotQuit = true;
                                break;
                            }
                            TranslateMessage(&msg);
                            DispatchMessageW(&msg);
                        }
                        if (gotQuit) break;

                        const ULONGLONG now = GetTickCount64();
                        const ULONGLONG until = state->untilMs.load(std::memory_order_acquire);
                        if (now >= until) {
                            std::lock_guard exitLock(*lifecycleMutex);
                            if (st.stop_requested() || state->stopRequested.load(std::memory_order_acquire) ||
                                GetTickCount64() >= state->untilMs.load(std::memory_order_acquire)) {
                                active->store(false, std::memory_order_release);
                                break;
                            }
                            continue;
                        }
                        const DWORD waitMs = static_cast<DWORD>(std::min<ULONGLONG>(until - now, 60000ULL));
                        HANDLE handles[1] = {stopEvent};
                        const DWORD waitRes =
                            MsgWaitForMultipleObjectsEx(1, handles, waitMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
                        if (waitRes == WAIT_OBJECT_0 || waitRes == WAIT_FAILED) {
                            break;
                        }
                    }
                }
            } catch (...) {}

            if (hooked && hwnd) {
                DeregisterShellHookWindow(hwnd);
            }
            if (hwnd) {
                DestroyWindow(hwnd);
            }
            if (active->load(std::memory_order_acquire)) {
                std::lock_guard exitLock(*lifecycleMutex);
                active->store(false, std::memory_order_release);
            }
        });
    }

    void shutdown() {
        std::jthread workerToJoin;
        {
            std::lock_guard lock(lifecycleMutex_);
            state_->stopRequested.store(true, std::memory_order_release);
            if (stopEvent_) {
                SetEvent(stopEvent_.get());
            }
            workerToJoin = std::move(worker_);
            active_.store(false, std::memory_order_release);
        }
        if (workerToJoin.joinable()) {
            workerToJoin.request_stop();
            workerToJoin.join();
        }
    }

    [[nodiscard]] bool isRunning() const noexcept { return active_.load(std::memory_order_acquire); }

private:
    AttentionGuardThread() : state_(std::make_shared<AttentionState>()) {}

    ~AttentionGuardThread() { shutdown(); }

    AttentionGuardThread(const AttentionGuardThread&) = delete;
    AttentionGuardThread& operator=(const AttentionGuardThread&) = delete;

    std::mutex lifecycleMutex_;
    std::shared_ptr<AttentionState> state_;
    UniqueHandle stopEvent_;
    std::atomic<bool> active_{false};
    std::jthread worker_;
};

void armAttentionGuard(HWND root, DWORD pid) {
    AttentionGuardThread::instance().arm(root, pid, 600);
}

struct ComInitGuard {
    bool initialized = false;

    explicit ComInitGuard(DWORD coInit = COINIT_MULTITHREADED) noexcept {
        const HRESULT hr = CoInitializeEx(nullptr, coInit);
        initialized = SUCCEEDED(hr);
    }
    ~ComInitGuard() noexcept {
        if (initialized) CoUninitialize();
    }
    ComInitGuard(const ComInitGuard&) = delete;
    ComInitGuard& operator=(const ComInitGuard&) = delete;
};

// ---------- RAII 焦点与尺寸保护 ----------

struct NoActivateGuard {
    HWND hwnd = nullptr;
    DWORD pid = 0;
    bool added = false;

    NoActivateGuard(DWORD p, HWND w) : hwnd(w), pid(p) {
        if (!isOwnedBy(hwnd, pid)) return;
        LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if ((ex & WS_EX_NOACTIVATE) == 0) {
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_NOACTIVATE);
            added = true;
        }
    }
    ~NoActivateGuard() {
        if (added && isOwnedBy(hwnd, pid)) {
            LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~static_cast<LONG_PTR>(WS_EX_NOACTIVATE));
        }
    }
    NoActivateGuard(const NoActivateGuard&) = delete;
    NoActivateGuard& operator=(const NoActivateGuard&) = delete;
};

struct HostResizeGuard {
    HWND host = nullptr;
    DWORD pid = 0;
    int origW = 0;
    int origH = 0;
    bool active = false;

    HostResizeGuard(DWORD p, HWND h, int w, int ht) : host(h), pid(p), origW(w), origH(ht), active(true) {}
    ~HostResizeGuard() {
        if (active && isOwnedBy(host, pid)) {
            SetWindowPos(host, nullptr, 0, 0, origW, origH,
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
            const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(900);
            while (std::chrono::steady_clock::now() < until) {
                RECT r{};
                if (!isOwnedBy(host, pid) || !GetClientRect(host, &r) || (r.right == origW && r.bottom == origH)) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
        }
    }
    HostResizeGuard(const HostResizeGuard&) = delete;
    HostResizeGuard& operator=(const HostResizeGuard&) = delete;
};

struct DpiGuard {
    DPI_AWARENESS_CONTEXT prev = nullptr;
    DpiGuard() { prev = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2); }
    ~DpiGuard() {
        if (prev) SetThreadDpiAwarenessContext(prev);
    }
};

bool validSize(int w, int h, UINT dpi) {
    const double scale = std::max<double>(dpi, 96u) / 96.0;
    return w >= static_cast<int>(600.0 * scale) && h >= static_cast<int>(320.0 * scale) && w <= 16384 && h <= 16384;
}

// ---------- UI Automation 查找进度条轨道（对应 accessibility.rs） ----------

struct TrackRect {
    double left = 0.0;
    double right = 0.0;
    double y = 0.0;
};

std::optional<TrackRect> resolveSliderFromHandle(IUIAutomation* uia, HWND searchHwnd, HWND renderer, UINT dpi) {
    ComPtr<IUIAutomationElement> rootEl;
    if (FAILED(uia->ElementFromHandle(searchHwnd, &rootEl)) || !rootEl) return std::nullopt;

    VARIANT varId{};
    varId.vt = VT_BSTR;
    varId.bstrVal = SysAllocString(L"btn_pc_minibar_play");
    ComPtr<IUIAutomationCondition> cond;
    HRESULT hr = uia->CreatePropertyCondition(UIA_AutomationIdPropertyId, varId, &cond);
    VariantClear(&varId);
    if (FAILED(hr) || !cond) return std::nullopt;

    ComPtr<IUIAutomationElementArray> found;
    if (FAILED(rootEl->FindAll(TreeScope_Descendants, cond.Get(), &found)) || !found) return std::nullopt;
    int len = 0;
    if (FAILED(found->get_Length(&len)) || len != 1) return std::nullopt;
    ComPtr<IUIAutomationElement> current;
    if (FAILED(found->GetElement(0, &current)) || !current) return std::nullopt;

    RECT play{};
    if (FAILED(current->get_CurrentBoundingRectangle(&play)) || play.right <= play.left || play.bottom <= play.top)
        return std::nullopt;

    ComPtr<IUIAutomationElement> rendererEl;
    if (FAILED(uia->ElementFromHandle(renderer, &rendererEl)) || !rendererEl) return std::nullopt;
    RECT client{};
    if (FAILED(rendererEl->get_CurrentBoundingRectangle(&client)) || client.right <= client.left ||
        client.bottom <= client.top)
        return std::nullopt;

    ComPtr<IUIAutomationTreeWalker> walker;
    if (FAILED(uia->get_RawViewWalker(&walker)) || !walker) return std::nullopt;

    const double scale = std::max<double>(dpi, 96u) / 96.0;
    const LONG center = (play.left + play.right) / 2;
    auto isRow = [&](const RECT& r) -> bool {
        const LONG w = r.right - r.left;
        const LONG h = r.bottom - r.top;
        return static_cast<double>(w) >= 160.0 * scale && h > 0 && static_cast<double>(h) <= 24.0 * scale &&
               r.left <= center && r.right >= center && r.left >= client.left - 2 && r.right <= client.right + 2 &&
               r.top >= client.bottom - static_cast<LONG>(180.0 * scale) && r.bottom <= client.bottom + 2;
    };

    std::vector<RECT> rows;
    for (int depth = 0; depth < 6 && current; ++depth) {
        ComPtr<IUIAutomationElement> parent;
        if (FAILED(walker->GetParentElement(current.Get(), &parent)) || !parent) break;

        BSTR roleBstr = nullptr;
        std::wstring role;
        if (SUCCEEDED(parent->get_CurrentAriaRole(&roleBstr)) && roleBstr) {
            role.assign(roleBstr);
            SysFreeString(roleBstr);
        }

        ComPtr<IUIAutomationElement> child;
        if (SUCCEEDED(walker->GetFirstChildElement(parent.Get(), &child))) {
            int count = 0;
            while (child && count++ < 32) {
                RECT rect{};
                if (SUCCEEDED(child->get_CurrentBoundingRectangle(&rect)) && isRow(rect)) {
                    RECT actual = rect;
                    std::vector<RECT> groups;
                    ComPtr<IUIAutomationElement> inner;
                    if (SUCCEEDED(walker->GetFirstChildElement(child.Get(), &inner))) {
                        int innerCount = 0;
                        while (inner && innerCount++ < 16) {
                            RECT r{};
                            CONTROLTYPEID ct = 0;
                            if (SUCCEEDED(inner->get_CurrentBoundingRectangle(&r)) &&
                                SUCCEEDED(inner->get_CurrentControlType(&ct)) && ct == UIA_GroupControlTypeId &&
                                isRow(r)) {
                                groups.push_back(r);
                            }
                            ComPtr<IUIAutomationElement> nextInner;
                            if (FAILED(walker->GetNextSiblingElement(inner.Get(), &nextInner))) break;
                            inner = std::move(nextInner);
                        }
                    }
                    if (groups.size() == 1) actual = groups[0];
                    bool dup = false;
                    for (const auto& ex : rows) {
                        if (ex.left == actual.left && ex.right == actual.right && ex.top == actual.top &&
                            ex.bottom == actual.bottom) {
                            dup = true;
                            break;
                        }
                    }
                    if (!dup) rows.push_back(actual);
                }
                ComPtr<IUIAutomationElement> nextChild;
                if (FAILED(walker->GetNextSiblingElement(child.Get(), &nextChild))) break;
                child = std::move(nextChild);
            }
        }
        current = std::move(parent);
        if (role == L"contentinfo") break;
        RECT curRect{};
        if (SUCCEEDED(current->get_CurrentBoundingRectangle(&curRect)) &&
            curRect.bottom - curRect.top > static_cast<LONG>(220.0 * scale)) {
            break;
        }
    }

    if (rows.size() != 1) return std::nullopt;
    const RECT r = rows[0];
    return TrackRect{static_cast<double>(r.left - client.left), static_cast<double>(r.right - client.left),
                     (static_cast<double>(r.top - client.top) + static_cast<double>(r.bottom - client.top)) * 0.5};
}

std::optional<TrackRect> findSliderViaUia(HWND root, HWND renderer, int /*width*/, int /*height*/, UINT dpi) {
    ComInitGuard comGuard;
    ComPtr<IUIAutomation> uia;
    HRESULT hr = CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia));
    if (FAILED(hr)) hr = CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia));
    if (FAILED(hr) || !uia) return std::nullopt;

    ComPtr<IUIAutomation2> uia2;
    if (SUCCEEDED(uia.As(&uia2)) && uia2) {
        uia2->put_ConnectionTimeout(500);
        uia2->put_TransactionTimeout(500);
    }

    if (auto tr = resolveSliderFromHandle(uia.Get(), renderer, renderer, dpi)) return tr;
    return resolveSliderFromHandle(uia.Get(), root, renderer, dpi);
}

class SeekGate {
public:
    SeekGate() {
        std::unique_lock lock(mutex());
        cv().wait(lock, [] { return !busy(); });
        busy() = true;
    }
    ~SeekGate() {
        {
            std::lock_guard lock(mutex());
            busy() = false;
        }
        cv().notify_one();
    }
    SeekGate(const SeekGate&) = delete;
    SeekGate& operator=(const SeekGate&) = delete;

private:
    static std::mutex& mutex() {
        static std::mutex m;
        return m;
    }
    static std::condition_variable& cv() {
        static std::condition_variable c;
        return c;
    }
    static bool& busy() {
        static bool b = false;
        return b;
    }
};

} // namespace

std::optional<std::pair<std::wstring, std::wstring>> NeteaseWindow::metadata(const NeteaseTarget& target) {
    auto tree = findWindowTree(target.pid);
    if (!tree) return std::nullopt;
    wchar_t buf[512]{};
    int n = GetWindowTextW(tree->root, buf, ARRAYSIZE(buf));
    if (n <= 0) return std::nullopt;
    auto parsed = parseDesktopWindowTitle(L"cloudmusic.exe", std::wstring_view(buf, static_cast<size_t>(n)));
    if (!parsed || parsed->title.empty()) return std::nullopt;
    return std::make_pair(std::move(parsed->title), std::move(parsed->artist));
}

bool NeteaseWindow::seek(const NeteaseTarget& target, double seconds, double duration, std::string* errorOut) {
    if (!std::isfinite(seconds) || !std::isfinite(duration) || duration <= 0.0) return false;
    const double fraction = std::clamp(seconds / duration, 0.0, 1.0);
    SeekGate serialGate;
    DpiGuard dpiGuard;

    auto tree = findWindowTree(target.pid);
    if (!tree) {
        if (errorOut) *errorOut = "Netease window tree not found";
        return false;
    }

    NoActivateGuard rootFocus(target.pid, tree->root);
    NoActivateGuard widgetFocus(target.pid, tree->widget);

    RECT origHost{};
    if (!GetClientRect(tree->host, &origHost)) return false;

    std::optional<HostResizeGuard> resizeGuard;
    HWND renderer = tree->renderer;
    if (origHost.right == 0 || origHost.bottom == 0) {
        WINDOWPLACEMENT wp{};
        wp.length = sizeof(wp);
        if (!GetWindowPlacement(tree->root, &wp)) return false;
        int w = wp.rcNormalPosition.right - wp.rcNormalPosition.left;
        int h = wp.rcNormalPosition.bottom - wp.rcNormalPosition.top;
        UINT dpi = std::max<UINT>(GetDpiForWindow(tree->root), 96u);
        if (!validSize(w, h, dpi)) {
            if (errorOut) *errorOut = "invalid saved Netease window size";
            return false;
        }
        resizeGuard.emplace(target.pid, tree->host, origHost.right, origHost.bottom);
        SetWindowPos(tree->host, nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(900);
        while (std::chrono::steady_clock::now() < until) {
            auto nextTree = findWindowTree(target.pid);
            if (!nextTree || nextTree->root != tree->root) return false;
            if (nextTree->renderer) {
                RECT rr{};
                if (GetClientRect(nextTree->renderer, &rr) && rr.right > w / 2 && rr.bottom > h / 2) {
                    renderer = nextTree->renderer;
                    std::this_thread::sleep_for(std::chrono::milliseconds(60));
                    break;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
    }

    if (!renderer || !isOwnedBy(renderer, target.pid) || !hasClass(renderer, L"Chrome_RenderWidgetHostHWND")) {
        if (errorOut) *errorOut = "Netease renderer not ready";
        return false;
    }

    RECT rect{};
    if (!GetClientRect(renderer, &rect)) return false;
    const UINT dpi = std::max<UINT>(GetDpiForWindow(tree->root), 96u);
    if (!validSize(rect.right, rect.bottom, dpi)) {
        if (errorOut) *errorOut = "renderer size invalid";
        return false;
    }

    // 主动向 Chromium renderer 发送 WM_GETOBJECT 唤醒无障碍树，并最多等待 1000ms 直到 UIA 暴露进度条行
    DWORD_PTR uiaWakeRes = 0;
    SendMessageTimeoutW(renderer, WM_GETOBJECT, 0, static_cast<LPARAM>(OBJID_CLIENT), SMTO_ABORTIFHUNG, 200,
                        &uiaWakeRes);

    std::optional<TrackRect> track;
    const auto uiaUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
    while (std::chrono::steady_clock::now() < uiaUntil) {
        track = findSliderViaUia(tree->root, renderer, rect.right, rect.bottom, dpi);
        if (track) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (!track) {
        if (errorOut) *errorOut = "UIA slider not found";
        return false;
    }

    const double scale = static_cast<double>(dpi) / 96.0;
    const double left = std::clamp(track->left, 0.0, static_cast<double>(rect.right - 2));
    const double right = std::clamp(track->right, left + 2.0, static_cast<double>(rect.right - 1));
    const int y = std::clamp<int>(static_cast<int>(std::lround(track->y)), 1, static_cast<int>(rect.bottom - 2));
    const int x = std::clamp<int>(static_cast<int>(std::lround(left + fraction * (right - left))), 1,
                                  static_cast<int>(rect.right - 2));

    // 避开进度条圆角边缘：在条内缩进 16 DIP 处按下并拖至目标 x
    const int safeLeft = static_cast<int>(std::ceil(left + 16.0 * scale));
    const int safeRight = static_cast<int>(std::floor(right - 16.0 * scale));
    const int startX = (safeLeft <= safeRight) ? std::clamp(x, safeLeft, safeRight) : x;

    NoActivateGuard postResizeFocus(target.pid, tree->widget);
    armAttentionGuard(tree->root, target.pid);

    const LPARAM startLp = MAKELPARAM(startX, y);
    const LPARAM endLp = MAKELPARAM(x, y);
    if (!PostMessageW(renderer, WM_MOUSEMOVE, 0, startLp)) return false;
    if (!PostMessageW(renderer, WM_LBUTTONDOWN, MK_LBUTTON, startLp)) return false;
    if (startX != x) {
        if (!PostMessageW(renderer, WM_MOUSEMOVE, MK_LBUTTON, endLp)) return false;
    }
    if (!PostMessageW(renderer, WM_LBUTTONUP, 0, endLp)) return false;

    // 等待 CEF 在 NOACTIVATE 下消费完整点击手势
    std::this_thread::sleep_for(std::chrono::milliseconds(180));
    return true;
}

bool NeteaseWindow::invokeControl(const NeteaseTarget& target, std::wstring_view action) {
    const wchar_t* automationId = nullptr;
    const wchar_t* fallbackName = nullptr;
    if (action == L"play") {
        automationId = L"btn_pc_minibar_play";
        fallbackName = L"播放";
    } else if (action == L"previous") {
        automationId = L"btn_pc_minibar_prev";
        fallbackName = L"上一首";
    } else if (action == L"next") {
        automationId = L"btn_pc_minibar_next";
        fallbackName = L"下一首";
    } else {
        return false;
    }

    auto tree = findWindowTree(target.pid);
    if (!tree) return false;

    ComInitGuard comGuard;
    ComPtr<IUIAutomation> uia;
    HRESULT hr = CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia));
    if (FAILED(hr)) hr = CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia));
    if (FAILED(hr) || !uia) return false;

    ComPtr<IUIAutomation2> uia2;
    if (SUCCEEDED(uia.As(&uia2)) && uia2) {
        uia2->put_ConnectionTimeout(350);
        uia2->put_TransactionTimeout(350);
    }

    auto tryInvokeOn = [&](HWND hwnd) -> bool {
        if (!hwnd) return false;
        ComPtr<IUIAutomationElement> rootEl;
        if (FAILED(uia->ElementFromHandle(hwnd, &rootEl)) || !rootEl) return false;

        auto findAndInvoke = [&](PROPERTYID propId, const wchar_t* val) -> bool {
            VARIANT v{};
            v.vt = VT_BSTR;
            v.bstrVal = SysAllocString(val);
            ComPtr<IUIAutomationCondition> cond;
            HRESULT chr = uia->CreatePropertyCondition(propId, v, &cond);
            VariantClear(&v);
            if (FAILED(chr) || !cond) return false;
            ComPtr<IUIAutomationElement> el;
            if (FAILED(rootEl->FindFirst(TreeScope_Descendants, cond.Get(), &el)) || !el) return false;
            ComPtr<IUIAutomationInvokePattern> invoke;
            if (SUCCEEDED(el->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&invoke))) && invoke) {
                return SUCCEEDED(invoke->Invoke());
            }
            return false;
        };

        if (findAndInvoke(UIA_AutomationIdPropertyId, automationId)) return true;
        if (fallbackName && findAndInvoke(UIA_NamePropertyId, fallbackName)) return true;
        if (action == L"play" && findAndInvoke(UIA_NamePropertyId, L"暂停")) return true;
        return false;
    };

    if (tree->renderer && tryInvokeOn(tree->renderer)) return true;
    return tryInvokeOn(tree->root);
}

void NeteaseWindow::shutdownAttentionGuard() {
    AttentionGuardThread::instance().shutdown();
}

void NeteaseWindow::armAttentionGuardForTest(HWND root, DWORD pid, ULONGLONG durationMs) {
    AttentionGuardThread::instance().arm(root, pid, durationMs);
}

bool NeteaseWindow::isAttentionGuardRunningForTest() {
    return AttentionGuardThread::instance().isRunning();
}

} // namespace island
