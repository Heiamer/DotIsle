#include "file_shelf.h"
#include <shellapi.h>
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

class ShelfDataObject final : public IDataObject {
public:
    explicit ShelfDataObject(std::vector<Text> files) : paths(std::move(files)) {}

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
        if (pformatetcIn->cfFormat != CF_HDROP ||
            pformatetcIn->dwAspect != DVASPECT_CONTENT ||
            !(pformatetcIn->tymed & TYMED_HGLOBAL)) {
            return DV_E_FORMATETC;
        }
        HGLOBAL hMem = buildHDropGlobal(paths);
        if (!hMem) return E_OUTOFMEMORY;
        pmedium->tymed = TYMED_HGLOBAL;
        pmedium->hGlobal = hMem;
        pmedium->pUnkForRelease = nullptr;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE QueryGetData(FORMATETC* pformatetc) override {
        if (!pformatetc) return E_INVALIDARG;
        if (pformatetc->cfFormat == CF_HDROP &&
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

    HRESULT STDMETHODCALLTYPE SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }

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
    explicit ShelfDropTarget(std::function<void(std::vector<Text>)> cb) : callback(std::move(cb)) {}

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
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL, DWORD* pdwEffect) override {
        if (!pdwEffect) return E_POINTER;
        *pdwEffect = acceptsDrop ? (*pdwEffect & DROPEFFECT_COPY ? DROPEFFECT_COPY : DROPEFFECT_LINK) : DROPEFFECT_NONE;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragLeave() override {
        acceptsDrop = false;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Drop(IDataObject* pDataObj, DWORD, POINTL, DWORD* pdwEffect) override {
        if (!pdwEffect) return E_POINTER;
        acceptsDrop = false;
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
    return {true, std::move(canonical), {}};
}

bool FileShelf::isDangerousExecutableExtension(View path) {
    static const std::set<Text> kBlockedExtensions{
        L".exe", L".com", L".bat", L".cmd", L".ps1", L".psm1", L".psd1",
        L".vbs", L".vbe", L".js", L".jse", L".wsf", L".wsh", L".scr",
        L".msi", L".msp", L".hta", L".cpl", L".reg", L".inf", L".pif",
        L".lnk", L".msc", L".jar", L".dll", L".sys", L".ocx", L".application",
        L".gadget"
    };
    Path p(path);
    Text ext = toLowerAscii(p.extension().wstring());
    if (ext.empty()) return false;
    return kBlockedExtensions.contains(ext);
}

void FileShelf::load(const Path& directory, unsigned maxItems) {
    maxEntries = clampMaxItems(maxItems);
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
            entry.isDirectory = obj.GetNamedBoolean(L"isDirectory", false);
            entry.sizeBytes = static_cast<uint64_t>(std::max(0.0, obj.GetNamedNumber(L"sizeBytes", 0.0)));
            entry.addedAtEpoch = static_cast<int64_t>(std::max(0.0, obj.GetNamedNumber(L"addedAt", 0.0)));
            entries.push_back(std::move(entry));
            if (entries.size() >= maxEntries) break;
        }
        refreshAvailability();
    } catch (...) {
        entries.clear();
        storeError = L"file_shelf.json 读取失败，原文件已保留";
    }
}

void FileShelf::setMaxItems(unsigned maxItems) {
    maxEntries = clampMaxItems(maxItems);
    if (entries.size() > maxEntries) {
        entries.resize(maxEntries);
        if (storeError.empty()) {
            try { persist(); } catch (...) {}
        }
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
            entries.insert(entries.begin(), std::move(updated));
            persist();
            return id;
        }
    }

    ShelfItem item;
    item.id = uniqueId(L"sh-");
    item.path = check.normalizedPath;
    item.name = Path(item.path).filename().wstring();
    if (item.name.empty()) item.name = item.path;
    item.isDirectory = isDir;
    item.missing = false;
    item.sizeBytes = fileSize;
    item.addedAtEpoch = nowEpoch();

    entries.insert(entries.begin(), item);
    if (entries.size() > maxEntries) {
        entries.resize(maxEntries);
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

bool FileShelf::remove(View id) {
    require(storeError.empty(), L"暂存架数据异常，原文件已保留");
    auto it = std::ranges::find_if(entries, [&](const ShelfItem& item) { return item.id == id; });
    if (it == entries.end()) return false;
    entries.erase(it);
    persist();
    return true;
}

void FileShelf::clear() {
    require(storeError.empty(), L"暂存架数据异常，原文件已保留");
    entries.clear();
    persist();
}

void FileShelf::refreshAvailability() {
    for (auto& item : entries) {
        std::error_code ec;
        bool exists = std::filesystem::exists(item.path, ec);
        item.missing = ec || !exists;
        if (!item.missing) {
            item.isDirectory = std::filesystem::is_directory(item.path, ec);
            if (!item.isDirectory) {
                auto sz = std::filesystem::file_size(item.path, ec);
                if (!ec) item.sizeBytes = sz;
            }
        }
    }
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

    HINSTANCE res = ShellExecuteW(nullptr, L"open", check.normalizedPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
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

HRESULT FileShelf::startOleDrag(const std::vector<Text>& paths, DWORD* outEffect) {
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
    auto* dataObject = new ShelfDataObject(std::move(valid));
    auto* dropSource = new ShelfDropSource();
    DWORD effect = DROPEFFECT_NONE;
    HRESULT hr = DoDragDrop(dataObject, dropSource, DROPEFFECT_COPY | DROPEFFECT_LINK, &effect);
    if (outEffect) *outEffect = effect;
    dropSource->Release();
    dataObject->Release();
    return hr;
}

IDropTarget* FileShelf::createDropTarget(std::function<void(std::vector<Text>)> onDrop) {
    return new ShelfDropTarget(std::move(onDrop));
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
    out.SetNamedValue(L"error", storeError.empty() ? nil() : str(storeError));
    return out;
}

bool FileShelf::presentCard(Activity& card, bool enabled) const {
    if (!enabled || entries.empty()) return false;
    card.card = Card::extension;
    card.id = L"shelf:main";
    card.title = L"文件暂存架";
    card.value = std::to_wstring(entries.size()) + L" 项";
    card.blocks.clear();
    card.buttons.clear();

    const size_t shown = std::min<size_t>(entries.size(), 3);
    for (size_t i = 0; i < shown; ++i) {
        const auto& item = entries[i];
        ExtensionBlock block;
        block.kind = L"text";
        block.label = item.missing ? L"已缺失" : (item.isDirectory ? L"文件夹" : L"文件");
        block.text = item.name;
        card.blocks.push_back(std::move(block));
    }
    const auto& top = entries.front();
    card.detail = top.missing ? (top.name + L"（文件已移动或删除）") : top.name;
    card.buttons.push_back({L"open:" + top.id, L"打开", !top.missing && !isDangerousExecutableExtension(top.path)});
    card.buttons.push_back({L"reveal:" + top.id, L"定位", !top.missing});
    card.buttons.push_back({L"drag:" + top.id, L"拖出", !top.missing});
    card.buttons.push_back({L"clear", L"清空", true});
    return true;
}

} // namespace island
