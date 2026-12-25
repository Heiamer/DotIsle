#pragma once

#include <utility>

namespace island {

/// 通用纯 C++23 RAII 句柄守卫模板：
/// - 支持自定义无效值归一化（如 Win32 HANDLE 同时将 nullptr 与 INVALID_HANDLE_VALUE 归一化为 nullptr）；
/// - 完整移动语义（移动构造、移动赋值、自赋值安全）；
/// - 禁止拷贝，reset(same) 防重复释放，put() 自动先释放旧句柄再供输出参数写入。
template <typename HandleT, typename Traits>
class UniqueResource {
public:
    using handle_type = HandleT;
    using traits_type = Traits;

    constexpr UniqueResource() noexcept : handle_(Traits::invalid()) {}

    explicit UniqueResource(HandleT h) noexcept : handle_(Traits::normalize(h)) {}

    ~UniqueResource() noexcept { reset(); }

    UniqueResource(const UniqueResource&) = delete;
    UniqueResource& operator=(const UniqueResource&) = delete;

    UniqueResource(UniqueResource&& other) noexcept
        : handle_(std::exchange(other.handle_, Traits::invalid())) {}

    UniqueResource& operator=(UniqueResource&& other) noexcept {
        if (this != &other) {
            reset(std::exchange(other.handle_, Traits::invalid()));
        }
        return *this;
    }

    [[nodiscard]] constexpr HandleT get() const noexcept { return handle_; }

    [[nodiscard]] explicit constexpr operator bool() const noexcept {
        return handle_ != Traits::invalid();
    }

    [[nodiscard]] HandleT* put() noexcept {
        reset();
        return &handle_;
    }

    [[nodiscard]] HandleT release() noexcept {
        return std::exchange(handle_, Traits::invalid());
    }

    void reset(HandleT next = Traits::invalid()) noexcept {
        const HandleT normalized = Traits::normalize(next);
        if (handle_ != Traits::invalid() && handle_ != normalized) {
            Traits::close(handle_);
        }
        handle_ = normalized;
    }

    void swap(UniqueResource& other) noexcept {
        using std::swap;
        swap(handle_, other.handle_);
    }

private:
    HandleT handle_;
};

} // namespace island
