#include "file_shelf.h"
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cwctype>
#include <set>

namespace island {

namespace {

bool isAsciiAlpha(wchar_t ch) {
    return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z');
}

Text toLowerAscii(View input) {
    Text out(input);
    for (auto& ch : out) {
        if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
    }
    return out;
}

Text trimWhitespace(View raw) {
    size_t start = 0;
    while (start < raw.size() && (raw[start] == L' ' || raw[start] == L'\t' || raw[start] == L'\r' || raw[start] == L'\n')) {
        ++start;
    }
    size_t end = raw.size();
    while (end > start && (raw[end - 1] == L' ' || raw[end - 1] == L'\t' || raw[end - 1] == L'\r' || raw[end - 1] == L'\n')) {
        --end;
    }
    return Text(raw.substr(start, end - start));
}

bool containsDangerousChars(View path) {
    for (wchar_t ch : path) {
        if (ch == L'\0' || ch < 0x20 || ch == 0x7f) return true;
        switch (ch) {
        case L'|':
        case L'<':
        case L'>':
        case L'&':
        case L';':
        case L'`':
        case L'$':
        case L'"':
        case L'\'':
        case L'*':
        case L'?':
            return true;
        default:
            break;
        }
    }
    return false;
}

struct DropFilesHeader {
    DWORD pFiles;
    POINT pt;
    BOOL fNC;
    BOOL fWide;
};
static_assert(sizeof(DropFilesHeader) == 20);

HGLOBAL buildHDropGlobal(const std::vector<Text>& paths) {
    size_t totalChars = 1; // Final terminating NUL
    for (const auto& p : paths) {
        totalChars += p.size() + 1;
    }
    const size_t totalBytes = sizeof(DropFilesHeader) + totalChars * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, totalBytes);
    if (!hMem) return nullptr;
    auto* df = static_cast<DropFilesHeader*>(GlobalLock(hMem));
    if (!df) {
        GlobalFree(hMem);
        return nullptr;
    }
    df->pFiles = sizeof(DropFilesHeader);
    df->fWide = TRUE;
    auto* dst = reinterpret_cast<wchar_t*>(reinterpret_cast<BYTE*>(df) + sizeof(DropFilesHeader));
    for (const auto& p : paths) {
        std::memcpy(dst, p.c_str(), (p.size() + 1) * sizeof(wchar_t));
        dst += p.size() + 1;
    }
    *dst = L'\0';
    GlobalUnlock(hMem);
    return hMem;
}

class ShelfEnumFormatEtc final : public IEnumFORMATETC {
public:
    explicit ShelfEnumFormatEtc(ULONG startIndex = 0) : index(startIndex) {
        fmt.cfFormat = CF_HDROP;
        fmt.ptd = nullptr;
        fmt.dwAspect = DVASPECT_CONTENT;
        fmt.lindex = -1;
        fmt.tymed = TYMED_HGLOBAL;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IEnumFORMATETC)) {
            *ppvObject = static_cast<IEnumFORMATETC*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG remaining = --refs;
        if (remaining == 0) delete this;
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE Next(ULONG celt, FORMATETC* rgelt, ULONG* pceltFetched) override {
        if (!rgelt) return E_POINTER;
        if (celt == 0) {
            if (pceltFetched) *pceltFetched = 0;
            return S_OK;
        }
        if (index == 0) {
            rgelt[0] = fmt;
            index = 1;
            if (pceltFetched) *pceltFetched = 1;
            return celt == 1 ? S_OK : S_FALSE;
        }
        if (pceltFetched) *pceltFetched = 0;
        return S_FALSE;
    }

    HRESULT STDMETHODCALLTYPE Skip(ULONG celt) override {
        index = std::min<ULONG>(1, index + celt);
        return index < 1 ? S_OK : S_FALSE;
    }

    HRESULT STDMETHODCALLTYPE Reset() override {
        index = 0;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Clone(IEnumFORMATETC** ppenum) override {
        if (!ppenum) return E_POINTER;
        *ppenum = new ShelfEnumFormatEtc(index);
        return S_OK;
    }

private:
    std::atomic<ULONG> refs{1};
    ULONG index = 0;
    FORMATETC fmt{};
};

CLIPFORMAT performedDropEffectFormat() noexcept {
    static const CLIPFORMAT cf = static_cast<CLIPFORMAT>(RegisterClipboardFormatW(CFSTR_PERFORMEDDROPEFFECT));
    return cf;
}

class ShelfDataObject final : public IDataObject {
public:
    explicit ShelfDataObject(std::vector<Text> files) : paths(std::move(files)) {}

    DWORD performedDropEffect() const noexcept {
        return performedEffect.load(std::memory_order_acquire);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDataObject)) {
            *ppvObject = static_cast<IDataObject*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG remaining = --refs;
        if (remaining == 0) delete this;
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE GetData(FORMATETC* pformatetcIn, STGMEDIUM* pmedium) override {
        if (!pformatetcIn || !pmedium) return E_INVALIDARG;
        if (pformatetcIn->cfFormat == CF_HDROP &&
            pformatetcIn->dwAspect == DVASPECT_CONTENT &&
            (pformatetcIn->tymed & TYMED_HGLOBAL)) {
            HGLOBAL hMem = buildHDropGlobal(paths);
            if (!hMem) return E_OUTOFMEMORY;
            pmedium->tymed = TYMED_HGLOBAL;
            pmedium->hGlobal = hMem;
            pmedium->pUnkForRelease = nullptr;
            return S_OK;
        }
        const CLIPFORMAT cfPerformed = performedDropEffectFormat();
        if (cfPerformed != 0 &&
            hasPerformedEffect.load(std::memory_order_acquire) &&
            pformatetcIn->cfFormat == cfPerformed &&
            pformatetcIn->dwAspect == DVASPECT_CONTENT &&
            (pformatetcIn->tymed & TYMED_HGLOBAL)) {
            HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
            if (!hMem) return E_OUTOFMEMORY;
            auto* dst = static_cast<DWORD*>(GlobalLock(hMem));
            if (!dst) {
                GlobalFree(hMem);
                return E_OUTOFMEMORY;
            }
            *dst = performedEffect.load(std::memory_order_acquire);
            GlobalUnlock(hMem);
            pmedium->tymed = TYMED_HGLOBAL;
            pmedium->hGlobal = hMem;
            pmedium->pUnkForRelease = nullptr;
            return S_OK;
        }
        return DV_E_FORMATETC;
    }

    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* pformatetc) override {
        if (!pformatetc) return E_INVALIDARG;
        if (pformatetc->cfFormat == CF_HDROP &&
            pformatetc->dwAspect == DVASPECT_CONTENT &&
            (pformatetc->tymed & TYMED_HGLOBAL)) {
            return S_OK;
        }
        const CLIPFORMAT cfPerformed = performedDropEffectFormat();
        if (cfPerformed != 0 &&
            hasPerformedEffect.load(std::memory_order_acquire) &&
            pformatetc->cfFormat == cfPerformed &&
            pformatetc->dwAspect == DVASPECT_CONTENT &&
            (pformatetc->tymed & TYMED_HGLOBAL)) {
            return S_OK;
        }
        return DV_E_FORMATETC;
    }

    HRESULT STDMETHODCALLTYPE GetCanonicalFormatEtc(FORMATETC*, FORMATETC* pformatetcOut) override {
        if (pformatetcOut) pformatetcOut->ptd = nullptr;
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE SetData(FORMATETC* pformatetc, STGMEDIUM* pmedium, BOOL fRelease) override {
        if (!pformatetc || !pmedium) return E_INVALIDARG;
        const CLIPFORMAT cfPerformed = performedDropEffectFormat();
        if (cfPerformed == 0 ||
            pformatetc->cfFormat != cfPerformed ||
            pformatetc->dwAspect != DVASPECT_CONTENT ||
            pmedium->tymed != TYMED_HGLOBAL ||
            !pmedium->hGlobal) {
            return DV_E_FORMATETC;
        }
        if (GlobalSize(pmedium->hGlobal) < sizeof(DWORD)) {
            return E_INVALIDARG;
        }
        const auto* src = static_cast<const DWORD*>(GlobalLock(pmedium->hGlobal));
        if (!src) {
            return E_UNEXPECTED;
        }
        const DWORD val = *src;
        GlobalUnlock(pmedium->hGlobal);
        performedEffect.store(val, std::memory_order_release);
        hasPerformedEffect.store(true, std::memory_order_release);
        if (fRelease) {
            ReleaseStgMedium(pmedium);
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE EnumFormatEtc(DWORD dwDirection, IEnumFORMATETC** ppenumFormatEtc) override {
        if (!ppenumFormatEtc) return E_POINTER;
        if (dwDirection != DATADIR_GET) {
            *ppenumFormatEtc = nullptr;
            return E_NOTIMPL;
        }
        *ppenumFormatEtc = new ShelfEnumFormatEtc();
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    HRESULT STDMETHODCALLTYPE EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }

private:
    std::atomic<ULONG> refs{1};
    std::vector<Text> paths;
    std::atomic<DWORD> performedEffect{DROPEFFECT_NONE};
    std::atomic<bool> hasPerformedEffect{false};
};

class ShelfDropSource final : public IDropSource {
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDropSource)) {
            *ppvObject = static_cast<IDropSource*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG remaining = --refs;
        if (remaining == 0) delete this;
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE QueryContinueDrag(BOOL fEscapePressed, DWORD grfKeyState) override {
        if (fEscapePressed) return DRAGDROP_S_CANCEL;
        if (!(grfKeyState & MK_LBUTTON)) return DRAGDROP_S_DROP;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GiveFeedback(DWORD) override {
        return DRAGDROP_S_USEDEFAULTCURSORS;
    }

private:
    std::atomic<ULONG> refs{1};
};

class ShelfDropTarget final : public IDropTarget {
public:
    ShelfDropTarget(std::function<void(std::vector<Text>)> cb,
                    std::function<void(bool)> hoverCb,
                    std::function<void()> rejectCb)
        : callback(std::move(cb)), hoverCallback(std::move(hoverCb)), rejectCallback(std::move(rejectCb)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObject) override {
        if (!ppvObject) return E_POINTER;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDropTarget)) {
            *ppvObject = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        *ppvObject = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG remaining = --refs;
        if (remaining == 0) delete this;
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* pDataObj, DWORD, POINTL, DWORD* pdwEffect) override {
        if (!pdwEffect) return E_POINTER;
        acceptsDrop = hasHDrop(pDataObj);
        *pdwEffect = acceptsDrop ? (*pdwEffect & DROPEFFECT_COPY ? DROPEFFECT_COPY : DROPEFFECT_LINK) : DROPEFFECT_NONE;
        if (acceptsDrop) {
            if (hoverCallback) hoverCallback(true);
        } else if (rejectCallback) {
            rejectCallback();
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL, DWORD* pdwEffect) override {
        if (!pdwEffect) return E_POINTER;
        *pdwEffect = acceptsDrop ? (*pdwEffect & DROPEFFECT_COPY ? DROPEFFECT_COPY : DROPEFFECT_LINK) : DROPEFFECT_NONE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragLeave() override {
        if (acceptsDrop && hoverCallback) hoverCallback(false);
        acceptsDrop = false;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Drop(IDataObject* pDataObj, DWORD, POINTL, DWORD* pdwEffect) override {
        if (!pdwEffect) return E_POINTER;
        const bool wasAccepting = acceptsDrop;
        acceptsDrop = false;
        if (wasAccepting && hoverCallback) hoverCallback(false);
        if (!pDataObj) {
            *pdwEffect = DROPEFFECT_NONE;
            return E_INVALIDARG;
        }
        FORMATETC fmt{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM stg{};
        if (FAILED(pDataObj->GetData(&fmt, &stg))) {
            *pdwEffect = DROPEFFECT_NONE;
            return S_OK;
        }
        std::vector<Text> validPaths;
        auto hDrop = static_cast<HDROP>(stg.hGlobal);
        if (hDrop) {
            const UINT count = DragQueryFileW(hDrop, 0xFFFFFFFFu, nullptr, 0);
            const UINT capped = std::min<UINT>(count, 64u);
            for (UINT i = 0; i < capped; ++i) {
                const UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
                if (len == 0 || len > 32000) continue;
                Text buf(len + 1, L'\0');
                if (DragQueryFileW(hDrop, i, buf.data(), len + 1) > 0) {
                    buf.resize(len);
                    auto check = FileShelf::validateLocalPath(buf);
                    if (check.ok) {
                        validPaths.push_back(std::move(check.normalizedPath));
                    }
                }
            }
        }
        ReleaseStgMedium(&stg);
        if (validPaths.empty()) {
            *pdwEffect = DROPEFFECT_NONE;
            return S_OK;
        }
        *pdwEffect = DROPEFFECT_COPY;
        if (callback) callback(std::move(validPaths));
        return S_OK;
    }

private:
    static bool hasHDrop(IDataObject* pDataObj) {
        if (!pDataObj) return false;
        FORMATETC fmt{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        return pDataObj->QueryGetData(&fmt) == S_OK;
    }

    std::atomic<ULONG> refs{1};
    bool acceptsDrop = false;
    std::function<void(std::vector<Text>)> callback;
    std::function<void(bool)> hoverCallback;
    std::function<void()> rejectCallback;
};

} // namespace

int64_t FileShelf::nowEpoch() {
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

unsigned FileShelf::clampMaxItems(double raw) {
    if (!std::isfinite(raw)) return kDefaultMaxItems;
    return static_cast<unsigned>(std::clamp(std::round(raw), static_cast<double>(kMinItems), static_cast<double>(kMaxItems)));
}

unsigned FileShelf::clampTtlHours(double raw) {
    return file_shelf_core::clampTtlHours(raw);
}

ShelfValidationResult FileShelf::validateLocalPath(View rawPath) {
    Text trimmed = trimWhitespace(rawPath);
    if (trimmed.empty()) {
        return {false, {}, L"文件路径不能为空"};
    }
    if (trimmed.size() > 32000) {
        return {false, {}, L"文件路径过长"};
    }
    if (containsDangerousChars(trimmed)) {
        return {false, {}, L"路径包含不安全字符或控制字符"};
    }
    // Reject UNC paths (\\server\share, //server/share), device paths (\\.\, \\?\, \??\)
    if (trimmed.starts_with(L"\\\\") || trimmed.starts_with(L"//") ||
        trimmed.starts_with(L"\\??\\") || trimmed.starts_with(L"/??/")) {
        return {false, {}, L"出于安全策略，已拒绝 UNC 网络路径或设备路径"};
    }
    // Must be a local drive absolute path: X:\...
    if (trimmed.size() < 3 || !isAsciiAlpha(trimmed[0]) || trimmed[1] != L':' ||
        (trimmed[2] != L'\\' && trimmed[2] != L'/')) {
        return {false, {}, L"仅支持本地磁盘绝对路径（例如 C:\\...）"};
    }
    // Reject additional colons (blocks NTFS Alternate Data Streams and URI schemes)
    if (trimmed.find(L':', 2) != Text::npos) {
        return {false, {}, L"已拒绝包含附加数据流或协议前缀的路径"};
    }

    Path normalized = Path(trimmed).lexically_normal();
    Text canonical = normalized.wstring();
    std::replace(canonical.begin(), canonical.end(), L'/', L'\\');
    if (canonical.size() < 3 || !isAsciiAlpha(canonical[0]) || canonical[1] != L':' || canonical[2] != L'\\') {
        return {false, {}, L"规范化后的路径无效"};
    }
    canonical[0] = static_cast<wchar_t>(std::towupper(canonical[0]));
    // Remove trailing slash for non-root paths
    while (canonical.size() > 3 && canonical.back() == L'\\') {
        canonical.pop_back();
    }
    // 拦截路径末段尾随点号或空格（防 evil.exe. 绕过扩展名黑名单）
    if (!canonical.empty() && (canonical.back() == L'.' || canonical.back() == L' ')) {
        return {false, {}, L"已拒绝末尾包含非法点号或空格的路径"};
    }
    return {true, std::move(canonical), {}};
}

bool FileShelf::isDangerousExecutableExtension(View path) {
    static const std::set<Text> kBlockedExtensions{
        L".exe", L".com", L".bat", L".cmd", L".ps1", L".ps2", L".psc1", L".ps1xml", L".psm1", L".psd1",
        L".vbs", L".vbe", L".js", L".jse", L".wsf", L".wsh", L".scr",
        L".msi", L".msp", L".msix", L".appx", L".hta", L".cpl", L".reg", L".inf", L".pif",
        L".lnk", L".url", L".website", L".scf", L".chm", L".msc", L".jar", L".dll", L".sys", L".ocx",
        L".application", L".appref-ms", L".diagcab", L".settingcontent-ms", L".gadget",
        L".iso", L".img", L".vhd", L".vhdx", L".py", L".pyw", L".sh"
    };
    Path p(path);
    Text ext = toLowerAscii(p.extension().wstring());
    if (ext.empty()) return false;
    return kBlockedExtensions.contains(ext);
}

void FileShelf::load(const Path& directory, unsigned maxItems, unsigned ttlHoursVal, bool autoClearDrag) {
    maxEntries = clampMaxItems(maxItems);
    ttlHoursValue = clampTtlHours(ttlHoursVal);
    autoClearDragEnabled = autoClearDrag;
    entries.clear();
    storeError.clear();
    storagePath = directory.empty() ? Path{} : (directory / L"file_shelf.json");
    if (storagePath.empty() || !std::filesystem::exists(storagePath)) {
        return;
    }
    try {
        auto parsed = Array::Parse(readJson(storagePath));
        require(parsed.Size() <= 512, L"暂存架记录过多");
        std::set<Text> seenIds;
        std::set<Text> seenPaths;
        for (auto item : parsed) {
            auto obj = item.GetObject();
            Text id = field(obj, L"id");
            Text rawPath = field(obj, L"path");
            require(!id.empty() && validId(id) && seenIds.insert(id).second, L"暂存架条目 ID 无效");
            auto check = validateLocalPath(rawPath);
            if (!check.ok) continue;
            Text lowerPath = toLowerAscii(check.normalizedPath);
            if (!seenPaths.insert(lowerPath).second) continue;

            ShelfItem entry;
            entry.id = id;
            entry.path = check.normalizedPath;
            entry.name = field(obj, L"name");
            if (entry.name.empty()) {
                entry.name = Path(entry.path).filename().wstring();
                if (entry.name.empty()) entry.name = entry.path;
            }
            auto dirVal = obj.TryLookup(L"isDirectory");
            entry.isDirectory = (dirVal && dirVal.ValueType() == JsonValueType::Boolean) ? dirVal.GetBoolean() : false;
            auto pinVal = obj.TryLookup(L"pinned");
            entry.pinned = (pinVal && pinVal.ValueType() == JsonValueType::Boolean) ? pinVal.GetBoolean() : false;
            auto szVal = obj.TryLookup(L"sizeBytes");
            double szNum = (szVal && szVal.ValueType() == JsonValueType::Number && std::isfinite(szVal.GetNumber())) ? szVal.GetNumber() : 0.0;
            entry.sizeBytes = static_cast<uint64_t>(std::max(0.0, szNum));
            auto addVal = obj.TryLookup(L"addedAt");
            double addNum = (addVal && addVal.ValueType() == JsonValueType::Number && std::isfinite(addVal.GetNumber())) ? addVal.GetNumber() : 0.0;
            entry.addedAtEpoch = static_cast<int64_t>(std::max(0.0, addNum));
            entries.push_back(std::move(entry));
            if (entries.size() >= maxEntries) break;
        }
        refreshAvailability();
        if (ttlHoursValue > 0) {
            pruneExpired();
        }
    } catch (...) {
        entries.clear();
        storeError = L"file_shelf.json 读取失败，原文件已保留";
    }
}

void FileShelf::enforceLimit() {
    while (entries.size() > maxEntries) {
        auto victim = entries.end();
        for (auto rev = entries.rbegin(); rev != entries.rend(); ++rev) {
            if (!rev->pinned) {
                victim = std::prev(rev.base());
                break;
            }
        }
        if (victim == entries.end()) {
            entries.pop_back();
        } else {
            entries.erase(victim);
        }
    }
}

void FileShelf::setMaxItems(unsigned maxItems) {
    maxEntries = clampMaxItems(maxItems);
    if (entries.size() > maxEntries) {
        enforceLimit();
        if (storeError.empty()) {
            try { persist(); } catch (...) {}
        }
    }
}

void FileShelf::configure(unsigned maxItems, unsigned ttlHoursVal, bool autoClearDrag) {
    maxEntries = clampMaxItems(maxItems);
    ttlHoursValue = clampTtlHours(ttlHoursVal);
    autoClearDragEnabled = autoClearDrag;
    bool changed = false;
    if (entries.size() > maxEntries) {
        enforceLimit();
        changed = true;
    }
    if (ttlHoursValue > 0 && storeError.empty()) {
        if (pruneExpired() > 0) changed = false; // pruneExpired already persisted
    }
    if (changed && storeError.empty()) {
        try { persist(); } catch (...) {}
    }
}

Text FileShelf::addPath(View rawPath) {
    require(storeError.empty(), L"暂存架数据异常，原文件已保留");
    auto check = validateLocalPath(rawPath);
    require(check.ok, check.reason.c_str());

    std::error_code ec;
    const bool exists = std::filesystem::exists(check.normalizedPath, ec);
    require(!ec && exists, L"目标文件不存在或无法访问");

    const bool isDir = std::filesystem::is_directory(check.normalizedPath, ec);
    uint64_t fileSize = 0;
    if (!isDir) {
        auto sz = std::filesystem::file_size(check.normalizedPath, ec);
        if (!ec) fileSize = sz;
    }

    Text lowerTarget = toLowerAscii(check.normalizedPath);
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (toLowerAscii(it->path) == lowerTarget) {
            ShelfItem updated = std::move(*it);
            entries.erase(it);
            updated.isDirectory = isDir;
            updated.missing = false;
            updated.sizeBytes = fileSize;
            updated.addedAtEpoch = nowEpoch();
            Text id = updated.id;
            if (updated.pinned) {
                entries.insert(entries.begin(), std::move(updated));
            } else {
                auto insertPos = std::ranges::find_if(entries, [](const ShelfItem& e) { return !e.pinned; });
                entries.insert(insertPos, std::move(updated));
            }
            persist();
            return id;
        }
    }

    const bool hasEvictableUnpinned = std::ranges::any_of(entries, [](const ShelfItem& e) { return !e.pinned; });
    require(entries.size() < maxEntries || hasEvictableUnpinned,
            L"暂存架已满且所有条目均已固定，请先取消固定或删除部分条目后再添加");

    ShelfItem item;
    item.id = uniqueId(L"sh-");
    item.path = check.normalizedPath;
    item.name = Path(item.path).filename().wstring();
    if (item.name.empty()) item.name = item.path;
    item.isDirectory = isDir;
    item.missing = false;
    item.pinned = false;
    item.sizeBytes = fileSize;
    item.addedAtEpoch = nowEpoch();

    auto insertPos = std::ranges::find_if(entries, [](const ShelfItem& e) { return !e.pinned; });
    entries.insert(insertPos, item);
    if (entries.size() > maxEntries) {
        enforceLimit();
    }
    persist();
    return item.id;
}

unsigned FileShelf::addPaths(const std::vector<Text>& rawPaths) {
    unsigned added = 0;
    for (const auto& p : rawPaths) {
        try {
            addPath(p);
            ++added;
        } catch (...) {}
    }
    return added;
}

bool FileShelf::setPinned(View id, bool pinned) {
    require(storeError.empty(), L"暂存架数据异常，原文件已保留");
    auto it = std::ranges::find_if(entries, [&](const ShelfItem& item) { return item.id == id; });
    if (it == entries.end()) return false;
    ShelfItem item = std::move(*it);
    entries.erase(it);
    item.pinned = pinned;
    if (pinned) {
        entries.insert(entries.begin(), std::move(item));
    } else {
        auto insertPos = std::ranges::find_if(entries, [](const ShelfItem& e) { return !e.pinned; });
        entries.insert(insertPos, std::move(item));
    }
    persist();
    return true;
}

bool FileShelf::togglePin(View id) {
    auto it = std::ranges::find_if(entries, [&](const ShelfItem& item) { return item.id == id; });
    if (it == entries.end()) return false;
    return setPinned(id, !it->pinned);
}

bool FileShelf::remove(View id) {
    require(storeError.empty(), L"暂存架数据异常，原文件已保留");
    auto it = std::ranges::find_if(entries, [&](const ShelfItem& item) { return item.id == id; });
    if (it == entries.end()) return false;
    entries.erase(it);
    persist();
    return true;
}

void FileShelf::clear(bool includePinned) {
    require(storeError.empty(), L"暂存架数据异常，原文件已保留");
    if (includePinned) {
        entries.clear();
    } else {
        std::erase_if(entries, [](const ShelfItem& item) { return !item.pinned; });
    }
    persist();
}

bool FileShelf::refreshAvailability() {
    bool changed = false;
    for (auto& item : entries) {
        std::error_code ec;
        bool exists = std::filesystem::exists(item.path, ec);
        const bool nextMissing = ec || !exists;
        if (item.missing != nextMissing) {
            item.missing = nextMissing;
            changed = true;
        }
        if (!item.missing) {
            const bool nextIsDir = std::filesystem::is_directory(item.path, ec);
            if (!ec && item.isDirectory != nextIsDir) {
                item.isDirectory = nextIsDir;
                changed = true;
            }
            if (!item.isDirectory) {
                auto sz = std::filesystem::file_size(item.path, ec);
                if (!ec && item.sizeBytes != sz) {
                    item.sizeBytes = sz;
                    changed = true;
                }
            }
        }
    }
    return changed;
}

unsigned FileShelf::pruneExpired(int64_t nowSec) {
    require(storeError.empty(), L"暂存架数据异常，原文件已保留");
    if (ttlHoursValue == 0) return 0;
    const int64_t effectiveNow = nowSec > 0 ? nowSec : nowEpoch();
    const size_t before = entries.size();
    std::erase_if(entries, [&](const ShelfItem& item) {
        return file_shelf_core::isItemExpired(item.addedAtEpoch, effectiveNow, ttlHoursValue, item.pinned);
    });
    const unsigned removed = static_cast<unsigned>(before - entries.size());
    if (removed > 0) {
        persist();
    }
    return removed;
}

unsigned FileShelf::pruneMissing() {
    require(storeError.empty(), L"暂存架数据异常，原文件已保留");
    refreshAvailability();
    const size_t before = entries.size();
    std::erase_if(entries, [](const ShelfItem& item) { return item.missing; });
    const unsigned removed = static_cast<unsigned>(before - entries.size());
    if (removed > 0) {
        persist();
    }
    return removed;
}

unsigned FileShelf::copyToClipboard(View id, HWND owner) const {
    auto paths = collectDraggablePaths(id);
    if (paths.empty()) return 0;
    HGLOBAL hMem = buildHDropGlobal(paths);
    if (!hMem) return 0;

    // Win32 EmptyClipboard() requires a non-null clipboard owner HWND; otherwise SetClipboardData() fails.
    HWND tempOwner = nullptr;
    HWND effectiveOwner = owner;
    if (!effectiveOwner) {
        tempOwner = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
        effectiveOwner = tempOwner;
    }
    struct ScopedTempOwner {
        HWND hwnd = nullptr;
        ~ScopedTempOwner() { if (hwnd) DestroyWindow(hwnd); }
    } tempGuard{tempOwner};

    bool opened = false;
    for (int i = 0; i < 3 && !opened; ++i) {
        opened = OpenClipboard(effectiveOwner) != FALSE;
        if (!opened) Sleep(10);
    }
    if (!opened) {
        GlobalFree(hMem);
        return 0;
    }
    EmptyClipboard();
    if (!SetClipboardData(CF_HDROP, hMem)) {
        CloseClipboard();
        GlobalFree(hMem);
        return 0;
    }
    CloseClipboard();
    return static_cast<unsigned>(paths.size());
}

file_shelf_core::DragCompletionSummary FileShelf::onDragCompleted(
    const std::vector<Text>& draggedPaths,
    DWORD dropEffect,
    HRESULT dragResult,
    DWORD performedDropEffect) {
    file_shelf_core::DragCompletionSummary summary{};
    if (!storeError.empty() || draggedPaths.empty()) {
        return summary;
    }
    const uint32_t effectiveEffect = file_shelf_core::resolveEffectiveDropEffect(
        static_cast<long>(dragResult),
        static_cast<uint32_t>(dropEffect),
        static_cast<uint32_t>(performedDropEffect));
    if (effectiveEffect == file_shelf_core::kDropEffectNone) {
        return summary;
    }
    if (file_shelf_core::shouldAutoClearAfterDrag(
            static_cast<long>(dragResult),
            static_cast<uint32_t>(dropEffect),
            autoClearDragEnabled,
            static_cast<uint32_t>(performedDropEffect))) {
        std::set<Text> draggedLower;
        for (const auto& p : draggedPaths) {
            draggedLower.insert(toLowerAscii(p));
        }
        const size_t before = entries.size();
        std::erase_if(entries, [&](const ShelfItem& item) {
            return !item.pinned && draggedLower.contains(toLowerAscii(item.path));
        });
        summary.removedCount = static_cast<unsigned>(before - entries.size());
        if (summary.removedCount > 0) {
            persist();
        }
    }
    if (file_shelf_core::isMoveDropEffect(
            static_cast<long>(dragResult),
            static_cast<uint32_t>(dropEffect),
            static_cast<uint32_t>(performedDropEffect))) {
        summary.availabilityChanged = refreshAvailability();
    }
    return summary;
}

void FileShelf::openItem(View id) {
    auto it = std::ranges::find_if(entries, [&](const ShelfItem& item) { return item.id == id; });
    require(it != entries.end(), L"未找到对应的暂存文件");
    auto check = validateLocalPath(it->path);
    require(check.ok, check.reason.c_str());

    std::error_code ec;
    if (!std::filesystem::exists(check.normalizedPath, ec) || ec) {
        it->missing = true;
        throw L"文件已被移动或删除";
    }
    it->missing = false;
    require(!isDangerousExecutableExtension(check.normalizedPath), L"安全策略禁止直接运行可执行文件或脚本，请使用“在文件夹中定位”");

    // 解析符号链接/目录联接的真实最终路径，防止指向 UNC 或 .exe/.bat 的符号链接绕过检查
    Path resolved = std::filesystem::canonical(check.normalizedPath, ec);
    require(!ec && !resolved.empty(), L"无法解析目标文件的真实路径");
    auto finalCheck = validateLocalPath(resolved.wstring());
    require(finalCheck.ok, L"安全策略拦截了指向非法或远程路径的符号链接");
    require(!isDangerousExecutableExtension(finalCheck.normalizedPath), L"安全策略禁止通过符号链接运行可执行文件或脚本");

    HINSTANCE res = ShellExecuteW(nullptr, L"open", finalCheck.normalizedPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    require(reinterpret_cast<INT_PTR>(res) > 32, L"无法打开该文件");
}

void FileShelf::revealItem(View id) {
    auto it = std::ranges::find_if(entries, [&](const ShelfItem& item) { return item.id == id; });
    require(it != entries.end(), L"未找到对应的暂存文件");
    auto check = validateLocalPath(it->path);
    require(check.ok, check.reason.c_str());

    std::error_code ec;
    if (!std::filesystem::exists(check.normalizedPath, ec) || ec) {
        it->missing = true;
        throw L"文件已被移动或删除";
    }
    it->missing = false;
    Text params = L"/select,\"" + check.normalizedPath + L"\"";
    HINSTANCE res = ShellExecuteW(nullptr, L"open", L"explorer.exe", params.c_str(), nullptr, SW_SHOWNORMAL);
    require(reinterpret_cast<INT_PTR>(res) > 32, L"无法在资源管理器中定位该文件");
}

std::vector<Text> FileShelf::collectDraggablePaths(View id) const {
    std::vector<Text> result;
    for (const auto& item : entries) {
        if (!id.empty() && item.id != id) continue;
        auto check = validateLocalPath(item.path);
        if (!check.ok) continue;
        std::error_code ec;
        if (std::filesystem::exists(check.normalizedPath, ec) && !ec) {
            result.push_back(check.normalizedPath);
        }
    }
    return result;
}

HRESULT FileShelf::startOleDrag(const std::vector<Text>& paths, DWORD* outEffect, DWORD allowedEffects) {
    if (outEffect) *outEffect = DROPEFFECT_NONE;
    std::vector<Text> valid;
    for (const auto& p : paths) {
        auto check = validateLocalPath(p);
        if (!check.ok) continue;
        std::error_code ec;
        if (std::filesystem::exists(check.normalizedPath, ec) && !ec) {
            valid.push_back(std::move(check.normalizedPath));
        }
    }
    if (valid.empty()) return E_INVALIDARG;
    const DWORD effectiveAllowed = (allowedEffects & (DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK));
    const DWORD okEffects = effectiveAllowed != 0 ? effectiveAllowed : (DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK);
    auto* dataObject = new ShelfDataObject(std::move(valid));
    auto* dropSource = new ShelfDropSource();
    DWORD effect = DROPEFFECT_NONE;
    HRESULT hr = DoDragDrop(dataObject, dropSource, okEffects, &effect);
    const DWORD performed = dataObject->performedDropEffect();
    const DWORD effective = static_cast<DWORD>(file_shelf_core::resolveEffectiveDropEffect(
        static_cast<long>(hr),
        static_cast<uint32_t>(effect),
        static_cast<uint32_t>(performed)));
    if (outEffect) {
        *outEffect = effective;
    }
    dropSource->Release();
    dataObject->Release();
    return hr;
}

IDropTarget* FileShelf::createDropTarget(std::function<void(std::vector<Text>)> onDrop,
                                         std::function<void(bool)> onDragHover,
                                         std::function<void()> onRejectNonFile) {
    return new ShelfDropTarget(std::move(onDrop), std::move(onDragHover), std::move(onRejectNonFile));
}

void FileShelf::persist() {
    if (storagePath.empty()) return;
    require(storeError.empty(), L"暂存架数据异常，原文件已保留");
    saveJson(storagePath, listJson());
}

Array FileShelf::listJson() const {
    Array arr;
    for (const auto& item : entries) {
        Object obj;
        obj.SetNamedValue(L"id", str(item.id));
        obj.SetNamedValue(L"path", str(item.path));
        obj.SetNamedValue(L"name", str(item.name));
        obj.SetNamedValue(L"isDirectory", flag(item.isDirectory));
        obj.SetNamedValue(L"missing", flag(item.missing));
        obj.SetNamedValue(L"pinned", flag(item.pinned));
        obj.SetNamedValue(L"sizeBytes", num(static_cast<double>(item.sizeBytes)));
        obj.SetNamedValue(L"addedAt", num(static_cast<double>(item.addedAtEpoch)));
        arr.Append(obj);
    }
    return arr;
}

Object FileShelf::snapshot() const {
    Object out;
    out.SetNamedValue(L"items", listJson());
    out.SetNamedValue(L"count", num(static_cast<double>(entries.size())));
    out.SetNamedValue(L"maxItems", num(static_cast<double>(maxEntries)));
    out.SetNamedValue(L"ttlHours", num(static_cast<double>(ttlHoursValue)));
    out.SetNamedValue(L"autoClearAfterDrag", flag(autoClearDragEnabled));
    unsigned missingCount = 0;
    unsigned pinnedCount = 0;
    for (const auto& item : entries) {
        if (item.missing) ++missingCount;
        if (item.pinned) ++pinnedCount;
    }
    out.SetNamedValue(L"missingCount", num(static_cast<double>(missingCount)));
    out.SetNamedValue(L"pinnedCount", num(static_cast<double>(pinnedCount)));
    out.SetNamedValue(L"error", storeError.empty() ? nil() : str(storeError));
    return out;
}

static Text formatFileSizeShort(uint64_t bytes, bool isDir, bool missing) {
    if (missing) return L"已缺失";
    if (isDir) return L"文件夹";
    if (bytes < 1024) return std::to_wstring(bytes) + L" B";
    wchar_t buf[32]{};
    if (bytes < 1024ULL * 1024ULL) {
        std::swprintf(buf, ARRAYSIZE(buf), L"%.1f KB", static_cast<double>(bytes) / 1024.0);
        return buf;
    }
    if (bytes < 1024ULL * 1024ULL * 1024ULL) {
        std::swprintf(buf, ARRAYSIZE(buf), L"%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
        return buf;
    }
    std::swprintf(buf, ARRAYSIZE(buf), L"%.2f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    return buf;
}

bool FileShelf::presentCard(Activity& card, bool enabled, bool dragHover) const {
    // 没有文件且未处于外部文件拖入悬停态时，绝不上岛打扰用户
    if (!enabled || (entries.empty() && !dragHover)) return false;
    card.card = Card::extension;
    card.id = L"shelf:main";
    card.title = L"文件中转站";
    card.value = entries.empty() ? L"松手放入" : (std::to_wstring(entries.size()) + L" 个文件");
    card.blocks.clear();
    card.buttons.clear();
    card.shelfTiles.clear();
    card.shelfTiles.reserve(entries.size());
    for (const auto& item : entries) {
        ShelfTile tile;
        tile.id = item.id;
        tile.path = item.path;
        tile.name = item.name;
        tile.sizeText = formatFileSizeShort(item.sizeBytes, item.isDirectory, item.missing);
        tile.isDirectory = item.isDirectory;
        tile.missing = item.missing;
        card.shelfTiles.push_back(std::move(tile));
    }
    card.detail = entries.empty() ? L"松开鼠标，放入文件中转站" : entries.front().name;
    return true;
}

} // namespace island
