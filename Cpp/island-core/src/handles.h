#ifndef ISLAND_HANDLES_H
#define ISLAND_HANDLES_H
#include <windows.h>
#include <psapi.h>
#include <cstdint>
#include <utility>

namespace island {

/// 统一 Win32 内核句柄 RAII 守卫（兼容 nullptr 与 INVALID_HANDLE_VALUE 双空值）。
class UniqueHandle {
public:
    UniqueHandle() noexcept = default;
    explicit UniqueHandle(HANDLE h) noexcept : handle_(normalize(h)) {}
    ~UniqueHandle() { reset(); }

    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    UniqueHandle(UniqueHandle&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}
    UniqueHandle& operator=(UniqueHandle&& other) noexcept {
        if (this != &other) {
            reset(std::exchange(other.handle_, nullptr));
        }
        return *this;
    }

    HANDLE get() const noexcept { return handle_; }
    explicit operator bool() const noexcept { return handle_ != nullptr; }

    HANDLE* put() noexcept {
        reset();
        return &handle_;
    }

    HANDLE release() noexcept { return std::exchange(handle_, nullptr); }

    void reset(HANDLE next = nullptr) noexcept {
        HANDLE normalized = normalize(next);
        if (handle_ && handle_ != normalized) {
            CloseHandle(handle_);
        }
        handle_ = normalized;
    }

private:
    static HANDLE normalize(HANDLE h) noexcept { return (h && h != INVALID_HANDLE_VALUE) ? h : nullptr; }
    HANDLE handle_ = nullptr;
};

/// 统一 GDI 对象 RAII 守卫（用于 HRGN / HBITMAP / HBRUSH 等；交权给 SetWindowRgn 时调用 release()）。
template <typename T> class UniqueGdiObj {
public:
    UniqueGdiObj() noexcept = default;
    explicit UniqueGdiObj(T obj) noexcept : obj_(obj) {}
    ~UniqueGdiObj() { reset(); }

    UniqueGdiObj(const UniqueGdiObj&) = delete;
    UniqueGdiObj& operator=(const UniqueGdiObj&) = delete;

    UniqueGdiObj(UniqueGdiObj&& other) noexcept : obj_(std::exchange(other.obj_, nullptr)) {}
    UniqueGdiObj& operator=(UniqueGdiObj&& other) noexcept {
        if (this != &other) {
            reset(std::exchange(other.obj_, nullptr));
        }
        return *this;
    }

    T get() const noexcept { return obj_; }
    explicit operator bool() const noexcept { return obj_ != nullptr; }

    T release() noexcept { return std::exchange(obj_, nullptr); }

    void reset(T next = nullptr) noexcept {
        if (obj_ && obj_ != next) {
            DeleteObject(obj_);
        }
        obj_ = next;
    }

private:
    T obj_ = nullptr;
};

/// 统一 HICON RAII 守卫。
class UniqueIcon {
public:
    UniqueIcon() noexcept = default;
    explicit UniqueIcon(HICON icon) noexcept : icon_(icon) {}
    ~UniqueIcon() { reset(); }

    UniqueIcon(const UniqueIcon&) = delete;
    UniqueIcon& operator=(const UniqueIcon&) = delete;

    UniqueIcon(UniqueIcon&& other) noexcept : icon_(std::exchange(other.icon_, nullptr)) {}
    UniqueIcon& operator=(UniqueIcon&& other) noexcept {
        if (this != &other) {
            reset(std::exchange(other.icon_, nullptr));
        }
        return *this;
    }

    HICON get() const noexcept { return icon_; }
    explicit operator bool() const noexcept { return icon_ != nullptr; }

    HICON release() noexcept { return std::exchange(icon_, nullptr); }

    void reset(HICON next = nullptr) noexcept {
        if (icon_ && icon_ != next) {
            DestroyIcon(icon_);
        }
        icon_ = next;
    }

private:
    HICON icon_ = nullptr;
};

/// RAII 封装注册表 HKEY，析构自动 RegCloseKey。
class UniqueRegKey {
public:
    UniqueRegKey() noexcept = default;
    explicit UniqueRegKey(HKEY k) noexcept : key_(k) {}
    ~UniqueRegKey() noexcept { reset(); }
    UniqueRegKey(const UniqueRegKey&) = delete;
    UniqueRegKey& operator=(const UniqueRegKey&) = delete;
    void reset(HKEY k = nullptr) noexcept {
        if (key_ && key_ != k) RegCloseKey(key_);
        key_ = k;
    }
    HKEY* put() noexcept {
        reset();
        return &key_;
    }
    HKEY get() const noexcept { return key_; }
    explicit operator bool() const noexcept { return key_ != nullptr; }

private:
    HKEY key_ = nullptr;
};

/// 窗口区域像素几何键：用于 SetWindowRgn 脏标记去重，避免未变更时重复创建/销毁 HRGN。
struct WindowRegionKey {
    bool valid = false;
    int l1 = 0, t1 = 0, r1 = 0, b1 = 0, d1 = 0;
    bool hasSecond = false;
    bool secondElliptic = false;
    int l2 = 0, t2 = 0, r2 = 0, b2 = 0, d2 = 0;

    bool operator==(const WindowRegionKey&) const = default;
};

/// 安全应用窗口圆角区域：若与上次已生效的像素几何完全一致则跳过，失败时自动释放 HRGN。
inline bool applyWindowRegion(HWND hwnd, const WindowRegionKey& key, WindowRegionKey& cache) noexcept {
    if (!hwnd || !key.valid) return false;
    if (cache == key) return true;

    UniqueGdiObj<HRGN> primary(CreateRoundRectRgn(key.l1, key.t1, key.r1 + 1, key.b1 + 1, key.d1, key.d1));
    if (!primary) return false;

    if (key.hasSecond) {
        UniqueGdiObj<HRGN> extra(key.secondElliptic
                                     ? CreateEllipticRgn(key.l2, key.t2, key.r2 + 1, key.b2 + 1)
                                     : CreateRoundRectRgn(key.l2, key.t2, key.r2 + 1, key.b2 + 1, key.d2, key.d2));
        if (extra) {
            CombineRgn(primary.get(), primary.get(), extra.get(), RGN_OR);
        }
    }

    if (!SetWindowRgn(hwnd, primary.get(), FALSE)) {
        return false; // primary 析构时自动 DeleteObject
    }
    primary.release(); // 所有权已成功移交系统
    cache = key;
    return true;
}

/// 进程内核句柄与 GDI/USER 资源快照（用于 60s 诊断日志与自动化句柄压测门禁）。
struct ResourceSnapshot {
    DWORD kernelHandles = 0;
    DWORD gdiObjects = 0;
    DWORD userObjects = 0;
    double privateWorkingSetMiB = 0.0;
};

inline ResourceSnapshot captureResourceSnapshot() noexcept {
    ResourceSnapshot snap{};
    HANDLE self = GetCurrentProcess();
    GetProcessHandleCount(self, &snap.kernelHandles);
    snap.gdiObjects = GetGuiResources(self, GR_GDIOBJECTS);
    snap.userObjects = GetGuiResources(self, GR_USEROBJECTS);
    PROCESS_MEMORY_COUNTERS_EX2 mem{};
    mem.cb = sizeof(mem);
    if (GetProcessMemoryInfo(self, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof(mem))) {
        snap.privateWorkingSetMiB = static_cast<double>(mem.PrivateWorkingSetSize) / 1048576.0;
    }
    return snap;
}

} // namespace island
#endif // ISLAND_HANDLES_H

#if defined(WINHTTP_ACCESS_TYPE_DEFAULT_PROXY) && !defined(ISLAND_UNIQUE_WINHTTP_DEFINED)
#define ISLAND_UNIQUE_WINHTTP_DEFINED
namespace island {

/// 统一 WinHTTP HINTERNET RAII 守卫（声明顺序为 Session -> Connect -> Request 时，析构严格逆序关闭）。
class UniqueWinHttp {
public:
    UniqueWinHttp() noexcept = default;
    explicit UniqueWinHttp(HINTERNET h) noexcept : handle_(h) {}
    ~UniqueWinHttp() { reset(); }

    UniqueWinHttp(const UniqueWinHttp&) = delete;
    UniqueWinHttp& operator=(const UniqueWinHttp&) = delete;

    UniqueWinHttp(UniqueWinHttp&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}
    UniqueWinHttp& operator=(UniqueWinHttp&& other) noexcept {
        if (this != &other) {
            reset(std::exchange(other.handle_, nullptr));
        }
        return *this;
    }

    HINTERNET get() const noexcept { return handle_; }
    explicit operator bool() const noexcept { return handle_ != nullptr; }

    void reset(HINTERNET next = nullptr) noexcept {
        if (handle_ && handle_ != next) {
            WinHttpCloseHandle(handle_);
        }
        handle_ = next;
    }

private:
    HINTERNET handle_ = nullptr;
};

} // namespace island
#endif
