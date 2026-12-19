#pragma once
#include "shelf.h"
#include <windows.h>
#include <ole2.h>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace island::dnd {

struct FileDropCallbacks {
    std::function<DWORD(POINTL pt, DWORD keyState, DWORD allowedEffects)> onDragEnter;
    std::function<DWORD(POINTL pt, DWORD keyState, DWORD allowedEffects)> onDragOver;
    std::function<void()> onDragLeave;
    std::function<void(std::vector<std::wstring> paths, DWORD keyState, DWORD effect)> onDrop;
};

// Registers a COM IDropTarget accepting CF_HDROP payloads on hwnd.
// Applies best-effort UIPI message filter allowances and never throws across COM boundaries.
HRESULT registerFileDropTarget(HWND hwnd, FileDropCallbacks callbacks) noexcept;

// Revokes the registered IDropTarget on hwnd. Must be called before DestroyWindow(hwnd)
// and before OleUninitialize() to guarantee zero COM leaks under Debug ASan.
void revokeFileDropTarget(HWND hwnd) noexcept;

// Starts an outbound OLE DoDragDrop session with CF_HDROP and CFSTR_PREFERREDDROPEFFECT.
// Honors Ctrl (force Copy) and Shift (force Move) overrides.
// Returns true if the drop completed (DRAGDROP_S_DROP).
bool startFileDragOut(const std::vector<std::wstring>& paths, shelf::TransferMode mode,
                      DWORD& performedEffect) noexcept;

// Opens a staged file or folder with the default Windows shell association.
bool openPathInShell(HWND owner, const std::wstring& path) noexcept;

// Reveals a staged file or folder in Windows Explorer (selected).
bool revealPathInExplorer(const std::wstring& path) noexcept;

// Copies or moves paths into targetFolder. Intended to run on a background worker thread.
// Populates routedPaths with resulting destination paths (or original paths on stage).
bool transferPathsToFolder(const std::vector<std::wstring>& paths, const std::wstring& targetFolder,
                           shelf::DropAction action, std::vector<std::wstring>& routedPaths,
                           std::wstring& errorOut) noexcept;

// Deterministic HICON cache keyed by shelf::computeIconCacheKey.
class IconCache {
public:
    IconCache() = default;
    ~IconCache() { clear(); }
    IconCache(const IconCache&) = delete;
    IconCache& operator=(const IconCache&) = delete;

    HICON acquire(uint64_t key, const std::wstring& path, bool isDirectory) noexcept;
    void clear() noexcept;

private:
    std::mutex mutex_;
    std::unordered_map<uint64_t, HICON> icons_;
};

} // namespace island::dnd
