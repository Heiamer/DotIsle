#include "ole_dnd.h"
#include "i18n.h"
#include "windows_path_security.h"
#include <shellapi.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <new>

namespace island::dnd {
namespace {
namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

constexpr UINT kWmCopyGlobalData = 0x0049u;

CLIPFORMAT preferredDropEffectFormat() noexcept {
    static const CLIPFORMAT fmt = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT));
    return fmt;
}

bool dataObjectHasFiles(IDataObject* dataObj) noexcept {
    if (!dataObj) return false;
    FORMATETC fmt{};
    fmt.cfFormat = CF_HDROP;
    fmt.dwAspect = DVASPECT_CONTENT;
    fmt.lindex = -1;
    fmt.tymed = TYMED_HGLOBAL;
    return SUCCEEDED(dataObj->QueryGetData(&fmt));
}

std::vector<std::wstring> extractFilesFromDataObject(IDataObject* dataObj) {
    std::vector<std::wstring> paths;
    if (!dataObj) return paths;
    FORMATETC fmt{};
    fmt.cfFormat = CF_HDROP;
    fmt.dwAspect = DVASPECT_CONTENT;
    fmt.lindex = -1;
    fmt.tymed = TYMED_HGLOBAL;
    STGMEDIUM stg{};
    if (FAILED(dataObj->GetData(&fmt, &stg))) return paths;

    struct StgGuard {
        STGMEDIUM& medium;
        ~StgGuard() { ReleaseStgMedium(&medium); }
    } guard{stg};

    if (stg.tymed != TYMED_HGLOBAL || !stg.hGlobal) return paths;
    HDROP hdrop = static_cast<HDROP>(GlobalLock(stg.hGlobal));
    if (!hdrop) return paths;

    const UINT count = DragQueryFileW(hdrop, 0xFFFFFFFFu, nullptr, 0);
    paths.reserve(count);
    for (UINT i = 0; i < count; ++i) {
        const UINT len = DragQueryFileW(hdrop, i, nullptr, 0);
        if (len == 0) continue;
        std::wstring buf(len + 1, L'\0');
        const UINT copied = DragQueryFileW(hdrop, i, buf.data(), len + 1);
        if (copied > 0) {
            buf.resize(copied);
            paths.push_back(std::move(buf));
        }
    }
    GlobalUnlock(stg.hGlobal);
    return paths;
}

class FileDropTarget final : public IDropTarget {
public:
    explicit FileDropTarget(FileDropCallbacks callbacks) : callbacks_(std::move(callbacks)) {}

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDropTarget) {
            *ppv = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override { return refCount_.fetch_add(1, std::memory_order_relaxed) + 1; }

    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG remaining = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (remaining == 0) delete this;
        return remaining;
    }

    IFACEMETHODIMP DragEnter(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override {
        if (!pdwEffect) return E_INVALIDARG;
        try {
            accepting_ = dataObjectHasFiles(pDataObj);
            if (!accepting_) {
                *pdwEffect = DROPEFFECT_NONE;
                return S_OK;
            }
            DWORD allowed = *pdwEffect;
            if (callbacks_.onDragEnter) {
                *pdwEffect = callbacks_.onDragEnter(pt, grfKeyState, allowed);
            } else {
                *pdwEffect = shelf::resolveDropEffect(shelf::TransferMode::Copy, grfKeyState, allowed);
            }
            return S_OK;
        } catch (...) {
            accepting_ = false;
            *pdwEffect = DROPEFFECT_NONE;
            return E_UNEXPECTED;
        }
    }

    IFACEMETHODIMP DragOver(DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override {
        if (!pdwEffect) return E_INVALIDARG;
        try {
            if (!accepting_) {
                *pdwEffect = DROPEFFECT_NONE;
                return S_OK;
            }
            DWORD allowed = *pdwEffect;
            if (callbacks_.onDragOver) {
                *pdwEffect = callbacks_.onDragOver(pt, grfKeyState, allowed);
            } else {
                *pdwEffect = shelf::resolveDropEffect(shelf::TransferMode::Copy, grfKeyState, allowed);
            }
            return S_OK;
        } catch (...) {
            *pdwEffect = DROPEFFECT_NONE;
            return E_UNEXPECTED;
        }
    }

    IFACEMETHODIMP DragLeave() override {
        try {
            const bool wasAccepting = accepting_;
            accepting_ = false;
            if (wasAccepting && callbacks_.onDragLeave) {
                callbacks_.onDragLeave();
            }
            return S_OK;
        } catch (...) {
            return E_UNEXPECTED;
        }
    }

    IFACEMETHODIMP Drop(IDataObject* pDataObj, DWORD grfKeyState, POINTL pt, DWORD* pdwEffect) override {
        UNREFERENCED_PARAMETER(pt);
        if (!pdwEffect) return E_INVALIDARG;
        try {
            const bool canAccept = accepting_ && dataObjectHasFiles(pDataObj);
            accepting_ = false;
            if (!canAccept) {
                *pdwEffect = DROPEFFECT_NONE;
                return S_OK;
            }
            DWORD allowed = *pdwEffect;
            DWORD effect = shelf::resolveDropEffect(shelf::TransferMode::Copy, grfKeyState, allowed);
            auto paths = extractFilesFromDataObject(pDataObj);
            if (paths.empty()) {
                *pdwEffect = DROPEFFECT_NONE;
                return S_OK;
            }
            *pdwEffect = effect;
            if (callbacks_.onDrop) {
                callbacks_.onDrop(std::move(paths), grfKeyState, effect);
            }
            return S_OK;
        } catch (...) {
            *pdwEffect = DROPEFFECT_NONE;
            return E_UNEXPECTED;
        }
    }

private:
    std::atomic<ULONG> refCount_{1};
    FileDropCallbacks callbacks_;
    bool accepting_ = false;
};

class FileDropSource final : public IDropSource {
public:
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDropSource) {
            *ppv = static_cast<IDropSource*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override { return refCount_.fetch_add(1, std::memory_order_relaxed) + 1; }

    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG remaining = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (remaining == 0) delete this;
        return remaining;
    }

    IFACEMETHODIMP QueryContinueDrag(BOOL fEscapePressed, DWORD grfKeyState) override {
        if (fEscapePressed) return DRAGDROP_S_CANCEL;
        if ((grfKeyState & (MK_LBUTTON | MK_RBUTTON)) == 0) return DRAGDROP_S_DROP;
        return S_OK;
    }

    IFACEMETHODIMP GiveFeedback(DWORD dwEffect) override {
        UNREFERENCED_PARAMETER(dwEffect);
        return DRAGDROP_S_USEDEFAULTCURSORS;
    }

private:
    std::atomic<ULONG> refCount_{1};
};

class FileDataObject final : public IDataObject {
public:
    FileDataObject(std::vector<std::wstring> paths, DWORD preferredEffect)
        : paths_(std::move(paths)), preferredEffect_(preferredEffect) {}

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDataObject) {
            *ppv = static_cast<IDataObject*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override { return refCount_.fetch_add(1, std::memory_order_relaxed) + 1; }

    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG remaining = refCount_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (remaining == 0) delete this;
        return remaining;
    }

    IFACEMETHODIMP GetData(FORMATETC* pformatetcIn, STGMEDIUM* pmedium) override {
        if (!pformatetcIn || !pmedium) return E_INVALIDARG;
        std::memset(pmedium, 0, sizeof(*pmedium));
        if (pformatetcIn->dwAspect != DVASPECT_CONTENT || (pformatetcIn->tymed & TYMED_HGLOBAL) == 0) {
            return DV_E_FORMATETC;
        }
        if (pformatetcIn->cfFormat == CF_HDROP) {
            HGLOBAL hmem = buildHDrop();
            if (!hmem) return E_OUTOFMEMORY;
            pmedium->tymed = TYMED_HGLOBAL;
            pmedium->hGlobal = hmem;
            pmedium->pUnkForRelease = nullptr;
            return S_OK;
        }
        if (pformatetcIn->cfFormat == preferredDropEffectFormat()) {
            HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
            if (!hmem) return E_OUTOFMEMORY;
            auto* dst = static_cast<DWORD*>(GlobalLock(hmem));
            if (!dst) {
                GlobalFree(hmem);
                return E_OUTOFMEMORY;
            }
            *dst = preferredEffect_;
            GlobalUnlock(hmem);
            pmedium->tymed = TYMED_HGLOBAL;
            pmedium->hGlobal = hmem;
            pmedium->pUnkForRelease = nullptr;
            return S_OK;
        }
        return DV_E_FORMATETC;
    }

    IFACEMETHODIMP GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }

    IFACEMETHODIMP QueryGetData(FORMATETC* pformatetc) override {
        if (!pformatetc) return E_INVALIDARG;
        if (pformatetc->dwAspect != DVASPECT_CONTENT || (pformatetc->tymed & TYMED_HGLOBAL) == 0) {
            return DV_E_FORMATETC;
        }
        if (pformatetc->cfFormat == CF_HDROP || pformatetc->cfFormat == preferredDropEffectFormat()) {
            return S_OK;
        }
        return DV_E_FORMATETC;
    }

    IFACEMETHODIMP GetCanonicalFormatEtc(FORMATETC*, FORMATETC* pformatetcOut) override {
        if (!pformatetcOut) return E_INVALIDARG;
        pformatetcOut->ptd = nullptr;
        return E_NOTIMPL;
    }

    IFACEMETHODIMP SetData(FORMATETC* pformatetc, STGMEDIUM* pmedium, BOOL fRelease) override {
        if (!pformatetc || !pmedium) return E_INVALIDARG;
        if (pformatetc->cfFormat == preferredDropEffectFormat() && pmedium->tymed == TYMED_HGLOBAL &&
            pmedium->hGlobal) {
            if (GlobalSize(pmedium->hGlobal) >= sizeof(DWORD)) {
                if (auto* val = static_cast<const DWORD*>(GlobalLock(pmedium->hGlobal))) {
                    preferredEffect_ = *val;
                    GlobalUnlock(pmedium->hGlobal);
                }
            }
            if (fRelease) ReleaseStgMedium(pmedium);
            return S_OK;
        }
        return E_NOTIMPL;
    }

    IFACEMETHODIMP EnumFormatEtc(DWORD dwDirection, IEnumFORMATETC** ppenumFormatEtc) override {
        if (!ppenumFormatEtc) return E_INVALIDARG;
        *ppenumFormatEtc = nullptr;
        if (dwDirection != DATADIR_GET) return E_NOTIMPL;
        FORMATETC formats[2]{};
        formats[0].cfFormat = CF_HDROP;
        formats[0].dwAspect = DVASPECT_CONTENT;
        formats[0].lindex = -1;
        formats[0].tymed = TYMED_HGLOBAL;
        formats[1].cfFormat = preferredDropEffectFormat();
        formats[1].dwAspect = DVASPECT_CONTENT;
        formats[1].lindex = -1;
        formats[1].tymed = TYMED_HGLOBAL;
        return SHCreateStdEnumFmtEtc(ARRAYSIZE(formats), formats, ppenumFormatEtc);
    }

    IFACEMETHODIMP DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    IFACEMETHODIMP DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    IFACEMETHODIMP EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }

private:
    HGLOBAL buildHDrop() const noexcept {
        size_t chars = 1; // trailing double-null terminator
        for (const auto& p : paths_) {
            chars += p.size() + 1;
        }
        const size_t bytes = sizeof(DROPFILES) + chars * sizeof(wchar_t);
        HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
        if (!hmem) return nullptr;
        auto* raw = static_cast<BYTE*>(GlobalLock(hmem));
        if (!raw) {
            GlobalFree(hmem);
            return nullptr;
        }
        auto* df = reinterpret_cast<DROPFILES*>(raw);
        df->pFiles = sizeof(DROPFILES);
        df->fWide = TRUE;
        auto* cursor = reinterpret_cast<wchar_t*>(raw + sizeof(DROPFILES));
        for (const auto& p : paths_) {
            std::memcpy(cursor, p.c_str(), (p.size() + 1) * sizeof(wchar_t));
            cursor += p.size() + 1;
        }
        *cursor = L'\0';
        GlobalUnlock(hmem);
        return hmem;
    }

    std::atomic<ULONG> refCount_{1};
    std::vector<std::wstring> paths_;
    DWORD preferredEffect_ = DROPEFFECT_COPY;
};

fs::path uniqueDestination(const fs::path& folder, const fs::path& sourceName) {
    fs::path candidate = folder / sourceName;
    std::error_code ec;
    if (!fs::exists(candidate, ec)) return candidate;
    const auto stem = sourceName.stem().wstring();
    const auto ext = sourceName.extension().wstring();
    for (int i = 1; i <= 999; ++i) {
        candidate = folder / (stem + L" (" + std::to_wstring(i) + L")" + ext);
        if (!fs::exists(candidate, ec)) return candidate;
    }
    return folder / sourceName;
}

} // namespace

HRESULT registerFileDropTarget(HWND hwnd, FileDropCallbacks callbacks) noexcept {
    if (!hwnd) return E_INVALIDARG;
    // Best-effort UIPI message filter allowances for drag-drop messages.
    // Note: Windows UIPI still blocks cross-integrity OLE RPC when an unelevated Explorer
    // drags onto an elevated process; callers should run at standard integrity when possible.
    ChangeWindowMessageFilterEx(hwnd, WM_DROPFILES, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(hwnd, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(hwnd, kWmCopyGlobalData, MSGFLT_ALLOW, nullptr);

    ComPtr<FileDropTarget> target;
    target.Attach(new (std::nothrow) FileDropTarget(std::move(callbacks)));
    if (!target) return E_OUTOFMEMORY;
    return RegisterDragDrop(hwnd, target.Get());
}

void revokeFileDropTarget(HWND hwnd) noexcept {
    if (!hwnd) return;
    RevokeDragDrop(hwnd);
}

bool startFileDragOut(const std::vector<std::wstring>& paths, shelf::TransferMode mode,
                      DWORD& performedEffect) noexcept {
    performedEffect = DROPEFFECT_NONE;
    if (paths.empty()) return false;
    try {
        DWORD keyState = 0;
        if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) keyState |= MK_CONTROL;
        if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) keyState |= MK_SHIFT;
        const DWORD allowed = DROPEFFECT_COPY | DROPEFFECT_MOVE;
        const DWORD preferred = shelf::resolveDropEffect(mode, keyState, allowed);

        ComPtr<FileDataObject> dataObj;
        dataObj.Attach(new (std::nothrow) FileDataObject(paths, preferred));
        ComPtr<FileDropSource> dropSource;
        dropSource.Attach(new (std::nothrow) FileDropSource());
        if (!dataObj || !dropSource) return false;

        HRESULT hr = DoDragDrop(dataObj.Get(), dropSource.Get(), allowed, &performedEffect);
        return hr == DRAGDROP_S_DROP && performedEffect != DROPEFFECT_NONE;
    } catch (...) {
        performedEffect = DROPEFFECT_NONE;
        return false;
    }
}

HRESULT createFileDataObjectForTest(const std::vector<std::wstring>& paths, DWORD preferredEffect,
                                    IDataObject** out) noexcept {
    if (!out) return E_POINTER;
    *out = nullptr;
    auto* obj = new (std::nothrow) FileDataObject(paths, preferredEffect);
    if (!obj) return E_OUTOFMEMORY;
    *out = obj;
    return S_OK;
}

bool openPathInShell(HWND owner, const std::wstring& path) noexcept {
    if (!shelf::isSafeShelfOpenPathSyntax(path)) return false;
    std::error_code ec;
    const fs::path target(path);
    if (!fs::exists(target, ec) || ec) return false;
    const fs::path canonical = fs::canonical(target, ec);
    if (ec) return false;
    const std::wstring resolved = island::path_security::normalizeCanonicalOutput(canonical.wstring());
    if (!shelf::isSafeShelfOpenPathSyntax(resolved)) return false;
    ec.clear();
    if (fs::is_directory(canonical, ec) && !ec) {
        auto res =
            reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open", resolved.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
        return res > 32;
    }
    ec.clear();
    if (!fs::is_regular_file(canonical, ec) || ec) return false;
    if (!isSafeShelfOpenPath(path) || !isSafeShelfOpenPath(resolved)) return false;
    auto res =
        reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open", resolved.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    return res > 32;
}

bool revealPathInExplorer(const std::wstring& path) noexcept {
    if (path.empty()) return false;
    std::error_code ec;
    if (!fs::exists(fs::path(path), ec) || ec) return false;
    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(path.c_str());
    if (!pidl) return false;
    HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
    ILFree(pidl);
    return SUCCEEDED(hr);
}

bool transferPathsToFolder(const std::vector<std::wstring>& paths, const std::wstring& targetFolder,
                           shelf::DropAction action, std::vector<std::wstring>& routedPaths,
                           std::wstring& errorOut) noexcept {
    routedPaths.clear();
    errorOut.clear();
    if (action == shelf::DropAction::Stage || targetFolder.empty()) {
        routedPaths = paths;
        return true;
    }
    try {
        fs::path destRoot(shelf::normalizePath(targetFolder));
        std::error_code ec;
        if (!fs::exists(destRoot, ec) || !fs::is_directory(destRoot, ec)) {
            errorOut = i18n::tr("island.shelf.err.targetUnavailable", L"目标目录不可用");
            routedPaths = paths;
            return false;
        }
        bool allOk = true;
        for (const auto& raw : paths) {
            fs::path src(shelf::normalizePath(raw));
            if (src.empty() || !fs::exists(src, ec)) {
                allOk = false;
                errorOut = i18n::tr("island.shelf.err.sourceMissing", L"部分源文件不存在");
                continue;
            }
            fs::path dst = uniqueDestination(destRoot, src.filename());
            if (action == shelf::DropAction::CopyToFolder) {
                fs::copy(src, dst, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
            } else {
                fs::rename(src, dst, ec);
                if (ec) {
                    // Cross-volume move fallback: copy then remove source.
                    std::error_code copyEc;
                    fs::copy(src, dst, fs::copy_options::recursive | fs::copy_options::overwrite_existing, copyEc);
                    if (!copyEc) {
                        std::error_code rmEc;
                        fs::remove_all(src, rmEc);
                        ec = rmEc;
                    } else {
                        ec = copyEc;
                    }
                }
            }
            if (ec) {
                allOk = false;
                errorOut = i18n::tr("island.shelf.err.transferPartialFailed", L"部分文件传输失败");
                routedPaths.push_back(src.wstring());
            } else {
                routedPaths.push_back(dst.wstring());
            }
        }
        return allOk;
    } catch (...) {
        errorOut = i18n::tr("island.shelf.err.transferException", L"文件传输异常");
        routedPaths = paths;
        return false;
    }
}

HICON IconCache::acquire(uint64_t key, const std::wstring& path, bool isDirectory) noexcept {
    std::scoped_lock lock(mutex_);
    if (auto it = icons_.find(key); it != icons_.end()) {
        return it->second;
    }
    SHFILEINFOW sfi{};
    DWORD attrs = isDirectory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    UINT flags = SHGFI_ICON | SHGFI_SMALLICON | SHGFI_USEFILEATTRIBUTES;
    if (SHGetFileInfoW(path.c_str(), attrs, &sfi, sizeof(sfi), flags) && sfi.hIcon) {
        if (icons_.size() >= 64) {
            auto victim = icons_.begin();
            if (victim->second) DestroyIcon(victim->second);
            icons_.erase(victim);
        }
        icons_.emplace(key, sfi.hIcon);
        return sfi.hIcon;
    }
    return nullptr;
}

void IconCache::clear() noexcept {
    std::scoped_lock lock(mutex_);
    for (auto& [key, icon] : icons_) {
        UNREFERENCED_PARAMETER(key);
        if (icon) DestroyIcon(icon);
    }
    icons_.clear();
}

} // namespace island::dnd
