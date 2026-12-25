#ifndef ISLAND_HANDLES_CORE_H
#define ISLAND_HANDLES_CORE_H
#include "unique_resource_core.h"

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#include <cstdint>
#include <utility>

namespace island {

namespace detail {

struct KernelHandleTraits {
    static constexpr HANDLE invalid() noexcept { return nullptr; }
    static HANDLE normalize(HANDLE h) noexcept {
        return (h && h != INVALID_HANDLE_VALUE) ? h : nullptr;
    }
    static void close(HANDLE h) noexcept { CloseHandle(h); }
};

template <typename T>
struct GdiObjTraits {
    static constexpr T invalid() noexcept { return nullptr; }
    static constexpr T normalize(T obj) noexcept { return obj; }
    static void close(T obj) noexcept { DeleteObject(obj); }
};

struct IconTraits {
    static constexpr HICON invalid() noexcept { return nullptr; }
    static constexpr HICON normalize(HICON icon) noexcept { return icon; }
    static void close(HICON icon) noexcept { DestroyIcon(icon); }
};

struct RegKeyTraits {
    static constexpr HKEY invalid() noexcept { return nullptr; }
    static constexpr HKEY normalize(HKEY k) noexcept { return k; }
    static void close(HKEY k) noexcept { RegCloseKey(k); }
};

struct CompatibleDcTraits {
    static constexpr HDC invalid() noexcept { return nullptr; }
    static constexpr HDC normalize(HDC dc) noexcept { return dc; }
    static void close(HDC dc) noexcept { DeleteDC(dc); }
};

struct ScreenDcTraits {
    static constexpr HDC invalid() noexcept { return nullptr; }
    static constexpr HDC normalize(HDC dc) noexcept { return dc; }
    static void close(HDC dc) noexcept { ReleaseDC(nullptr, dc); }
};

struct MenuTraits {
    static constexpr HMENU invalid() noexcept { return nullptr; }
    static constexpr HMENU normalize(HMENU menu) noexcept { return menu; }
    static void close(HMENU menu) noexcept { DestroyMenu(menu); }
};

struct ModuleTraits {
    static constexpr HMODULE invalid() noexcept { return nullptr; }
    static constexpr HMODULE normalize(HMODULE mod) noexcept { return mod; }
    static void close(HMODULE mod) noexcept { FreeLibrary(mod); }
};

} // namespace detail

/// 统一 Win32 内核句柄 RAII 守卫（兼容 nullptr 与 INVALID_HANDLE_VALUE 双空值）。
using UniqueHandle = UniqueResource<HANDLE, detail::KernelHandleTraits>;

/// 统一 GDI 对象 RAII 守卫（用于 HRGN / HBITMAP / HBRUSH 等；交权给 SetWindowRgn 时调用 release()）。
template <typename T>
using UniqueGdiObj = UniqueResource<T, detail::GdiObjTraits<T>>;

/// 统一 HICON RAII 守卫。
using UniqueIcon = UniqueResource<HICON, detail::IconTraits>;

/// 统一注册表 HKEY RAII 守卫（析构自动 RegCloseKey，支持完整移动语义）。
using UniqueRegKey = UniqueResource<HKEY, detail::RegKeyTraits>;

/// 统一内存兼容 HDC RAII 守卫（析构自动 DeleteDC）。
using UniqueDc = UniqueResource<HDC, detail::CompatibleDcTraits>;

/// 统一屏幕 HDC RAII 守卫（GetDC(nullptr)，析构自动 ReleaseDC(nullptr, dc)）。
using UniqueScreenDc = UniqueResource<HDC, detail::ScreenDcTraits>;

/// 统一 HMENU RAII 守卫（析构自动 DestroyMenu）。
using UniqueMenu = UniqueResource<HMENU, detail::MenuTraits>;

/// 统一 HMODULE RAII 守卫（析构自动 FreeLibrary）。
using UniqueModule = UniqueResource<HMODULE, detail::ModuleTraits>;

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
    (void)primary.release(); // 所有权已成功移交系统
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
#if defined(_MSC_VER)
    PROCESS_MEMORY_COUNTERS_EX2 mem{};
    mem.cb = sizeof(mem);
    if (GetProcessMemoryInfo(self, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof(mem))) {
        snap.privateWorkingSetMiB = static_cast<double>(mem.PrivateWorkingSetSize) / 1048576.0;
    }
#else
    PROCESS_MEMORY_COUNTERS_EX mem{};
    mem.cb = sizeof(mem);
    if (GetProcessMemoryInfo(self, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof(mem))) {
        snap.privateWorkingSetMiB = static_cast<double>(mem.PrivateUsage) / 1048576.0;
    }
#endif
    return snap;
}

} // namespace island
#endif // _WIN32
#endif // ISLAND_HANDLES_CORE_H

#ifdef _WIN32
#if defined(WINHTTP_ACCESS_TYPE_DEFAULT_PROXY) && !defined(ISLAND_UNIQUE_WINHTTP_DEFINED)
#define ISLAND_UNIQUE_WINHTTP_DEFINED
namespace island {
namespace detail {
struct WinHttpTraits {
    static constexpr HINTERNET invalid() noexcept { return nullptr; }
    static constexpr HINTERNET normalize(HINTERNET h) noexcept { return h; }
    static void close(HINTERNET h) noexcept { WinHttpCloseHandle(h); }
};
} // namespace detail
/// 统一 WinHTTP HINTERNET RAII 守卫（声明顺序为 Session -> Connect -> Request 时，析构严格逆序关闭）。
using UniqueWinHttp = UniqueResource<HINTERNET, detail::WinHttpTraits>;
} // namespace island
#endif

#if defined(BCRYPT_SHA256_ALGORITHM) && !defined(ISLAND_UNIQUE_BCRYPT_DEFINED)
#define ISLAND_UNIQUE_BCRYPT_DEFINED
namespace island {
namespace detail {
struct BCryptAlgTraits {
    static constexpr BCRYPT_ALG_HANDLE invalid() noexcept { return nullptr; }
    static constexpr BCRYPT_ALG_HANDLE normalize(BCRYPT_ALG_HANDLE h) noexcept { return h; }
    static void close(BCRYPT_ALG_HANDLE h) noexcept { BCryptCloseAlgorithmProvider(h, 0); }
};

struct BCryptHashTraits {
    static constexpr BCRYPT_HASH_HANDLE invalid() noexcept { return nullptr; }
    static constexpr BCRYPT_HASH_HANDLE normalize(BCRYPT_HASH_HANDLE h) noexcept { return h; }
    static void close(BCRYPT_HASH_HANDLE h) noexcept { BCryptDestroyHash(h); }
};
} // namespace detail
/// 统一 BCrypt 算法句柄 RAII 守卫（析构自动 BCryptCloseAlgorithmProvider）。
using UniqueBCryptAlg = UniqueResource<BCRYPT_ALG_HANDLE, detail::BCryptAlgTraits>;
/// 统一 BCrypt 哈希句柄 RAII 守卫（析构自动 BCryptDestroyHash）。
using UniqueBCryptHash = UniqueResource<BCRYPT_HASH_HANDLE, detail::BCryptHashTraits>;
} // namespace island
#endif
#endif // _WIN32
