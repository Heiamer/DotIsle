#pragma once

#include "accessibility_core.h"

#ifdef _WIN32
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <uiautomation.h>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace island::accessibility {

struct IslandUiaCallbacks {
    std::function<void(const SemanticNode&)> onInvoke;
    std::function<void(const std::wstring&)> onSetFocus;
};

class IslandUiaHost {
public:
    static constexpr UINT kDefaultAsyncDispatchMessage = WM_APP + 60;

    IslandUiaHost(HWND hwnd,
                  IslandUiaCallbacks callbacks,
                  UINT asyncDispatchMessage = kDefaultAsyncDispatchMessage);
    IslandUiaHost(HWND hwnd,
                  std::function<void(const SemanticNode&)> onInvoke,
                  UINT asyncDispatchMessage = kDefaultAsyncDispatchMessage)
        : IslandUiaHost(hwnd, IslandUiaCallbacks{std::move(onInvoke), {}}, asyncDispatchMessage) {}
    ~IslandUiaHost();

    IslandUiaHost(const IslandUiaHost&) = delete;
    IslandUiaHost& operator=(const IslandUiaHost&) = delete;

    // 同步当前语义树与焦点状态；若存在监听的 UIA 客户端则触发结构/焦点变更事件。
    void syncState(const IslandAccessibilitySnapshot& snapshot,
                   const std::wstring& focusedAutomationId,
                   bool emitEvents = true);

    // 直接同步预构建的通用表面语义树（供 7 类原生表面共享 UIA Provider 基础设施）。
    void syncTree(SemanticTree nextTree,
                  const std::wstring& focusedAutomationId,
                  bool emitEvents = true);

    // 主动触发 UIA LiveRegion 实时状态播报事件（通知、切歌、更新进度、底部提示等）。
    void announceLiveRegion(const std::wstring& message,
                            LiveSetting setting = LiveSetting::Polite);

    // 处理 WM_GETOBJECT；若为 UiaRootObjectId 则返回 UiaReturnRawElementProvider 结果。
    std::optional<LRESULT> handleGetObject(WPARAM wParam, LPARAM lParam);

    // 在窗口 UI 线程执行跨线程 UIA Invoke / SetFocus 投递过来的动作。
    void drainPendingActions();

    // 主动触发当前焦点节点的 UIA FocusChanged 事件。
    void notifyFocusChanged();

    // 窗口销毁前断开全部 UIA Provider 并释放宿主侧 COM 引用，防止悬垂指针与泄漏。
    void disconnect() noexcept;

    bool isDisconnected() const noexcept;

    // 仅供单元测试与诊断查询：获取 AddRef 后的根 Provider（调用方需 Release）。
    IRawElementProviderSimple* acquireRootProviderForTest();

private:
    friend class IslandUiaRootProvider;
    friend class IslandUiaNodeProvider;
    struct SharedState;
    std::shared_ptr<SharedState> state_;
};

}  // namespace island::accessibility
#endif
